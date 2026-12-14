/*
Copyright (C) 2026 fnTech2 contributors

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.
*/

/*
 * REND-20: Shape-preserving load-time Phong model subdivision
 * (r_model_subdivision 0|1|2, r_model_subdivision_crease) with 3D UV-seam
 * welding (0 cracks), dihedral crease & flat-cap preservation, top-4
 * normalized skinning weights, and strict base-vertex [0..base_num_verts-1]
 * collision/bounds isolation.
 */

#pragma once

#include "shared/shared.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    vec3_t   pos;
    vec3_t   normal;
    float    uv[2];
    uint16_t joints[4];
    float    weights[4];
} r_subdiv_vertex_t;

typedef struct {
    r_subdiv_vertex_t *vertices;
    uint32_t           num_vertices;
    uint32_t           base_num_vertices; /* [0..base_num_vertices-1] untouched for bounds/collision */
    uint32_t          *indices;
    uint32_t           num_indices;
    vec3_t             base_mins;
    vec3_t             base_maxs;
    uint32_t           seam_welds;
    uint32_t           crease_edges;
} r_subdiv_mesh_t;

/* Cvars */
void  R_ModelSubdiv_RegisterCvars(void);
int   R_ModelSubdiv_GetLevel(void);
float R_ModelSubdiv_GetCreaseDegrees(void);

/*
 * Subdivide a triangle mesh by `level` passes (0 = copy, 1 = 4x tris, 2 = 16x tris)
 * using crease-preserving Phong tessellation with 3D UV-seam welding.
 * Guarantees:
 *   - out->vertices[0 .. base_num_vertices - 1] have IDENTICAL positions to input
 *   - out->base_mins / out->base_maxs are computed strictly from base vertices
 *   - coincident 3D seam edges produce identical midpoint positions (0 cracks)
 *   - top-4 skinning weights remain normalized (sum == 1.0 when skinned)
 */
bool R_ModelSubdiv_Apply(const r_subdiv_vertex_t *in_verts,
                         uint32_t in_num_verts,
                         const uint32_t *in_indices,
                         uint32_t in_num_indices,
                         int level,
                         float crease_degrees,
                         bool has_skinning,
                         r_subdiv_mesh_t *out_mesh);

/*
 * Topology-locked multi-frame subdivision for vertex-animated meshes (MD2/MD3/MDL).
 * Locks seam welds, dihedral creases, and edge-split vertex indices on frame 0
 * so all `num_frames` frames share identical vertex counts and triangle indices.
 * `in_frames` holds `num_frames * in_num_verts` vertices; `out_frames_verts`
 * receives a malloc'd array of `num_frames * out_num_verts` subdivided vertices.
 */
bool R_ModelSubdiv_ApplyMultiFrame(const r_subdiv_vertex_t *in_frames,
                                   uint32_t num_frames,
                                   uint32_t in_num_verts,
                                   const uint32_t *in_indices,
                                   uint32_t in_num_indices,
                                   int level,
                                   float crease_degrees,
                                   bool has_skinning,
                                   r_subdiv_vertex_t **out_frames_verts,
                                   uint32_t *out_num_verts,
                                   uint32_t **out_indices,
                                   uint32_t *out_num_indices);

void R_ModelSubdiv_Free(r_subdiv_mesh_t *mesh);

/* Compute strict AABB bounds exclusively over base vertices [0..base_num_vertices-1] */
void R_ModelSubdiv_ComputeBaseBounds(const r_subdiv_mesh_t *mesh,
                                     vec3_t out_mins, vec3_t out_maxs);

#ifdef __cplusplus
}
#endif
