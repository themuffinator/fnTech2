/*
Copyright (C) 2026 fnTech2 contributors

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.
*/

#pragma once

#include "shared/shared.h"
#include "common/bsp.h"

/*
 * REND-06: Clean-room BSP-clipped lit world decals.
 *
 * Polygons are clipped strictly against each receiving mface_t's edge planes
 * (Sutherland-Hodgman) so decals never overhang wall corners. Each vertex
 * retains exact face-space lightmap coordinates (lm_s, lm_t in texels
 * relative to the face's lightmap block origin) so both OpenGL and Vulkan
 * shade decals through their standard lightmap + clustered-dlight + shadowmap
 * pipelines with hardware depth bias (zero Z-fighting).
 */

#define R_DECAL_MAX_VERTS_PER_POLY  24
#define R_DECAL_RING_HARD_LIMIT     2048
#define R_DECAL_DEFAULT_MAX         512
#define R_DECAL_DEFAULT_TIME        30.0f

#define R_DECAL_ATLAS_COLS          4
#define R_DECAL_ATLAS_ROWS          2
#define R_DECAL_ATLAS_TILE_SIZE     64
#define R_DECAL_ATLAS_WIDTH         (R_DECAL_ATLAS_COLS * R_DECAL_ATLAS_TILE_SIZE)
#define R_DECAL_ATLAS_HEIGHT        (R_DECAL_ATLAS_ROWS * R_DECAL_ATLAS_TILE_SIZE)

typedef enum {
    R_DECAL_BULLET  = 0,
    R_DECAL_SCORCH  = 1,
    R_DECAL_BLASTER = 2,
    R_DECAL_RAIL    = 3,
    R_DECAL_BLOOD   = 4,
    R_DECAL_COUNT   = 5
} r_decal_kind_t;

typedef struct {
    vec3_t  pos;
    vec2_t  tc;         /* Atlas texture UV in [0..1] */
    vec2_t  lm_local;   /* Face-local lightmap offset in luxels (before atlas placement) */
} r_decal_vert_t;

typedef struct {
    uint32_t        generation;
    int             face_index;     /* Index into bsp->faces[] */
    r_decal_kind_t  kind;
    color_t         color;
    float           spawn_time;
    float           lifetime;       /* <= 0 means persistent until evicted */
    vec3_t          normal;
    uint32_t        num_verts;
    r_decal_vert_t  verts[R_DECAL_MAX_VERTS_PER_POLY];
} r_decal_poly_t;

/* Pure math / clipping helpers (unit-tested directly in tests/renderer_tests.c). */
int R_Decal_ClipPolygonByPlane(const vec3_t *in_pts, int in_count,
                               const vec3_t plane_normal, float plane_dist,
                               vec3_t *out_pts, int max_out);

bool R_Decal_ClipToConvexFace(const vec3_t impact_origin,
                              const vec3_t impact_normal,
                              float radius,
                              float angle_rad,
                              const vec3_t face_normal,
                              float face_dist,
                              const vec3_t *face_verts,
                              int face_num_verts,
                              vec3_t *out_verts,
                              vec2_t *out_uvs,
                              int max_out,
                              int *out_count);

void R_Decal_TileUV(r_decal_kind_t kind, float local_u, float local_v,
                    float *out_u, float *out_v);

/* Generates a zero-retail-asset RGBA8 decal atlas (R_DECAL_ATLAS_WIDTH x R_DECAL_ATLAS_HEIGHT). */
void R_Decal_GenerateAtlasRGBA(byte *rgba_out);

/* Shared cross-renderer decal ring buffer (preserved across live GL <-> VK switches). */
void R_Decals_Init(void);
void R_Decals_Shutdown(void);
void R_Decals_SetWorld(const bsp_t *bsp);
void R_Decals_Clear(void);
bool R_Decals_Enabled(void);
void R_Decals_Add(const vec3_t origin, const vec3_t normal, float radius,
                  float angle_rad, r_decal_kind_t kind, color_t color,
                  float now_time);

/* Returns count of active polygons for the current world and populates out_ptrs
 * with pointers to active r_decal_poly_t entries + computed fade alpha in [0..1]. */
uint32_t R_Decals_CollectActive(const bsp_t *bsp, float now_time,
                                const r_decal_poly_t **out_polys,
                                float *out_alphas,
                                uint32_t max_out);
