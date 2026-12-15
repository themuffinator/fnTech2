/*
Copyright (C) 2026 fnTech2 contributors

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.
*/

#include "renderer/decals.h"
#include "common/common.h"
#include "common/cvar.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

static cvar_t *r_decals;
static cvar_t *r_decal_max;
static cvar_t *r_decal_time;

typedef struct {
    const bsp_t     *world;
    uint32_t        world_generation;
    r_decal_poly_t  *ring;
    uint32_t        ring_capacity;
    uint32_t        ring_head;
    uint32_t        ring_count;
    bool            initialized;
} r_decal_state_t;

static r_decal_state_t r_decal_state;

int R_Decal_ClipPolygonByPlane(const vec3_t *in_pts, int in_count,
                               const vec3_t plane_normal, float plane_dist,
                               vec3_t *out_pts, int max_out)
{
    if (!in_pts || !out_pts || in_count < 3 || max_out < 3)
        return 0;

    float dists[R_DECAL_MAX_VERTS_PER_POLY + 8];
    const int capped_in = min(in_count, (int)q_countof(dists));
    const float eps = 0.01f;

    for (int i = 0; i < capped_in; i++) {
        dists[i] = DotProduct(in_pts[i], plane_normal) - plane_dist;
    }

    int out_count = 0;
    for (int i = 0; i < capped_in; i++) {
        const int next = (i + 1) % capped_in;
        const float d0 = dists[i];
        const float d1 = dists[next];
        const bool in0 = d0 >= -eps;
        const bool in1 = d1 >= -eps;

        if (in0) {
            if (out_count < max_out) {
                VectorCopy(in_pts[i], out_pts[out_count]);
                out_count++;
            }
        }
        if (in0 != in1) {
            float denom = d0 - d1;
            float t = (fabsf(denom) > 1e-6f) ? (d0 / denom) : 0.5f;
            t = Q_clipf(t, 0.0f, 1.0f);
            if (out_count < max_out) {
                out_pts[out_count][0] = in_pts[i][0] + t * (in_pts[next][0] - in_pts[i][0]);
                out_pts[out_count][1] = in_pts[i][1] + t * (in_pts[next][1] - in_pts[i][1]);
                out_pts[out_count][2] = in_pts[i][2] + t * (in_pts[next][2] - in_pts[i][2]);
                out_count++;
            }
        }
    }

    return out_count >= 3 ? out_count : 0;
}

static void R_Decal_MakeBasis(const vec3_t normal, float angle_rad,
                              vec3_t out_right, vec3_t out_up)
{
    vec3_t ref_up = { 0.0f, 0.0f, 1.0f };
    if (fabsf(normal[2]) > 0.9f) {
        VectorSet(ref_up, 0.0f, 1.0f, 0.0f);
    }

    vec3_t base_right, base_up;
    CrossProduct(ref_up, normal, base_right);
    if (VectorNormalize(base_right) < 1e-5f) {
        VectorSet(base_right, 1.0f, 0.0f, 0.0f);
    }
    CrossProduct(normal, base_right, base_up);
    VectorNormalize(base_up);

    const float c = cosf(angle_rad);
    const float s = sinf(angle_rad);
    for (int i = 0; i < 3; i++) {
        out_right[i] = base_right[i] * c + base_up[i] * s;
        out_up[i]    = -base_right[i] * s + base_up[i] * c;
    }
}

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
                              int *out_count)
{
    if (!impact_origin || !impact_normal || !face_normal || !face_verts ||
        !out_verts || !out_uvs || !out_count || face_num_verts < 3 ||
        radius <= 0.1f || max_out < 3) {
        return false;
    }

    *out_count = 0;

    /* Reject back-facing or nearly perpendicular faces. */
    const float align = DotProduct(face_normal, impact_normal);
    if (align < 0.25f)
        return false;

    /* Reject faces too far from the impact point along the face plane. */
    const float plane_delta = DotProduct(impact_origin, face_normal) - face_dist;
    if (fabsf(plane_delta) > radius * 0.75f + 2.0f)
        return false;

    /* Project impact onto face plane (with tiny outward push to prevent coplanar clipping drift). */
    vec3_t center;
    VectorMA(impact_origin, -plane_delta, face_normal, center);

    vec3_t right, up;
    R_Decal_MakeBasis(face_normal, angle_rad, right, up);

    /* Initial 4-vertex decal quad in the face plane (CCW around face_normal). */
    vec3_t buf_a[R_DECAL_MAX_VERTS_PER_POLY];
    vec3_t buf_b[R_DECAL_MAX_VERTS_PER_POLY];
    const float r = radius;
    for (int i = 0; i < 3; i++) {
        buf_a[0][i] = center[i] - right[i] * r - up[i] * r;
        buf_a[1][i] = center[i] + right[i] * r - up[i] * r;
        buf_a[2][i] = center[i] + right[i] * r + up[i] * r;
        buf_a[3][i] = center[i] - right[i] * r + up[i] * r;
    }
    int count = 4;

    /* Determine winding orientation of face_verts relative to face_normal so
     * inward edge normals always point into the face interior regardless of
     * CW vs CCW BSP winding convention. */
    vec3_t face_centroid = { 0.0f, 0.0f, 0.0f };
    for (int i = 0; i < face_num_verts; i++) {
        VectorAdd(face_centroid, face_verts[i], face_centroid);
    }
    VectorScale(face_centroid, 1.0f / (float)face_num_verts, face_centroid);

    vec3_t *src = buf_a;
    vec3_t *dst = buf_b;
    for (int i = 0; i < face_num_verts; i++) {
        const vec3_t *v0 = &face_verts[i];
        const vec3_t *v1 = &face_verts[(i + 1) % face_num_verts];
        vec3_t edge, edge_n;
        VectorSubtract(*v1, *v0, edge);
        if (VectorLengthSquared(edge) < 1e-6f)
            continue;
        CrossProduct(face_normal, edge, edge_n);
        if (VectorNormalize(edge_n) < 1e-6f)
            continue;

        /* Flip edge normal if it points away from the face centroid. */
        vec3_t to_center;
        VectorSubtract(face_centroid, *v0, to_center);
        if (DotProduct(edge_n, to_center) < 0.0f) {
            VectorNegate(edge_n, edge_n);
        }

        const float edge_d = DotProduct(edge_n, *v0);
        count = R_Decal_ClipPolygonByPlane(src, count, edge_n, edge_d,
                                           dst, R_DECAL_MAX_VERTS_PER_POLY);
        if (count < 3)
            return false;

        vec3_t *tmp = src;
        src = dst;
        dst = tmp;
    }

    /* Check non-degenerate area. */
    float area2 = 0.0f;
    for (int i = 1; i + 1 < count; i++) {
        vec3_t e1, e2, cross;
        VectorSubtract(src[i], src[0], e1);
        VectorSubtract(src[i + 1], src[0], e2);
        CrossProduct(e1, e2, cross);
        area2 += VectorLength(cross);
    }
    if (area2 < 0.05f)
        return false;

    const int final_count = min(count, max_out);
    const float inv_2r = 0.5f / radius;
    for (int i = 0; i < final_count; i++) {
        VectorCopy(src[i], out_verts[i]);
        vec3_t rel;
        VectorSubtract(src[i], center, rel);
        out_uvs[i][0] = DotProduct(rel, right) * inv_2r + 0.5f;
        out_uvs[i][1] = DotProduct(rel, up) * inv_2r + 0.5f;
    }
    *out_count = final_count;
    return true;
}

void R_Decal_TileUV(r_decal_kind_t kind, float local_u, float local_v,
                    float *out_u, float *out_v)
{
    int idx = (int)kind;
    if (idx < 0 || idx >= R_DECAL_COUNT)
        idx = R_DECAL_BULLET;
    const int col = idx % R_DECAL_ATLAS_COLS;
    const int row = idx / R_DECAL_ATLAS_COLS;
    const float pad = 1.5f / (float)R_DECAL_ATLAS_TILE_SIZE;
    const float u = pad + Q_clipf(local_u, 0.0f, 1.0f) * (1.0f - 2.0f * pad);
    const float v = pad + Q_clipf(local_v, 0.0f, 1.0f) * (1.0f - 2.0f * pad);
    if (out_u)
        *out_u = ((float)col + u) / (float)R_DECAL_ATLAS_COLS;
    if (out_v)
        *out_v = ((float)row + v) / (float)R_DECAL_ATLAS_ROWS;
}

static float R_Decal_Hash2D(int x, int y, uint32_t seed)
{
    uint32_t h = (uint32_t)(x * 374761393) ^ (uint32_t)(y * 668265263) ^ (seed * 1274126177u);
    h = (h ^ (h >> 13)) * 1274126177u;
    h ^= (h >> 16);
    return (float)(h & 0xffffu) * (1.0f / 65535.0f);
}

static float R_Decal_ValueNoise(float x, float y, uint32_t seed)
{
    int ix = (int)floorf(x);
    int iy = (int)floorf(y);
    float fx = x - (float)ix;
    float fy = y - (float)iy;
    fx = fx * fx * (3.0f - 2.0f * fx);
    fy = fy * fy * (3.0f - 2.0f * fy);
    float v00 = R_Decal_Hash2D(ix,     iy,     seed);
    float v10 = R_Decal_Hash2D(ix + 1, iy,     seed);
    float v01 = R_Decal_Hash2D(ix,     iy + 1, seed);
    float v11 = R_Decal_Hash2D(ix + 1, iy + 1, seed);
    float a = v00 + (v10 - v00) * fx;
    float b = v01 + (v11 - v01) * fx;
    return a + (b - a) * fy;
}

static void R_Decal_WriteTilePixel(byte *atlas, int tile_idx, int px, int py,
                                   float r, float g, float b, float a)
{
    const int col = tile_idx % R_DECAL_ATLAS_COLS;
    const int row = tile_idx / R_DECAL_ATLAS_COLS;
    const int x = col * R_DECAL_ATLAS_TILE_SIZE + px;
    const int y = row * R_DECAL_ATLAS_TILE_SIZE + py;
    byte *dst = atlas + (y * R_DECAL_ATLAS_WIDTH + x) * 4;
    dst[0] = (byte)Q_clip((int)(r * 255.0f + 0.5f), 0, 255);
    dst[1] = (byte)Q_clip((int)(g * 255.0f + 0.5f), 0, 255);
    dst[2] = (byte)Q_clip((int)(b * 255.0f + 0.5f), 0, 255);
    dst[3] = (byte)Q_clip((int)(a * 255.0f + 0.5f), 0, 255);
}

void R_Decal_GenerateAtlasRGBA(byte *rgba_out)
{
    if (!rgba_out)
        return;

    memset(rgba_out, 0, R_DECAL_ATLAS_WIDTH * R_DECAL_ATLAS_HEIGHT * 4);

    for (int kind = 0; kind < R_DECAL_COUNT; kind++) {
        for (int py = 0; py < R_DECAL_ATLAS_TILE_SIZE; py++) {
            for (int px = 0; px < R_DECAL_ATLAS_TILE_SIZE; px++) {
                const float u = ((float)px + 0.5f) / (float)R_DECAL_ATLAS_TILE_SIZE;
                const float v = ((float)py + 0.5f) / (float)R_DECAL_ATLAS_TILE_SIZE;
                const float dx = u * 2.0f - 1.0f;
                const float dy = v * 2.0f - 1.0f;
                const float dist = sqrtf(dx * dx + dy * dy);
                const float ang = atan2f(dy, dx);
                const float n1 = R_Decal_ValueNoise(u * 8.0f, v * 8.0f, (uint32_t)(kind * 17 + 3));
                const float n2 = R_Decal_ValueNoise(u * 18.0f, v * 18.0f, (uint32_t)(kind * 31 + 11));
                const float fbm = n1 * 0.65f + n2 * 0.35f;

                float cr = 0.0f, cg = 0.0f, cb = 0.0f, ca = 0.0f;
                if (kind == R_DECAL_BULLET) {
                    /* Crisp dark bullet pit with subtle chipped rim */
                    float jagged = dist + (fbm - 0.5f) * 0.18f;
                    float core = 1.0f - Q_clipf((jagged - 0.22f) / 0.18f, 0.0f, 1.0f);
                    float rim = Q_clipf(1.0f - fabsf(jagged - 0.42f) / 0.22f, 0.0f, 1.0f);
                    float crack = powf(fabsf(sinf(ang * 5.0f + n1 * 2.5f)), 8.0f) *
                                  Q_clipf(1.0f - dist / 0.85f, 0.0f, 1.0f);
                    ca = Q_clipf(core * 0.92f + rim * 0.42f + crack * 0.35f, 0.0f, 1.0f);
                    float shade = 0.06f + rim * 0.26f;
                    cr = shade;
                    cg = shade * 0.96f;
                    cb = shade * 0.92f;
                } else if (kind == R_DECAL_SCORCH) {
                    /* Radial soot & blast scorch cloud */
                    float rays = 0.5f + 0.5f * sinf(ang * 7.0f + n1 * 4.0f);
                    float rad = dist / (0.72f + fbm * 0.24f + rays * 0.08f);
                    float falloff = Q_clipf(1.0f - rad, 0.0f, 1.0f);
                    ca = powf(falloff, 1.35f) * 0.88f;
                    float soot = 0.04f + (1.0f - falloff) * 0.10f;
                    cr = soot * 1.1f;
                    cg = soot * 0.95f;
                    cb = soot * 0.85f;
                } else if (kind == R_DECAL_BLASTER) {
                    /* Charred ring with hot amber/plasma center */
                    float rad = dist + (fbm - 0.5f) * 0.14f;
                    float char_ring = Q_clipf(1.0f - rad / 0.85f, 0.0f, 1.0f);
                    float hot = Q_clipf(1.0f - rad / 0.36f, 0.0f, 1.0f);
                    ca = powf(char_ring, 1.2f) * 0.90f;
                    cr = 0.12f + hot * 0.88f;
                    cg = 0.07f + hot * 0.55f;
                    cb = 0.04f + hot * 0.15f;
                } else if (kind == R_DECAL_RAIL) {
                    /* Intense plasma burn scar with bright inner core */
                    float rad = dist + (fbm - 0.5f) * 0.12f;
                    float outer = Q_clipf(1.0f - rad / 0.90f, 0.0f, 1.0f);
                    float core = Q_clipf(1.0f - rad / 0.34f, 0.0f, 1.0f);
                    ca = powf(outer, 1.15f) * 0.92f;
                    cr = 0.08f + core * 0.55f;
                    cg = 0.12f + core * 0.78f;
                    cb = 0.18f + core * 0.82f;
                } else if (kind == R_DECAL_BLOOD) {
                    /* Organic multi-lobe blood splatter */
                    float lobes = 0.55f + 0.22f * sinf(ang * 3.0f + 0.7f) +
                                  0.14f * cosf(ang * 5.0f - 1.2f) + (fbm - 0.5f) * 0.32f;
                    float edge = Q_clipf((lobes - dist) / 0.10f, 0.0f, 1.0f);
                    ca = edge * (0.72f + 0.22f * n2);
                    cr = 0.42f + 0.18f * (1.0f - dist);
                    cg = 0.02f + 0.02f * n1;
                    cb = 0.02f + 0.02f * n1;
                }

                /* Soft outer tile margin guard so linear filtering never bleeds neighbors. */
                float border = Q_clipf((0.96f - dist) / 0.10f, 0.0f, 1.0f);
                ca *= border;
                R_Decal_WriteTilePixel(rgba_out, kind, px, py, cr, cg, cb, ca);
            }
        }
    }
}

static void R_Decals_EnsureCapacity(uint32_t cap)
{
    if (cap > R_DECAL_RING_HARD_LIMIT)
        cap = R_DECAL_RING_HARD_LIMIT;
    if (cap == r_decal_state.ring_capacity)
        return;

    free(r_decal_state.ring);
    r_decal_state.ring = NULL;
    r_decal_state.ring_capacity = 0;
    r_decal_state.ring_head = 0;
    r_decal_state.ring_count = 0;

    if (cap > 0) {
        r_decal_state.ring = calloc(cap, sizeof(*r_decal_state.ring));
        if (r_decal_state.ring)
            r_decal_state.ring_capacity = cap;
    }
}

void R_Decals_Init(void)
{
    if (!r_decals)
        r_decals = Cvar_Get("r_decals", "0", CVAR_ARCHIVE);
    if (!r_decal_max)
        r_decal_max = Cvar_Get("r_decal_max", "512", CVAR_ARCHIVE);
    if (!r_decal_time)
        r_decal_time = Cvar_Get("r_decal_time", "30", CVAR_ARCHIVE);
    r_decal_state.initialized = true;
}

void R_Decals_Shutdown(void)
{
    free(r_decal_state.ring);
    memset(&r_decal_state, 0, sizeof(r_decal_state));
}

void R_Decals_Clear(void)
{
    r_decal_state.ring_head = 0;
    r_decal_state.ring_count = 0;
}

void R_Decals_SetWorld(const bsp_t *bsp)
{
    if (!r_decal_state.initialized)
        R_Decals_Init();

    if (r_decal_state.world != bsp) {
        r_decal_state.world = bsp;
        r_decal_state.world_generation++;
        R_Decals_Clear();
    }
}

bool R_Decals_Enabled(void)
{
    return r_decals && r_decals->integer > 0;
}

static bool R_Decals_FaceEligible(const mface_t *face)
{
    if (!face || !face->plane || !face->texinfo || face->numsurfedges < 3)
        return false;
    const int bad_flags = SURF_SKY | SURF_NODRAW | SURF_WARP | SURF_TRANS_MASK | SURF_FLOWING;
    if ((face->drawflags & bad_flags) || (face->texinfo->draw_flags & bad_flags))
        return false;
    return true;
}

static void R_Decals_CollectNodeFaces(const bsp_t *bsp, const mnode_t *node,
                                      const vec3_t origin, const vec3_t normal,
                                      float radius, float angle_rad,
                                      r_decal_kind_t kind, color_t color,
                                      float now_time, float lifetime,
                                      int *emitted)
{
    if (!node || *emitted >= 8)
        return;

    /* Leaf node */
    if (!node->plane) {
        const mleaf_t *leaf = (const mleaf_t *)node;
        if (!leaf->firstleafface || leaf->numleaffaces <= 0)
            return;

        for (int i = 0; i < leaf->numleaffaces && *emitted < 8; i++) {
            const mface_t *face = leaf->firstleafface[i];
            if (!R_Decals_FaceEligible(face))
                continue;

            int face_idx = (int)(face - bsp->faces);
            if (face_idx < 0 || face_idx >= bsp->numfaces)
                continue;

            /* Extract face polygon vertices (bounded to stack buffer). */
            vec3_t face_verts[64];
            if (face->numsurfedges > (int)q_countof(face_verts))
                continue;

            bool ok = true;
            for (int v = 0; v < face->numsurfedges; v++) {
                const msurfedge_t *se = &face->firstsurfedge[v];
                if ((int)se->edge >= bsp->numedges) {
                    ok = false;
                    break;
                }
                uint32_t vidx = bsp->edges[se->edge].v[se->vert];
                if ((int)vidx >= bsp->numvertices) {
                    ok = false;
                    break;
                }
                VectorCopy(bsp->vertices[vidx].point, face_verts[v]);
            }
            if (!ok)
                continue;

            vec3_t fn;
            float fd;
            if (face->drawflags & DSURF_PLANEBACK) {
                VectorNegate(face->plane->normal, fn);
                fd = -face->plane->dist;
            } else {
                VectorCopy(face->plane->normal, fn);
                fd = face->plane->dist;
            }

            vec3_t clipped_pos[R_DECAL_MAX_VERTS_PER_POLY];
            vec2_t clipped_uv[R_DECAL_MAX_VERTS_PER_POLY];
            int clipped_count = 0;
            if (!R_Decal_ClipToConvexFace(origin, normal, radius, angle_rad,
                                          fn, fd, face_verts, face->numsurfedges,
                                          clipped_pos, clipped_uv,
                                          R_DECAL_MAX_VERTS_PER_POLY,
                                          &clipped_count)) {
                continue;
            }

            /* Avoid duplicate projection onto the same face within the same impact call. */
            bool dup = false;
            const uint32_t check_n = min((uint32_t)(*emitted), r_decal_state.ring_capacity);
            for (uint32_t k = 0; k < check_n; k++) {
                uint32_t prev_slot = (r_decal_state.ring_head + r_decal_state.ring_capacity - 1u - k) %
                                     r_decal_state.ring_capacity;
                if (r_decal_state.ring[prev_slot].face_index == face_idx &&
                    r_decal_state.ring[prev_slot].spawn_time == now_time) {
                    dup = true;
                    break;
                }
            }
            if (dup)
                continue;

            r_decal_poly_t *dst = &r_decal_state.ring[r_decal_state.ring_head];
            r_decal_state.ring_head = (r_decal_state.ring_head + 1u) % r_decal_state.ring_capacity;
            if (r_decal_state.ring_count < r_decal_state.ring_capacity)
                r_decal_state.ring_count++;

            dst->generation = r_decal_state.world_generation;
            dst->face_index = face_idx;
            dst->kind = kind;
            dst->color = color;
            dst->spawn_time = now_time;
            dst->lifetime = lifetime;
            VectorCopy(fn, dst->normal);
            dst->num_verts = (uint32_t)clipped_count;

            for (int v = 0; v < clipped_count; v++) {
                /* Tiny normal push complements hardware depth bias cleanly. */
                VectorMA(clipped_pos[v], 0.08f, fn, dst->verts[v].pos);
                R_Decal_TileUV(kind, clipped_uv[v][0], clipped_uv[v][1],
                               &dst->verts[v].tc[0], &dst->verts[v].tc[1]);
                float ls = DotProduct(clipped_pos[v], face->lm_axis[0]) + face->lm_offset[0];
                float lt = DotProduct(clipped_pos[v], face->lm_axis[1]) + face->lm_offset[1];
                dst->verts[v].lm_local[0] = ls + 0.5f;
                dst->verts[v].lm_local[1] = lt + 0.5f;
            }
            (*emitted)++;
        }
        return;
    }

    const float dist = DotProduct(origin, node->plane->normal) - node->plane->dist;
    if (dist > -radius - 4.0f) {
        R_Decals_CollectNodeFaces(bsp, node->children[0], origin, normal,
                                  radius, angle_rad, kind, color,
                                  now_time, lifetime, emitted);
    }
    if (dist < radius + 4.0f) {
        R_Decals_CollectNodeFaces(bsp, node->children[1], origin, normal,
                                  radius, angle_rad, kind, color,
                                  now_time, lifetime, emitted);
    }
}

void R_Decals_Add(const vec3_t origin, const vec3_t normal, float radius,
                  float angle_rad, r_decal_kind_t kind, color_t color,
                  float now_time)
{
    if (!r_decal_state.initialized)
        R_Decals_Init();
    if (!r_decals || r_decals->integer <= 0)
        return;
    if (!r_decal_state.world || !r_decal_state.world->nodes || !origin || !normal)
        return;

    int req_max = r_decal_max ? Q_clip(r_decal_max->integer, 0, R_DECAL_RING_HARD_LIMIT)
                              : R_DECAL_DEFAULT_MAX;
    if (req_max <= 0)
        return;
    if (req_max < 8)
        req_max = 8;

    R_Decals_EnsureCapacity((uint32_t)req_max);
    if (!r_decal_state.ring || !r_decal_state.ring_capacity)
        return;

    vec3_t n;
    VectorCopy(normal, n);
    if (VectorNormalize(n) < 1e-4f)
        return;

    float lifetime = r_decal_time ? Q_clipf(r_decal_time->value, 0.0f, 600.0f)
                                  : R_DECAL_DEFAULT_TIME;

    int emitted = 0;
    R_Decals_CollectNodeFaces(r_decal_state.world, r_decal_state.world->nodes,
                              origin, n, radius, angle_rad, kind, color,
                              now_time, lifetime, &emitted);
}

uint32_t R_Decals_CollectActive(const bsp_t *bsp, float now_time,
                                const r_decal_poly_t **out_polys,
                                float *out_alphas,
                                uint32_t max_out)
{
    if (!r_decal_state.initialized || !r_decals || r_decals->integer <= 0)
        return 0;
    if (!bsp || bsp != r_decal_state.world || !r_decal_state.ring ||
        r_decal_state.ring_count == 0 || !out_polys || !out_alphas || max_out == 0) {
        return 0;
    }

    uint32_t written = 0;
    const uint32_t cap = r_decal_state.ring_capacity;
    const uint32_t count = r_decal_state.ring_count;
    const uint32_t start = (r_decal_state.ring_head + cap - count) % cap;

    for (uint32_t i = 0; i < count && written < max_out; i++) {
        const r_decal_poly_t *p = &r_decal_state.ring[(start + i) % cap];
        if (p->generation != r_decal_state.world_generation || p->num_verts < 3)
            continue;
        if (p->face_index < 0 || p->face_index >= bsp->numfaces)
            continue;

        float alpha = 1.0f;
        if (p->lifetime > 0.0f) {
            float age = now_time - p->spawn_time;
            if (age < 0.0f)
                age = 0.0f;
            if (age >= p->lifetime)
                continue;
            float fade_window = min(5.0f, p->lifetime * 0.25f);
            float remain = p->lifetime - age;
            if (fade_window > 0.001f && remain < fade_window) {
                alpha = Q_clipf(remain / fade_window, 0.0f, 1.0f);
            }
        }
        if (alpha <= 0.01f)
            continue;

        out_polys[written] = p;
        out_alphas[written] = alpha;
        written++;
    }

    return written;
}
