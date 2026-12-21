/*
Copyright (C) 2026 fnTech2 contributors

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.
*/

/*
 * REND-17: Generalized 1-bounce render-to-texture portals, mirrors, and
 * security cameras (r_portals) with oblique clipping and LRU subview pooling.
 */

#include "renderer/portals.h"

#ifndef FNTECH2_JOBS_TEST_ONLY
#include "common/common.h"
#include "common/cvar.h"
#endif

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define R_PORTAL_MAX_MAP_CAMERAS 64u

typedef struct {
    char   targetname[64];
    vec3_t origin;
    vec3_t angles;
    float  fov;
    bool   is_portal_dest;
} r_portal_map_camera_t;

static r_portal_map_camera_t r_portal_cameras[R_PORTAL_MAX_MAP_CAMERAS];
static uint32_t              r_portal_camera_count;
static r_portal_stats_t      r_portal_stats;

#ifndef FNTECH2_JOBS_TEST_ONLY
static cvar_t *r_portals;
static cvar_t *r_portal_res_scale;
static cvar_t *r_portal_max_views;
static bool    r_portal_cvars_registered;
#endif

void R_Portals_RegisterCvars(void)
{
#ifndef FNTECH2_JOBS_TEST_ONLY
    if (r_portal_cvars_registered) {
        return;
    }
    r_portals          = Cvar_Get("r_portals", "0", CVAR_ARCHIVE);
    r_portal_res_scale = Cvar_Get("r_portal_res_scale", "0.5", CVAR_ARCHIVE);
    r_portal_max_views = Cvar_Get("r_portal_max_views", "2", CVAR_ARCHIVE);
    r_portal_cvars_registered = true;
#endif
}

void R_Portals_GetParams(r_portal_params_t *out)
{
    if (!out) {
        return;
    }
    out->enabled = false;
    out->res_scale = 0.5f;
    out->max_subviews = 2u;
#ifndef FNTECH2_JOBS_TEST_ONLY
    if (!r_portal_cvars_registered) {
        R_Portals_RegisterCvars();
    }
    out->enabled = r_portals && (r_portals->integer != 0);
    out->res_scale = r_portal_res_scale
                         ? R_PlanarReflect_ClampScale(r_portal_res_scale->value)
                         : 0.5f;
    out->max_subviews = r_portal_max_views
                            ? (uint32_t)Q_clip(r_portal_max_views->integer, 1, (int)R_PORTAL_MAX_SUBVIEWS)
                            : 2u;
#endif
}

bool R_Portals_IsEnabled(void)
{
    r_portal_params_t p;
    R_Portals_GetParams(&p);
    return p.enabled;
}

bool R_Portals_CanRecurse(uint32_t current_depth)
{
    return current_depth < R_PORTAL_MAX_DEPTH;
}

static void r_portal_basis_to_angles(const vec3_t fwd, const vec3_t up, vec3_t out_angles)
{
    vec3_t f;
    VectorCopy(fwd, f);
    float flen = VectorLength(f);
    if (flen < 1e-6f) {
        VectorClear(out_angles);
        return;
    }
    VectorScale(f, 1.0f / flen, f);

    float yaw = atan2f(f[1], f[0]) * (180.0f / 3.14159265f);
    float horiz = sqrtf(f[0] * f[0] + f[1] * f[1]);
    float pitch = -atan2f(f[2], horiz) * (180.0f / 3.14159265f);

    /* Recover roll from desired up vector relative to zero-roll frame */
    vec3_t base_angles = { pitch, yaw, 0.0f };
    vec3_t bf, br, bu;
    AngleVectors(base_angles, bf, br, bu);
    float roll = atan2f(DotProduct(up, br), DotProduct(up, bu)) * (180.0f / 3.14159265f);

    out_angles[PITCH] = pitch;
    out_angles[YAW]   = yaw;
    out_angles[ROLL]  = roll;
}

static void r_portal_make_tangent_frame(const vec3_t n, vec3_t right, vec3_t up)
{
    vec3_t ref = { 0.0f, 0.0f, 1.0f };
    if (fabsf(n[2]) > 0.92f) {
        VectorSet(ref, 1.0f, 0.0f, 0.0f);
    }
    /* Match AngleVectors(forward=n, right, up) handedness: right = n x up_ref, up = right x n. */
    CrossProduct(n, ref, right);
    VectorNormalize(right);
    CrossProduct(right, n, up);
    VectorNormalize(up);
}

bool R_Portals_BuildSubview(const r_portal_desc_t *desc,
                            const vec3_t cam_org,
                            const vec3_t cam_angles,
                            float cam_fov_x,
                            float cam_fov_y,
                            uint32_t base_width,
                            uint32_t base_height,
                            float res_scale,
                            uint32_t current_depth,
                            r_portal_subview_t *out_view)
{
    if (!desc || !desc->active || desc->kind == R_PORTAL_KIND_NONE || !out_view) {
        return false;
    }
    if (!R_Portals_CanRecurse(current_depth)) {
        return false;
    }

    memset(out_view, 0, sizeof(*out_view));
    out_view->kind = desc->kind;
    out_view->pvs_origin_cluster = -1;

    const float scale = R_PlanarReflect_ClampScale(res_scale);
    out_view->target_width  = max((uint32_t)lroundf((float)base_width * scale), 64u);
    out_view->target_height = max((uint32_t)lroundf((float)base_height * scale), 64u);

    vec3_t cam_fwd, cam_right, cam_up;
    AngleVectors(cam_angles, cam_fwd, cam_right, cam_up);

    if (desc->kind == R_PORTAL_KIND_MIRROR) {
        /* Reject viewer behind mirror plane */
        float side = DotProduct(cam_org, desc->src_normal) - desc->src_dist;
        if (side <= 0.25f) {
            return false;
        }
        vec3_t mir_fwd, mir_up;
        R_PlanarReflect_MirrorPoint(cam_org, desc->src_normal, desc->src_dist, out_view->vieworg);
        R_PlanarReflect_MirrorDirection(cam_fwd, desc->src_normal, mir_fwd);
        R_PlanarReflect_MirrorDirection(cam_up, desc->src_normal, mir_up);
        r_portal_basis_to_angles(mir_fwd, mir_up, out_view->viewangles);
        out_view->fov_x = cam_fov_x;
        out_view->fov_y = cam_fov_y;
        out_view->flip_cull = true;
        out_view->use_oblique_clip = true;
        VectorCopy(desc->src_normal, out_view->clip_plane_normal);
        out_view->clip_plane_dist = desc->src_dist;
        return true;
    }

    if (desc->kind == R_PORTAL_KIND_PORTAL) {
        /* Linked portal transform: map camera relative to src frame -> rotated 180 deg into dst frame */
        vec3_t sn, dn;
        VectorCopy(desc->src_normal, sn);
        VectorCopy(desc->dst_normal, dn);
        if (VectorNormalize(sn) < 1e-5f || VectorNormalize(dn) < 1e-5f) {
            return false;
        }
        vec3_t sr, su, dr, du;
        r_portal_make_tangent_frame(sn, sr, su);
        if (fabsf(desc->dst_angles[0]) > 1e-4f || fabsf(desc->dst_angles[1]) > 1e-4f ||
            fabsf(desc->dst_angles[2]) > 1e-4f) {
            vec3_t df_ang;
            AngleVectors(desc->dst_angles, df_ang, dr, du);
            VectorCopy(df_ang, dn);
            VectorNormalize(dn);
            VectorNormalize(dr);
            VectorNormalize(du);
        } else {
            r_portal_make_tangent_frame(dn, dr, du);
        }

        vec3_t rel;
        VectorSubtract(cam_org, desc->src_origin, rel);
        float lx = DotProduct(rel, sr);
        float ly = DotProduct(rel, su);
        float lz = DotProduct(rel, sn);
        if (lz <= 0.25f) {
            return false; /* viewer behind source portal plane */
        }

        /* Flip horizontal & normal coordinates across linked portal aperture */
        out_view->vieworg[0] = desc->dst_origin[0] - lx * dr[0] + ly * du[0] - lz * dn[0];
        out_view->vieworg[1] = desc->dst_origin[1] - lx * dr[1] + ly * du[1] - lz * dn[1];
        out_view->vieworg[2] = desc->dst_origin[2] - lx * dr[2] + ly * du[2] - lz * dn[2];

        vec3_t df, dup;
        float fx = DotProduct(cam_fwd, sr), fy = DotProduct(cam_fwd, su), fz = DotProduct(cam_fwd, sn);
        float ux = DotProduct(cam_up, sr),  uy = DotProduct(cam_up, su),  uz = DotProduct(cam_up, sn);
        for (int i = 0; i < 3; ++i) {
            df[i]  = -fx * dr[i] + fy * du[i] - fz * dn[i];
            dup[i] = -ux * dr[i] + uy * du[i] - uz * dn[i];
        }
        r_portal_basis_to_angles(df, dup, out_view->viewangles);
        out_view->fov_x = (desc->fov_x > 10.0f) ? desc->fov_x : cam_fov_x;
        out_view->fov_y = (desc->fov_y > 10.0f) ? desc->fov_y : cam_fov_y;
        out_view->flip_cull = false;
        out_view->use_oblique_clip = true;
        VectorCopy(dn, out_view->clip_plane_normal);
        out_view->clip_plane_dist = DotProduct(dn, desc->dst_origin);
        return true;
    }

    if (desc->kind == R_PORTAL_KIND_CAMERA) {
        /* Security monitor camera: fixed destination viewpoint & FOV, no oblique clip needed */
        VectorCopy(desc->dst_origin, out_view->vieworg);
        VectorCopy(desc->dst_angles, out_view->viewangles);
        out_view->fov_x = (desc->fov_x > 10.0f) ? Q_clipf(desc->fov_x, 30.0f, 120.0f) : 75.0f;
        if (desc->fov_y > 10.0f) {
            out_view->fov_y = Q_clipf(desc->fov_y, 20.0f, 100.0f);
        } else {
            const float aspect_inv = (float)base_height / max((float)base_width, 1.0f);
            out_view->fov_y = 2.0f * atanf(tanf(out_view->fov_x * 0.5f * (M_PIf / 180.0f)) * aspect_inv) * (180.0f / M_PIf);
        }
        out_view->flip_cull = false;
        out_view->use_oblique_clip = false;
        return true;
    }

    return false;
}

void R_Portals_WorldPlaneToCameraSpace(const vec3_t plane_normal,
                                       float plane_dist,
                                       const vec3_t cam_org,
                                       const vec3_t cam_right,
                                       const vec3_t cam_up,
                                       const vec3_t cam_fwd,
                                       vec4_t out_plane_cam)
{
    if (!out_plane_cam) {
        return;
    }
    /* OpenGL/Vulkan view space: +X = right, +Y = up, -Z = forward */
    out_plane_cam[0] =  DotProduct(plane_normal, cam_right);
    out_plane_cam[1] =  DotProduct(plane_normal, cam_up);
    out_plane_cam[2] = -DotProduct(plane_normal, cam_fwd);
    out_plane_cam[3] =  DotProduct(plane_normal, cam_org) - plane_dist;
}

void R_Portals_LruInit(r_portal_lru_pool_t *pool, uint32_t max_views)
{
    if (!pool) {
        return;
    }
    memset(pool, 0, sizeof(*pool));
    pool->capacity = Q_clip(max_views, 1u, R_PORTAL_MAX_SUBVIEWS);
}

void R_Portals_LruSetCapacity(r_portal_lru_pool_t *pool, uint32_t max_views)
{
    if (!pool) {
        return;
    }
    uint32_t cap = Q_clip(max_views, 1u, R_PORTAL_MAX_SUBVIEWS);
    for (uint32_t i = cap; i < R_PORTAL_MAX_SUBVIEWS; ++i) {
        memset(&pool->slots[i], 0, sizeof(pool->slots[i]));
    }
    pool->capacity = cap;
}

void R_Portals_LruReset(r_portal_lru_pool_t *pool)
{
    if (!pool) {
        return;
    }
    uint32_t cap = pool->capacity ? pool->capacity : 2u;
    memset(pool, 0, sizeof(*pool));
    pool->capacity = Q_clip(cap, 1u, R_PORTAL_MAX_SUBVIEWS);
}

uint32_t R_Portals_LruAcquire(r_portal_lru_pool_t *pool,
                              uint32_t surface_key,
                              uint32_t width, uint32_t height,
                              uint64_t frame_num,
                              bool *out_reused)
{
    if (!pool || pool->capacity == 0) {
        if (out_reused) *out_reused = false;
        return 0u;
    }
    /* 1. Match by surface_key alone; resize in place rather than leaking duplicate slots */
    for (uint32_t i = 0; i < pool->capacity; ++i) {
        if (pool->slots[i].occupied && pool->slots[i].surface_key == surface_key) {
            bool same_dim = (pool->slots[i].width == width && pool->slots[i].height == height);
            pool->slots[i].width = width;
            pool->slots[i].height = height;
            pool->slots[i].last_used_frame = frame_num;
            if (out_reused) *out_reused = same_dim;
            return i;
        }
    }
    /* 2. Free slot */
    for (uint32_t i = 0; i < pool->capacity; ++i) {
        if (!pool->slots[i].occupied) {
            pool->slots[i].occupied = true;
            pool->slots[i].surface_key = surface_key;
            pool->slots[i].width = width;
            pool->slots[i].height = height;
            pool->slots[i].last_used_frame = frame_num;
            if (out_reused) *out_reused = false;
            return i;
        }
    }
    /* 3. Evict least-recently-used slot */
    uint32_t victim = 0u;
    uint64_t oldest = pool->slots[0].last_used_frame;
    for (uint32_t i = 1; i < pool->capacity; ++i) {
        if (pool->slots[i].last_used_frame < oldest) {
            oldest = pool->slots[i].last_used_frame;
            victim = i;
        }
    }
    pool->slots[victim].surface_key = surface_key;
    pool->slots[victim].width = width;
    pool->slots[victim].height = height;
    pool->slots[victim].last_used_frame = frame_num;
    pool->evictions++;
    if (out_reused) *out_reused = false;
    return victim;
}

void R_Portals_ClearMapTargets(void)
{
    memset(r_portal_cameras, 0, sizeof(r_portal_cameras));
    r_portal_camera_count = 0;
}

static bool r_portal_next_ent_tok(const char **pp, char *out, size_t out_size)
{
    if (!out || !out_size) {
        return false;
    }
    const char *p = *pp;
    for (;;) {
        while (*p && (unsigned char)*p <= ' ') {
            p++;
        }
        if (p[0] == '/' && p[1] == '/') {
            while (*p && *p != '\n') {
                p++;
            }
            continue;
        }
        break;
    }
    if (!*p) {
        *pp = p;
        return false;
    }
    size_t len = 0;
    if (*p == '"') {
        p++;
        while (*p && *p != '"') {
            if (len + 1 < out_size) {
                out[len++] = *p;
            }
            p++;
        }
        if (*p == '"') {
            p++;
        }
    } else {
        if (len + 1 < out_size) {
            out[len++] = *p;
        }
        p++;
    }
    out[len] = '\0';
    *pp = p;
    return true;
}

void R_Portals_ParseMapEntities(const char *entitystring)
{
    R_Portals_ClearMapTargets();
    if (!entitystring || !entitystring[0]) {
        return;
    }
    const char *p = entitystring;
    char tok[128];
    while (r_portal_next_ent_tok(&p, tok, sizeof(tok))) {
        if (strcmp(tok, "{") != 0) {
            continue;
        }
        char classname[64] = { 0 };
        char targetname[64] = { 0 };
        vec3_t origin = { 0, 0, 0 };
        vec3_t angles = { 0, 0, 0 };
        float fov = 75.0f;

        char key[64], val[128];
        while (r_portal_next_ent_tok(&p, key, sizeof(key))) {
            if (!strcmp(key, "}")) {
                break;
            }
            if (!r_portal_next_ent_tok(&p, val, sizeof(val))) {
                break;
            }
            if (!Q_stricmp(key, "classname")) {
                Q_strlcpy(classname, val, sizeof(classname));
            } else if (!Q_stricmp(key, "targetname")) {
                Q_strlcpy(targetname, val, sizeof(targetname));
            } else if (!Q_stricmp(key, "origin")) {
                vec3_t tmp = { 0, 0, 0 };
                if (sscanf(val, "%f %f %f", &tmp[0], &tmp[1], &tmp[2]) == 3 &&
                    isfinite(tmp[0]) && isfinite(tmp[1]) && isfinite(tmp[2])) {
                    VectorCopy(tmp, origin);
                }
            } else if (!Q_stricmp(key, "angles")) {
                vec3_t tmp = { 0, 0, 0 };
                if (sscanf(val, "%f %f %f", &tmp[0], &tmp[1], &tmp[2]) == 3 &&
                    isfinite(tmp[0]) && isfinite(tmp[1]) && isfinite(tmp[2])) {
                    VectorCopy(tmp, angles);
                }
            } else if (!Q_stricmp(key, "angle")) {
                float a = (float)atof(val);
                if (isfinite(a)) {
                    if (fabsf(a + 1.0f) < 1e-3f) {
                        angles[PITCH] = -90.0f;
                        angles[YAW] = 0.0f;
                    } else if (fabsf(a + 2.0f) < 1e-3f) {
                        angles[PITCH] = 90.0f;
                        angles[YAW] = 0.0f;
                    } else {
                        angles[YAW] = a;
                    }
                }
            } else if (!Q_stricmp(key, "fov")) {
                float fv = (float)atof(val);
                if (isfinite(fv)) {
                    fov = Q_clipf(fv, 30.0f, 120.0f);
                }
            }
        }

        const bool is_portal_ent =
            !Q_stricmp(classname, "misc_portal_camera") ||
            !Q_stricmp(classname, "info_portal_destination");
        if (r_portal_camera_count < R_PORTAL_MAX_MAP_CAMERAS &&
            targetname[0] &&
            (is_portal_ent ||
             !Q_stricmp(classname, "misc_camera") ||
             !Q_stricmp(classname, "info_camera") ||
             !Q_stricmp(classname, "target_camera") ||
             !Q_stricmp(classname, "func_monitor_camera"))) {
            r_portal_map_camera_t *c = &r_portal_cameras[r_portal_camera_count++];
            Q_strlcpy(c->targetname, targetname, sizeof(c->targetname));
            VectorCopy(origin, c->origin);
            VectorCopy(angles, c->angles);
            c->fov = fov;
            c->is_portal_dest = is_portal_ent;
        }
    }
}

bool R_Portals_FindCameraTargetEx(const char *targetname,
                                  vec3_t out_origin,
                                  vec3_t out_angles,
                                  float *out_fov,
                                  bool *out_is_portal_dest)
{
    if (!targetname || !targetname[0]) {
        return false;
    }
    for (uint32_t i = 0; i < r_portal_camera_count; ++i) {
        if (!Q_stricmp(r_portal_cameras[i].targetname, targetname)) {
            if (out_origin) VectorCopy(r_portal_cameras[i].origin, out_origin);
            if (out_angles) VectorCopy(r_portal_cameras[i].angles, out_angles);
            if (out_fov)    *out_fov = r_portal_cameras[i].fov;
            if (out_is_portal_dest) *out_is_portal_dest = r_portal_cameras[i].is_portal_dest;
            return true;
        }
    }
    return false;
}

bool R_Portals_FindCameraTarget(const char *targetname,
                                vec3_t out_origin,
                                vec3_t out_angles,
                                float *out_fov)
{
    return R_Portals_FindCameraTargetEx(targetname, out_origin, out_angles, out_fov, NULL);
}

bool R_Portals_FindDefaultCameraTarget(vec3_t out_origin,
                                       vec3_t out_angles,
                                       float *out_fov,
                                       bool *out_is_portal_dest)
{
    for (uint32_t i = 0; i < r_portal_camera_count; ++i) {
        if (!r_portal_cameras[i].is_portal_dest) {
            if (out_origin) VectorCopy(r_portal_cameras[i].origin, out_origin);
            if (out_angles) VectorCopy(r_portal_cameras[i].angles, out_angles);
            if (out_fov)    *out_fov = r_portal_cameras[i].fov;
            if (out_is_portal_dest) *out_is_portal_dest = false;
            return true;
        }
    }
    return false;
}

uint32_t R_Portals_GetMapCameraCount(void)
{
    return r_portal_camera_count;
}

bool R_Portals_BuildMonitorProjection(const vec3_t *pts,
                                      int num_pts,
                                      const vec3_t face_normal,
                                      float out_vp[16])
{
    if (!pts || num_pts < 3 || !face_normal || !out_vp) {
        return false;
    }
    vec3_t n;
    VectorCopy(face_normal, n);
    if (VectorNormalize(n) < 1e-5f) {
        return false;
    }
    vec3_t ref_up = { 0.0f, 0.0f, 1.0f };
    if (fabsf(n[2]) > 0.95f) {
        VectorSet(ref_up, 0.0f, 1.0f, 0.0f);
    }
    vec3_t right, up;
    CrossProduct(ref_up, n, right);
    if (VectorNormalize(right) < 1e-5f) {
        return false;
    }
    CrossProduct(n, right, up);
    if (VectorNormalize(up) < 1e-5f) {
        return false;
    }

    float u_min = 1e30f, u_max = -1e30f;
    float v_min = 1e30f, v_max = -1e30f;
    for (int i = 0; i < num_pts; ++i) {
        float u = DotProduct(pts[i], right);
        float v = DotProduct(pts[i], up);
        if (u < u_min) u_min = u;
        if (u > u_max) u_max = u;
        if (v < v_min) v_min = v;
        if (v > v_max) v_max = v;
    }
    float u_span = max(u_max - u_min, 1.0f);
    float v_span = max(v_max - v_min, 1.0f);
    float sx = 2.0f / u_span;
    float sy = 2.0f / v_span;
    float ox = -(u_max + u_min) / u_span;
    float oy = -(v_max + v_min) / v_span;

    memset(out_vp, 0, 16u * sizeof(float));
    out_vp[0]  = right[0] * sx;
    out_vp[4]  = right[1] * sx;
    out_vp[8]  = right[2] * sx;
    out_vp[12] = ox;
    out_vp[1]  = up[0] * sy;
    out_vp[5]  = up[1] * sy;
    out_vp[9]  = up[2] * sy;
    out_vp[13] = oy;
    out_vp[15] = 1.0f;
    return true;
}

void R_Portals_SetRuntimeStats(const r_portal_stats_t *stats)
{
    if (stats) {
        r_portal_stats = *stats;
    } else {
        memset(&r_portal_stats, 0, sizeof(r_portal_stats));
    }
}

void R_Portals_GetRuntimeStats(r_portal_stats_t *out)
{
    if (out) {
        *out = r_portal_stats;
    }
}

size_t R_Portals_FormatTelemetryJson(char *buf, size_t buf_size)
{
    if (!buf || !buf_size) {
        return 0;
    }
    int n = Q_snprintf(buf, buf_size,
                       "{\"active\":%d,\"subviews\":%u,\"lru_slots\":%u,\"vram_bytes\":%llu}",
                       r_portal_stats.active ? 1 : 0,
                       r_portal_stats.subviews_rendered,
                       r_portal_stats.lru_slots_allocated,
                       (unsigned long long)r_portal_stats.vram_bytes);
    return (n > 0) ? (size_t)min(n, (int)buf_size - 1) : 0;
}
