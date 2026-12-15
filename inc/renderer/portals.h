/*
Copyright (C) 2026 fnTech2 contributors

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.
*/

/*
 * REND-17: Generalized 1-bounce render-to-texture portals, mirrors, and
 * security cameras (r_portals) with LRU-pooled resolution-scaled subview
 * targets, destination-rooted PVS/areabits traversal, oblique near-plane
 * clipping, and strict 0-pass / 0-VRAM rollback when disabled or absent.
 */

#pragma once

#include "shared/shared.h"
#include "refresh/refresh.h"
#include "renderer/planar_reflect.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define R_PORTAL_MAX_SUBVIEWS    4u
#define R_PORTAL_MAX_DEPTH       1u

typedef enum {
    R_PORTAL_KIND_NONE   = 0,
    R_PORTAL_KIND_MIRROR = 1, /* Planar mirror (generalized func_reflect) */
    R_PORTAL_KIND_PORTAL = 2, /* Linked teleport / window portal */
    R_PORTAL_KIND_CAMERA = 3  /* Arbitrary security-camera monitor projection */
} r_portal_kind_t;

typedef struct {
    r_portal_kind_t kind;
    bool            active;
    uint32_t        surface_key;
    vec3_t          src_origin;
    vec3_t          src_normal;
    float           src_dist;
    vec3_t          dst_origin;
    vec3_t          dst_angles;   /* For CAMERA or linked PORTAL destination */
    vec3_t          dst_normal;   /* Exit plane normal for oblique clipping */
    float           dst_dist;
    float           fov_x;
    float           fov_y;
} r_portal_desc_t;

typedef struct {
    r_portal_kind_t kind;
    vec3_t          vieworg;
    vec3_t          viewangles;
    float           fov_x;
    float           fov_y;
    bool            flip_cull;       /* true for odd-parity mirror reflections */
    bool            use_oblique_clip;
    vec3_t          clip_plane_normal;
    float           clip_plane_dist;
    int             pvs_origin_cluster;
    uint32_t        target_width;
    uint32_t        target_height;
    uint32_t        lru_slot;
} r_portal_subview_t;

typedef struct {
    bool     enabled;       /* r_portals 0|1 */
    float    res_scale;     /* r_portal_res_scale 0.25..1.0 */
    uint32_t max_subviews;  /* r_portal_max_views 1..4 */
} r_portal_params_t;

typedef struct {
    bool     active;
    uint32_t subviews_rendered;
    uint32_t lru_slots_allocated;
    uint64_t vram_bytes;
} r_portal_stats_t;

/* Simple LRU target slot manager for bounded portal subview pooling */
typedef struct {
    bool     occupied;
    uint32_t surface_key;
    uint32_t width;
    uint32_t height;
    uint64_t last_used_frame;
} r_portal_lru_slot_t;

typedef struct {
    r_portal_lru_slot_t slots[R_PORTAL_MAX_SUBVIEWS];
    uint32_t            capacity;
    uint32_t            evictions;
} r_portal_lru_pool_t;

/* Lifecycle & cvars */
void R_Portals_RegisterCvars(void);
void R_Portals_GetParams(r_portal_params_t *out);
bool R_Portals_IsEnabled(void);

/* Pure testable transform composition, recursion guard & oblique clipping */
bool R_Portals_CanRecurse(uint32_t current_depth);
bool R_Portals_BuildSubview(const r_portal_desc_t *desc,
                            const vec3_t cam_org,
                            const vec3_t cam_angles,
                            float cam_fov_x,
                            float cam_fov_y,
                            uint32_t base_width,
                            uint32_t base_height,
                            float res_scale,
                            uint32_t current_depth,
                            r_portal_subview_t *out_view);

void R_Portals_WorldPlaneToCameraSpace(const vec3_t plane_normal,
                                       float plane_dist,
                                       const vec3_t cam_org,
                                       const vec3_t cam_right,
                                       const vec3_t cam_up,
                                       const vec3_t cam_fwd,
                                       vec4_t out_plane_cam);

/* Build column-major 4x4 projection mapping a planar monitor face's bounds onto NDC [-1, 1]^2 */
bool R_Portals_BuildMonitorProjection(const vec3_t *pts,
                                      int num_pts,
                                      const vec3_t face_normal,
                                      float out_vp[16]);

/* Bounded LRU subview pool */
void     R_Portals_LruInit(r_portal_lru_pool_t *pool, uint32_t max_views);
void     R_Portals_LruSetCapacity(r_portal_lru_pool_t *pool, uint32_t max_views);
uint32_t R_Portals_LruAcquire(r_portal_lru_pool_t *pool,
                              uint32_t surface_key,
                              uint32_t width, uint32_t height,
                              uint64_t frame_num,
                              bool *out_reused);
void     R_Portals_LruReset(r_portal_lru_pool_t *pool);

/* Entity/map camera & portal registry (populated from BSP entitystring) */
void     R_Portals_ClearMapTargets(void);
void     R_Portals_ParseMapEntities(const char *entitystring);
bool     R_Portals_FindCameraTarget(const char *targetname,
                                    vec3_t out_origin,
                                    vec3_t out_angles,
                                    float *out_fov);
bool     R_Portals_FindCameraTargetEx(const char *targetname,
                                      vec3_t out_origin,
                                      vec3_t out_angles,
                                      float *out_fov,
                                      bool *out_is_portal_dest);
bool     R_Portals_FindDefaultCameraTarget(vec3_t out_origin,
                                           vec3_t out_angles,
                                           float *out_fov,
                                           bool *out_is_portal_dest);
uint32_t R_Portals_GetMapCameraCount(void);

/* Telemetry */
void   R_Portals_SetRuntimeStats(const r_portal_stats_t *stats);
void   R_Portals_GetRuntimeStats(r_portal_stats_t *out);
size_t R_Portals_FormatTelemetryJson(char *buf, size_t buf_size);

#ifdef __cplusplus
}
#endif
