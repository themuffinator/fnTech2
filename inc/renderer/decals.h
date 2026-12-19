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
#include "renderer/enhanced_fx.h"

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

/* Extended REND-22 multi-variant impact decal kinds (4x4 atlas) */
typedef enum {
    R_IMPACT_DECAL_BULLET = 0,
    R_IMPACT_DECAL_PELLET,
    R_IMPACT_DECAL_FLECHETTE,
    R_IMPACT_DECAL_BLASTER,
    R_IMPACT_DECAL_RAIL,
    R_IMPACT_DECAL_EXPLOSION,
    R_IMPACT_DECAL_BIG_EXPLOSION,
    R_IMPACT_DECAL_BFG,
    R_IMPACT_DECAL_KIND_COUNT
} r_impact_decal_kind_t;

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
    vec3_t          origin;
    float           radius;
    vec3_t          normal;
    vec3_t          glow_rgb;       /* brief hot burn tint (blaster/rail/explosion/BFG) */
    float           glow_seconds;   /* 0 => no hot burn glow */
    uint8_t         atlas_tile;     /* 0..15 for enhanced 4x4 multi-variant atlas */
    uint8_t         impact_kind;    /* r_impact_decal_kind_t (or 0xFF for legacy R_Decals_Add) */
    bool            use_enhanced_atlas;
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

bool R_Decal_ClipToConvexFaceAniso(const vec3_t impact_origin,
                                   const vec3_t impact_normal,
                                   const vec3_t tangent_u,
                                   const vec3_t bitangent_v,
                                   float radius_u,
                                   float radius_v,
                                   const vec3_t face_normal,
                                   float face_dist,
                                   const vec3_t *face_verts,
                                   int face_num_verts,
                                   vec3_t *out_verts,
                                   vec2_t *out_uvs,
                                   int max_out,
                                   int *out_count);

void R_Decal_MakeBasis(const vec3_t normal, float angle_rad,
                       vec3_t out_right, vec3_t out_up);
bool R_Decals_FaceEligible(const mface_t *face);
void R_Decal_TileUV(r_decal_kind_t kind, float local_u, float local_v,
                    float *out_u, float *out_v);
void R_Decal_Grid4x4TileUV(uint32_t tile, float local_u, float local_v,
                           float pad_texels, float tile_dim,
                           float *out_u, float *out_v);

/* Generates a zero-retail-asset RGBA8 decal atlas (R_DECAL_ATLAS_WIDTH x R_DECAL_ATLAS_HEIGHT). */
void R_Decal_GenerateAtlasRGBA(byte *rgba_out);

/* Shared cross-renderer decal ring buffer (preserved across live GL <-> VK switches). */
void R_Decals_Init(void);
void R_Decals_Shutdown(void);
void R_Decals_SetWorld(const bsp_t *bsp);
void R_Decals_Clear(void);
void R_Decals_FallbackToLegacyAtlas(void);
bool R_Decals_Enabled(void);
void R_Decals_Add(const vec3_t origin, const vec3_t normal, float radius,
                  float angle_rad, r_decal_kind_t kind, color_t color,
                  float now_time);
/* Enhanced multi-variant impact mark with repeat-hit coalescing & hot glowing burns. */
bool R_Decals_AddImpact(const vec3_t origin, const vec3_t normal,
                        r_impact_decal_kind_t kind, const float *glow_rgb,
                        float now_time);

/* Returns count of active polygons for the current world and populates out_ptrs
 * with pointers to active r_decal_poly_t entries + computed fade alpha in [0..1]. */
uint32_t R_Decals_CollectActive(const bsp_t *bsp, float now_time,
                                const r_decal_poly_t **out_polys,
                                float *out_alphas,
                                uint32_t max_out);

/*
 * Dedicated Retained-Geometry PBR Wet-Blood Decal Engine (src/renderer/blood_decals.c).
 * Separate pool so blood spatters never evict bullet holes or blast scorches,
 * cleared live when r_effects_gore 0 (preserving Paintball 2 paint splatters).
 */
typedef float (*r_blood_sky_exposure_fn_t)(int face_index);

void     R_BloodDecals_SetWorld(const bsp_t *bsp, uint32_t world_generation);
void     R_BloodDecals_Clear(void);
void     R_BloodDecals_ClearBloodOnly(void);
void     R_BloodDecals_SetSkyExposureHook(r_blood_sky_exposure_fn_t fn);
bool     R_BloodDecals_Add(const vec3_t origin, const vec3_t normal,
                           const vec3_t spray_dir, r_blood_decal_style_t style,
                           uint32_t flags, float scale, float now_time,
                           const vec3_t baked_light_rgb);
uint32_t R_BloodDecals_BuildIndexedBatch(const r_fx_view_frustum_t *view,
                                         const r_blood_decal_vertex_t **out_verts,
                                         uint32_t *out_vert_count,
                                         uint32_t *out_revision,
                                         uint16_t *out_indices,
                                         uint32_t max_indices);
uint32_t R_BloodDecals_BuildPbrVertices(const r_fx_view_frustum_t *view,
                                        r_blood_decal_vertex_t *out_verts,
                                        uint32_t max_verts);
uint32_t R_BloodDecals_GetActiveCount(void);
uint32_t R_BloodDecals_GetVertexArenaCount(void);
bool     R_BloodDecals_HasPaint(void);
