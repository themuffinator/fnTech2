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

    /* Check non-degenerate area (coplanar with face_normal -> dot avoids sqrtf). */
    float area2 = 0.0f;
    for (int i = 1; i + 1 < count; i++) {
        vec3_t e1, e2, cross;
        VectorSubtract(src[i], src[0], e1);
        VectorSubtract(src[i + 1], src[0], e2);
        CrossProduct(e1, e2, cross);
        area2 += fabsf(DotProduct(cross, face_normal));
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
                                   int *out_count)
{
    if (!impact_origin || !impact_normal || !tangent_u || !bitangent_v ||
        !face_normal || !face_verts || !out_verts || !out_uvs || !out_count ||
        face_num_verts < 3 || radius_u <= 0.1f || radius_v <= 0.1f || max_out < 3) {
        return false;
    }

    *out_count = 0;

    const float align = DotProduct(face_normal, impact_normal);
    if (align < 0.25f)
        return false;

    const float max_r = max(radius_u, radius_v);
    const float plane_delta = DotProduct(impact_origin, face_normal) - face_dist;
    if (fabsf(plane_delta) > max_r * 0.75f + 2.5f)
        return false;

    vec3_t center;
    VectorMA(impact_origin, -plane_delta, face_normal, center);

    /* Project tangent_u onto face plane and orthonormalize bitangent_v */
    vec3_t right, up;
    VectorMA(tangent_u, -DotProduct(tangent_u, face_normal), face_normal, right);
    if (VectorNormalize(right) < 1e-4f) {
        R_Decal_MakeBasis(face_normal, 0.0f, right, up);
    } else {
        VectorMA(bitangent_v, -DotProduct(bitangent_v, face_normal), face_normal, up);
        VectorMA(up, -DotProduct(up, right), right, up);
        if (VectorNormalize(up) < 1e-4f) {
            CrossProduct(face_normal, right, up);
            VectorNormalize(up);
        }
    }

    vec3_t buf_a[R_DECAL_MAX_VERTS_PER_POLY];
    vec3_t buf_b[R_DECAL_MAX_VERTS_PER_POLY];
    for (int i = 0; i < 3; i++) {
        buf_a[0][i] = center[i] - right[i] * radius_u - up[i] * radius_v;
        buf_a[1][i] = center[i] + right[i] * radius_u - up[i] * radius_v;
        buf_a[2][i] = center[i] + right[i] * radius_u + up[i] * radius_v;
        buf_a[3][i] = center[i] - right[i] * radius_u + up[i] * radius_v;
    }
    int count = 4;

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

    float area2 = 0.0f;
    for (int i = 1; i + 1 < count; i++) {
        vec3_t e1, e2, cross;
        VectorSubtract(src[i], src[0], e1);
        VectorSubtract(src[i + 1], src[0], e2);
        CrossProduct(e1, e2, cross);
        area2 += fabsf(DotProduct(cross, face_normal));
    }
    if (area2 < 0.05f)
        return false;

    const int final_count = min(count, max_out);
    const float inv_2ru = 0.5f / radius_u;
    const float inv_2rv = 0.5f / radius_v;
    for (int i = 0; i < final_count; i++) {
        VectorCopy(src[i], out_verts[i]);
        vec3_t rel;
        VectorSubtract(src[i], center, rel);
        out_uvs[i][0] = DotProduct(rel, right) * inv_2ru + 0.5f;
        out_uvs[i][1] = DotProduct(rel, up) * inv_2rv + 0.5f;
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

void R_Decal_Grid4x4TileUV(uint32_t tile, float local_u, float local_v,
                           float pad_texels, float tile_dim,
                           float *out_u, float *out_v)
{
    uint32_t col = tile & 3u;
    uint32_t row = (tile >> 2u) & 3u;
    float pad = tile_dim > 1.0f ? (pad_texels / tile_dim) : 0.004f;
    float u = pad + Q_clipf(local_u, 0.0f, 1.0f) * (1.0f - 2.0f * pad);
    float v = pad + Q_clipf(local_v, 0.0f, 1.0f) * (1.0f - 2.0f * pad);
    if (out_u)
        *out_u = ((float)col + u) * 0.25f;
    if (out_v)
        *out_v = ((float)row + v) * 0.25f;
}

static float R_Decal_Hash2D(int x, int y, uint32_t seed)
{
    uint32_t h = ((uint32_t)x * 374761393u) ^ ((uint32_t)y * 668265263u) ^ (seed * 1274126177u);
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
    R_BloodDecals_Clear();
}

void R_Decals_Clear(void)
{
    r_decal_state.ring_head = 0;
    r_decal_state.ring_count = 0;
    R_BloodDecals_Clear();
}

void R_Decals_FallbackToLegacyAtlas(void)
{
    if (!r_decal_state.ring || r_decal_state.ring_count == 0)
        return;
    const uint32_t cap = r_decal_state.ring_capacity;
    for (uint32_t i = 0; i < r_decal_state.ring_count; i++) {
        uint32_t slot = (r_decal_state.ring_head + cap - 1u - i) % cap;
        r_decal_poly_t *p = &r_decal_state.ring[slot];
        if (!p->use_enhanced_atlas)
            continue;
        const float col_u = (float)(p->atlas_tile & 3u) * 0.25f;
        const float row_v = (float)(p->atlas_tile >> 2u) * 0.25f;
        for (uint32_t v = 0; v < p->num_verts; v++) {
            float lu = Q_clipf((p->verts[v].tc[0] - col_u) * 4.0f, 0.0f, 1.0f);
            float lv = Q_clipf((p->verts[v].tc[1] - row_v) * 4.0f, 0.0f, 1.0f);
            R_Decal_TileUV(p->kind, lu, lv, &p->verts[v].tc[0], &p->verts[v].tc[1]);
        }
        p->use_enhanced_atlas = false;
        p->glow_seconds = 0.0f;
    }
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
    if (!face || !face->plane || !face->texinfo || !face->firstsurfedge || face->numsurfedges < 3)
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
                                      int *emitted, int emitted_faces[8])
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

            /* Fast duplicate face check across multi-leaf BSP faces BEFORE vertex extraction. */
            bool dup = false;
            for (int k = 0; k < *emitted; k++) {
                if (emitted_faces[k] == face_idx) {
                    dup = true;
                    break;
                }
            }
            if (dup)
                continue;

            /* Fast plane alignment & distance cull BEFORE extracting face vertices. */
            vec3_t fn;
            float fd;
            if (face->drawflags & DSURF_PLANEBACK) {
                VectorNegate(face->plane->normal, fn);
                fd = -face->plane->dist;
            } else {
                VectorCopy(face->plane->normal, fn);
                fd = face->plane->dist;
            }
            if (DotProduct(fn, normal) < 0.25f)
                continue;
            const float plane_delta = DotProduct(origin, fn) - fd;
            if (fabsf(plane_delta) > radius * 0.75f + 2.5f)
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
            VectorCopy(origin, dst->origin);
            dst->radius = radius;
            VectorCopy(fn, dst->normal);
            VectorClear(dst->glow_rgb);
            dst->glow_seconds = 0.0f;
            dst->atlas_tile = 0u;
            dst->impact_kind = 0xFFu;
            dst->use_enhanced_atlas = false;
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
            emitted_faces[(*emitted)++] = face_idx;
        }
        return;
    }

    const float dist = DotProduct(origin, node->plane->normal) - node->plane->dist;
    if (dist > -radius - 4.0f) {
        R_Decals_CollectNodeFaces(bsp, node->children[0], origin, normal,
                                  radius, angle_rad, kind, color,
                                  now_time, lifetime, emitted, emitted_faces);
    }
    if (dist < radius + 4.0f) {
        R_Decals_CollectNodeFaces(bsp, node->children[1], origin, normal,
                                  radius, angle_rad, kind, color,
                                  now_time, lifetime, emitted, emitted_faces);
    }
}

static int R_Decals_AddInternal(const vec3_t origin, const vec3_t normal, float radius,
                                float angle_rad, r_decal_kind_t kind, color_t color,
                                float now_time)
{
    if (!r_decal_state.initialized)
        R_Decals_Init();
    if (!r_decals || r_decals->integer <= 0)
        return 0;
    if (!r_decal_state.world || !r_decal_state.world->nodes || !origin || !normal)
        return 0;

    int req_max = r_decal_max ? Q_clip(r_decal_max->integer, 0, R_DECAL_RING_HARD_LIMIT)
                              : R_DECAL_DEFAULT_MAX;
    if (req_max <= 0)
        return 0;
    if (req_max < 8)
        req_max = 8;

    R_Decals_EnsureCapacity((uint32_t)req_max);
    if (!r_decal_state.ring || !r_decal_state.ring_capacity)
        return 0;

    vec3_t n;
    VectorCopy(normal, n);
    if (VectorNormalize(n) < 1e-4f)
        return 0;

    float lifetime = r_decal_time ? Q_clipf(r_decal_time->value, 0.0f, 600.0f)
                                  : R_DECAL_DEFAULT_TIME;

    int emitted = 0;
    int emitted_faces[8];
    R_Decals_CollectNodeFaces(r_decal_state.world, r_decal_state.world->nodes,
                              origin, n, radius, angle_rad, kind, color,
                              now_time, lifetime, &emitted, emitted_faces);
    return emitted;
}

void R_Decals_Add(const vec3_t origin, const vec3_t normal, float radius,
                  float angle_rad, r_decal_kind_t kind, color_t color,
                  float now_time)
{
    (void)R_Decals_AddInternal(origin, normal, radius, angle_rad, kind, color, now_time);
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

    /* Iterate newest-to-oldest so recent combat marks are never dropped when count > max_out,
     * then reverse the collected slice to preserve oldest-to-newest painter's order. */
    uint32_t written = 0;
    const uint32_t cap = r_decal_state.ring_capacity;
    const uint32_t count = r_decal_state.ring_count;

    for (uint32_t i = 0; i < count && written < max_out; i++) {
        uint32_t slot = (r_decal_state.ring_head + cap - 1u - i) % cap;
        const r_decal_poly_t *p = &r_decal_state.ring[slot];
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

    for (uint32_t l = 0, r = written; l + 1u < r; l++, r--) {
        const r_decal_poly_t *tp = out_polys[l];
        out_polys[l] = out_polys[r - 1u];
        out_polys[r - 1u] = tp;
        float ta = out_alphas[l];
        out_alphas[l] = out_alphas[r - 1u];
        out_alphas[r - 1u] = ta;
    }

    return written;
}

/* =========================================================================
 * REND-22: Enhanced Multi-Variant Impact Marks + Dedicated PBR Wet-Blood Pool
 * ========================================================================= */

static uint32_t r_decal_rng = 0x9E3779B9u;

static float R_Decal_Rand01(void)
{
    r_decal_rng ^= r_decal_rng << 13u;
    r_decal_rng ^= r_decal_rng >> 17u;
    r_decal_rng ^= r_decal_rng << 5u;
    return (float)(r_decal_rng >> 8u) * (1.0f / 16777216.0f);
}

typedef struct {
    uint8_t tile_base;
    uint8_t variants;
    float   radius_min;
    float   radius_max;
    vec3_t  glow_rgb;
    float   glow_seconds;
    r_decal_kind_t legacy_kind;
} r_impact_style_t;

static const r_impact_style_t k_impact_styles[R_IMPACT_DECAL_KIND_COUNT] = {
    /* BULLET */        {  0u, 4u,  3.4f,  4.4f, { 0.0f,  0.0f,  0.0f  }, 0.0f, R_DECAL_BULLET  },
    /* PELLET */        { 13u, 3u,  2.1f,  2.8f, { 0.0f,  0.0f,  0.0f  }, 0.0f, R_DECAL_BULLET  },
    /* FLECHETTE */     { 13u, 3u,  1.8f,  2.3f, { 0.0f,  0.0f,  0.0f  }, 0.0f, R_DECAL_BULLET  },
    /* BLASTER */       {  8u, 2u,  5.0f,  6.2f, { 1.0f,  0.72f, 0.22f }, 1.2f, R_DECAL_BLASTER },
    /* RAIL */          { 10u, 2u,  7.0f,  8.6f, { 0.45f, 0.65f, 1.0f  }, 1.6f, R_DECAL_RAIL    },
    /* EXPLOSION */     {  4u, 4u, 32.0f, 40.0f, { 1.0f,  0.50f, 0.12f }, 2.0f, R_DECAL_SCORCH  },
    /* BIG_EXPLOSION */ {  4u, 4u, 62.0f, 74.0f, { 1.0f,  0.50f, 0.12f }, 3.0f, R_DECAL_SCORCH  },
    /* BFG */           {  4u, 4u, 36.0f, 44.0f, { 0.35f, 1.0f,  0.32f }, 2.5f, R_DECAL_SCORCH  },
};

static bool R_Decals_TryCoalesceImpact(const vec3_t origin, const vec3_t normal,
                                       r_impact_decal_kind_t kind,
                                       float radius, const vec3_t glow_rgb,
                                       float glow_seconds, float now_time)
{
    if (!r_decal_state.ring || r_decal_state.ring_count == 0)
        return false;
    const uint32_t cap = r_decal_state.ring_capacity;
    const uint32_t count = r_decal_state.ring_count;
    const float merge_dist_sq = (radius * 0.45f) * (radius * 0.45f);
    bool merged = false;
    for (uint32_t i = 0; i < count; i++) {
        uint32_t slot = (r_decal_state.ring_head + cap - 1u - i) % cap;
        r_decal_poly_t *p = &r_decal_state.ring[slot];
        if (p->generation != r_decal_state.world_generation || p->impact_kind != (uint8_t)kind)
            continue;
        if (p->lifetime > 0.0f && (now_time - p->spawn_time) >= p->lifetime)
            continue;
        if (DotProduct(normal, p->normal) < 0.70f)
            continue;
        vec3_t d;
        VectorSubtract(origin, p->origin, d);
        if (DotProduct(d, d) <= merge_dist_sq) {
            p->spawn_time = now_time;
            if (glow_seconds > 0.0f) {
                VectorCopy(glow_rgb, p->glow_rgb);
                p->glow_seconds = glow_seconds;
            }
            merged = true;
        }
    }
    return merged;
}

bool R_Decals_AddImpact(const vec3_t origin, const vec3_t normal,
                        r_impact_decal_kind_t kind, const float *glow_rgb,
                        float now_time)
{
    if (!r_decal_state.initialized)
        R_Decals_Init();
    if (!r_decals || r_decals->integer <= 0 || !origin || !normal ||
        kind < 0 || kind >= R_IMPACT_DECAL_KIND_COUNT) {
        return false;
    }

    vec3_t norm_n;
    VectorCopy(normal, norm_n);
    if (VectorNormalize(norm_n) < 1e-4f)
        return false;

    const r_impact_style_t *st = &k_impact_styles[kind];
    const float radius = st->radius_min + R_Decal_Rand01() * (st->radius_max - st->radius_min);
    vec3_t use_glow;
    if (glow_rgb) {
        VectorCopy(glow_rgb, use_glow);
    } else {
        VectorCopy(st->glow_rgb, use_glow);
    }

    /* Refresh overlapping live mark(s) of the exact same kind & surface orientation */
    if (R_Decals_TryCoalesceImpact(origin, norm_n, kind, radius, use_glow,
                                   st->glow_seconds, now_time)) {
        return true;
    }

    uint32_t before_head = r_decal_state.ring_head;
    float angle = R_Decal_Rand01() * (float)(2.0 * M_PI);
    int emitted = R_Decals_AddInternal(origin, norm_n, radius, angle, st->legacy_kind, COLOR_WHITE, now_time);
    if (emitted <= 0 || !r_decal_state.ring_capacity)
        return false;

    r_effects_config_t cfg;
    R_EnhancedFX_GetConfig(&cfg);
    const bool use_enhanced = cfg.enabled;
    const float tile_dim = cfg.decal_atlas_dim > 0 ? ((float)cfg.decal_atlas_dim * 0.25f) : 256.0f;
    const uint8_t tile = (uint8_t)(st->tile_base + (uint32_t)(R_Decal_Rand01() * (float)st->variants) % st->variants);
    const uint32_t added = min((uint32_t)emitted, r_decal_state.ring_capacity);
    for (uint32_t k = 0; k < added; k++) {
        uint32_t slot = (before_head + k) % r_decal_state.ring_capacity;
        r_decal_poly_t *p = &r_decal_state.ring[slot];
        VectorCopy(use_glow, p->glow_rgb);
        p->glow_seconds = st->glow_seconds;
        p->atlas_tile = tile;
        p->impact_kind = (uint8_t)kind;
        p->use_enhanced_atlas = use_enhanced;
        if (use_enhanced) {
            /* Remap vertex UVs onto the 4x4 multi-variant impact atlas while preserving local coords */
            vec3_t right, up;
            R_Decal_MakeBasis(p->normal, angle, right, up);
            const float inv_2r = 0.5f / max(radius, 0.1f);
            for (uint32_t v = 0; v < p->num_verts; v++) {
                vec3_t rel;
                VectorSubtract(p->verts[v].pos, origin, rel);
                float lu = DotProduct(rel, right) * inv_2r + 0.5f;
                float lv = DotProduct(rel, up) * inv_2r + 0.5f;
                R_Decal_Grid4x4TileUV(tile, lu, lv, 2.0f, tile_dim,
                                      &p->verts[v].tc[0], &p->verts[v].tc[1]);
            }
        }
    }
    return true;
}

/* ---- Dedicated PBR Wet-Blood Decal Ring Buffer ---- */

#define R_BLOOD_DECAL_HARD_CAP 1024u

typedef struct {
    uint32_t              generation;
    vec3_t                center;
    float                 cull_radius;
    vec3_t                normal;
    vec3_t                tangent;
    float                 tangent_sign;
    vec3_t                baked_light;
    float                 spawn_time;
    float                 lifetime;
    float                 alpha;
    uint8_t               tile;
    uint8_t               seed;
    uint8_t               style;
    uint8_t               flags;
    uint32_t              num_verts;
    vec3_t                pos[R_DECAL_MAX_VERTS_PER_POLY];
    vec2_t                atlas_uv[R_DECAL_MAX_VERTS_PER_POLY];
    vec2_t                local_uv[R_DECAL_MAX_VERTS_PER_POLY];
} r_blood_decal_poly_t;

typedef struct {
    r_blood_decal_poly_t *ring;
    uint32_t              capacity;
    uint32_t              head;
    uint32_t              count;
    uint32_t              paint_count;
    uint32_t              paint_generation;
} r_blood_decal_state_t;

static r_blood_decal_state_t r_blood_state;
static r_blood_sky_exposure_fn_t r_blood_sky_exposure_hook = NULL;

void R_BloodDecals_SetSkyExposureHook(r_blood_sky_exposure_fn_t fn)
{
    r_blood_sky_exposure_hook = fn;
}

typedef struct {
    uint8_t tile_base;
    uint8_t variants;
    float   ru_min, ru_max;
    float   rv_min, rv_max;
    float   alpha;
} r_blood_style_def_t;

static const r_blood_style_def_t k_blood_styles[R_BLOOD_DECAL_STYLE_COUNT] = {
    /* BURST */   {  0u, 4u,  9.5f, 15.5f,  9.5f, 15.5f, 0.90f },
    /* STREAK */  {  4u, 3u, 13.5f, 22.0f,  7.5f, 12.0f, 0.88f },
    /* DRIP */    {  7u, 3u,  9.5f, 14.0f, 14.5f, 22.0f, 0.90f },
    /* POOL */    { 10u, 3u, 17.0f, 27.0f, 17.0f, 27.0f, 0.93f },
    /* DROPLET */ { 13u, 2u,  5.0f,  9.0f,  5.0f,  9.0f, 0.86f },
    /* SKID */    { 15u, 1u, 13.0f, 19.5f,  7.0f, 11.0f, 0.86f },
};

static void R_BloodDecals_EnsureCapacity(uint32_t cap)
{
    if (cap > R_BLOOD_DECAL_HARD_CAP)
        cap = R_BLOOD_DECAL_HARD_CAP;
    if (cap == r_blood_state.capacity)
        return;
    free(r_blood_state.ring);
    r_blood_state.ring = NULL;
    r_blood_state.capacity = 0;
    r_blood_state.head = 0;
    r_blood_state.count = 0;
    r_blood_state.paint_count = 0;
    if (cap > 0) {
        r_blood_state.ring = (r_blood_decal_poly_t *)calloc(cap, sizeof(*r_blood_state.ring));
        if (r_blood_state.ring)
            r_blood_state.capacity = cap;
    }
}

void R_BloodDecals_Clear(void)
{
    r_blood_state.head = 0;
    r_blood_state.count = 0;
    r_blood_state.paint_count = 0;
    if (!R_EnhancedFX_IsEnabled()) {
        free(r_blood_state.ring);
        r_blood_state.ring = NULL;
        r_blood_state.capacity = 0;
    }
}

void R_BloodDecals_ClearBloodOnly(void)
{
    if (!r_blood_state.ring || r_blood_state.count == 0)
        return;
    const uint32_t cap = r_blood_state.capacity;
    uint32_t paint_kept = 0;
    for (uint32_t i = 0; i < r_blood_state.count; i++) {
        uint32_t slot = (r_blood_state.head + cap - 1u - i) % cap;
        r_blood_decal_poly_t *p = &r_blood_state.ring[slot];
        if (p->generation == r_decal_state.world_generation && p->num_verts >= 3) {
            if (p->flags & R_BLOOD_FLAG_PAINT) {
                paint_kept++;
            } else {
                p->num_verts = 0;
                p->generation = 0;
            }
        }
    }
    r_blood_state.paint_count = paint_kept;
    if (paint_kept == 0) {
        r_blood_state.head = 0;
        r_blood_state.count = 0;
    }
}

uint32_t R_BloodDecals_GetActiveCount(void)
{
    return r_blood_state.count;
}

bool R_BloodDecals_HasPaint(void)
{
    return r_blood_state.paint_count > 0 &&
           r_blood_state.count > 0 &&
           r_blood_state.paint_generation == r_decal_state.world_generation;
}

static void R_BloodDecals_CollectNodeFaces(const bsp_t *bsp, const mnode_t *node,
                                           const vec3_t origin, const vec3_t normal,
                                           const vec3_t tan_u, const vec3_t bitan_v,
                                           float ru, float rv, uint8_t tile,
                                           r_blood_decal_style_t style, uint32_t flags,
                                           float alpha, float now_time, float lifetime,
                                           float blood_tile_dim,
                                           const vec3_t baked_light, int *emitted,
                                           int emitted_faces[6])
{
    if (!node || *emitted >= 6)
        return;

    const float max_r = max(ru, rv);
    if (!node->plane) {
        const mleaf_t *leaf = (const mleaf_t *)node;
        if (!leaf->firstleafface || leaf->numleaffaces <= 0)
            return;

        for (int i = 0; i < leaf->numleaffaces && *emitted < 6; i++) {
            const mface_t *face = leaf->firstleafface[i];
            if (!R_Decals_FaceEligible(face))
                continue;

            int face_idx = (int)(face - bsp->faces);
            if (face_idx < 0 || face_idx >= bsp->numfaces)
                continue;

            /* Deduplicate BSP faces spanning multiple leaves BEFORE vertex extraction */
            bool dup = false;
            for (int k = 0; k < *emitted; k++) {
                if (emitted_faces[k] == face_idx) {
                    dup = true;
                    break;
                }
            }
            if (dup)
                continue;

            /* Fast plane alignment & distance cull BEFORE extracting vertices */
            vec3_t fn;
            float fd;
            if (face->drawflags & DSURF_PLANEBACK) {
                VectorNegate(face->plane->normal, fn);
                fd = -face->plane->dist;
            } else {
                VectorCopy(face->plane->normal, fn);
                fd = face->plane->dist;
            }
            if (DotProduct(fn, normal) < 0.25f)
                continue;
            const float plane_delta = DotProduct(origin, fn) - fd;
            if (fabsf(plane_delta) > max_r * 0.75f + 2.5f)
                continue;

            vec3_t face_verts[64];
            if (face->numsurfedges > (int)q_countof(face_verts))
                continue;

            bool ok = true;
            for (int v = 0; v < face->numsurfedges; v++) {
                const msurfedge_t *se = &face->firstsurfedge[v];
                if ((int)se->edge >= bsp->numedges) { ok = false; break; }
                uint32_t vidx = bsp->edges[se->edge].v[se->vert];
                if ((int)vidx >= bsp->numvertices) { ok = false; break; }
                VectorCopy(bsp->vertices[vidx].point, face_verts[v]);
            }
            if (!ok)
                continue;

            vec3_t clipped_pos[R_DECAL_MAX_VERTS_PER_POLY];
            vec2_t clipped_uv[R_DECAL_MAX_VERTS_PER_POLY];
            int clipped_count = 0;
            if (!R_Decal_ClipToConvexFaceAniso(origin, normal, tan_u, bitan_v, ru, rv,
                                               fn, fd, face_verts, face->numsurfedges,
                                               clipped_pos, clipped_uv,
                                               R_DECAL_MAX_VERTS_PER_POLY,
                                               &clipped_count)) {
                continue;
            }

            if (r_blood_state.paint_generation != r_decal_state.world_generation) {
                r_blood_state.paint_count = 0;
                r_blood_state.paint_generation = r_decal_state.world_generation;
            }

            r_blood_decal_poly_t *dst = &r_blood_state.ring[r_blood_state.head];
            if (r_blood_state.count == r_blood_state.capacity &&
                dst->generation == r_decal_state.world_generation &&
                dst->num_verts >= 3 && (dst->flags & R_BLOOD_FLAG_PAINT) &&
                r_blood_state.paint_count > 0) {
                r_blood_state.paint_count--;
            }
            r_blood_state.head = (r_blood_state.head + 1u) % r_blood_state.capacity;
            if (r_blood_state.count < r_blood_state.capacity)
                r_blood_state.count++;

            /* Orthonormalize tangent against actual BSP face normal */
            vec3_t face_t, face_b, cross_nt;
            VectorMA(tan_u, -DotProduct(tan_u, fn), fn, face_t);
            if (VectorNormalize(face_t) < 1e-4f) {
                R_Decal_MakeBasis(fn, 0.0f, face_t, face_b);
            } else {
                VectorMA(bitan_v, -DotProduct(bitan_v, fn), fn, face_b);
                VectorMA(face_b, -DotProduct(face_b, face_t), face_t, face_b);
                if (VectorNormalize(face_b) < 1e-4f) {
                    CrossProduct(fn, face_t, face_b);
                    VectorNormalize(face_b);
                }
            }
            CrossProduct(fn, face_t, cross_nt);
            float sign = (DotProduct(cross_nt, face_b) < 0.0f) ? -1.0f : 1.0f;

            uint32_t out_flags = flags;
            if (fn[2] > 0.35f && r_blood_sky_exposure_hook) {
                float sky_exp = r_blood_sky_exposure_hook(face_idx);
                if (sky_exp > 0.15f)
                    out_flags |= R_BLOOD_FLAG_OUTDOOR;
            }

            dst->generation = r_decal_state.world_generation;
            VectorCopy(origin, dst->center);
            dst->cull_radius = max_r + 6.0f;
            VectorCopy(fn, dst->normal);
            VectorCopy(face_t, dst->tangent);
            dst->tangent_sign = sign;
            if (baked_light) {
                VectorCopy(baked_light, dst->baked_light);
            } else {
                VectorSet(dst->baked_light, 0.55f, 0.55f, 0.55f);
            }
            dst->spawn_time = now_time;
            dst->lifetime = lifetime;
            dst->alpha = alpha;
            dst->tile = tile;
            dst->seed = (uint8_t)(R_Decal_Rand01() * 255.0f);
            dst->style = (uint8_t)style;
            dst->flags = (uint8_t)(out_flags & 0xF0u);
            dst->num_verts = (uint32_t)clipped_count;
            if (dst->flags & R_BLOOD_FLAG_PAINT)
                r_blood_state.paint_count++;

            for (int v = 0; v < clipped_count; v++) {
                VectorMA(clipped_pos[v], 0.10f, fn, dst->pos[v]);
                dst->local_uv[v][0] = clipped_uv[v][0];
                dst->local_uv[v][1] = clipped_uv[v][1];
                R_Decal_Grid4x4TileUV(tile, clipped_uv[v][0], clipped_uv[v][1],
                                      2.0f, blood_tile_dim,
                                      &dst->atlas_uv[v][0], &dst->atlas_uv[v][1]);
            }
            emitted_faces[(*emitted)++] = face_idx;
        }
        return;
    }

    const float dist = DotProduct(origin, node->plane->normal) - node->plane->dist;
    if (dist > -max_r - 4.0f) {
        R_BloodDecals_CollectNodeFaces(bsp, node->children[0], origin, normal,
                                       tan_u, bitan_v, ru, rv, tile, style, flags,
                                       alpha, now_time, lifetime, blood_tile_dim,
                                       baked_light, emitted, emitted_faces);
    }
    if (dist < max_r + 4.0f) {
        R_BloodDecals_CollectNodeFaces(bsp, node->children[1], origin, normal,
                                       tan_u, bitan_v, ru, rv, tile, style, flags,
                                       alpha, now_time, lifetime, blood_tile_dim,
                                       baked_light, emitted, emitted_faces);
    }
}

bool R_BloodDecals_Add(const vec3_t origin, const vec3_t normal,
                       const vec3_t spray_dir, r_blood_decal_style_t style,
                       uint32_t flags, float scale, float now_time,
                       const vec3_t baked_light_rgb)
{
    if (!origin || !normal || style < 0 || style >= R_BLOOD_DECAL_STYLE_COUNT)
        return false;
    if (!r_decal_state.world || !r_decal_state.world->nodes)
        return false;

    r_effects_config_t cfg;
    R_EnhancedFX_GetConfig(&cfg);
    const bool is_paint = (flags & R_BLOOD_FLAG_PAINT) != 0u;
    if (!cfg.gore_enabled && !is_paint)
        return false;

    uint32_t cap = cfg.max_blood_decals;
    if (cap == 0u && is_paint) {
        static const uint32_t k_paint_caps[5] = { 0u, 128u, 256u, 512u, 1024u };
        int q = Q_clip(cfg.quality, 0, 4);
        cap = k_paint_caps[q];
        if (sizeof(void *) <= 4u && cap > 512u)
            cap = 512u;
        if (cap == 0u)
            cap = 192u;
    }
    if (cap == 0u)
        cap = 192u;
    R_BloodDecals_EnsureCapacity(cap);
    if (!r_blood_state.ring || !r_blood_state.capacity)
        return false;

    vec3_t n;
    VectorCopy(normal, n);
    if (VectorNormalize(n) < 1e-4f)
        return false;

    /* Proximity coalescing & re-wetting: prevent rapid-fire weapons (chaingun/SSG)
     * from stacking dozens of identical PBR translucent layers on the exact same spot
     * while preserving natural multi-layer organic buildup (up to 2 overlapping layers). */
    {
        const float min_sep = (style == R_BLOOD_DECAL_POOL) ? 10.0f :
                              (style == R_BLOOD_DECAL_DRIP) ? 6.5f : 5.5f;
        const float min_sep2 = min_sep * min_sep;
        const uint32_t type_mask = R_BLOOD_FLAG_GREEN | R_BLOOD_FLAG_PAINT;
        const uint32_t req_type = flags & type_mask;
        const uint32_t scan = min(r_blood_state.count, 48u);
        uint32_t nearby_hits = 0;
        r_blood_decal_poly_t *closest_match = NULL;
        float closest_d2 = min_sep2;
        for (uint32_t i = 0; i < scan; i++) {
            uint32_t slot = (r_blood_state.head + r_blood_state.capacity - 1u - i) % r_blood_state.capacity;
            r_blood_decal_poly_t *e = &r_blood_state.ring[slot];
            if (e->generation != r_decal_state.world_generation || e->num_verts < 3)
                continue;
            if ((e->flags & type_mask) != req_type)
                continue;
            if ((style == R_BLOOD_DECAL_POOL) != (e->style == R_BLOOD_DECAL_POOL))
                continue;
            if (DotProduct(e->normal, n) < 0.90f)
                continue;
            vec3_t dv;
            VectorSubtract(origin, e->center, dv);
            float d2 = DotProduct(dv, dv);
            if (d2 < min_sep2) {
                nearby_hits++;
                if (d2 <= closest_d2) {
                    closest_d2 = d2;
                    closest_match = e;
                }
            }
        }
        /* Allow 2 overlapping spatters for organic layering; coalesce 3rd+ into a re-wet refresh */
        if (nearby_hits >= 2u && closest_match) {
            closest_match->spawn_time = now_time;
            closest_match->lifetime = cfg.gore_lifetime;
            closest_match->alpha = min(closest_match->alpha + 0.08f, 0.96f);
            return true;
        }
    }

    const r_blood_style_def_t *st = &k_blood_styles[style];
    const float sc = Q_clipf(scale, 0.35f, 2.5f);
    const float ru = (st->ru_min + R_Decal_Rand01() * (st->ru_max - st->ru_min)) * sc;
    const float rv = (st->rv_min + R_Decal_Rand01() * (st->rv_max - st->rv_min)) * sc;

    vec3_t tan_u, bitan_v;
    if (style == R_BLOOD_DECAL_DRIP) {
        /* Align +V strictly downward along projected world gravity (-Z) */
        vec3_t down = { 0.0f, 0.0f, -1.0f };
        VectorMA(down, -DotProduct(down, n), n, bitan_v);
        if (VectorNormalize(bitan_v) < 1e-4f) {
            R_Decal_MakeBasis(n, R_Decal_Rand01() * (float)(2.0 * M_PI), tan_u, bitan_v);
        } else {
            CrossProduct(bitan_v, n, tan_u);
            VectorNormalize(tan_u);
        }
    } else if ((style == R_BLOOD_DECAL_STREAK || style == R_BLOOD_DECAL_SKID) && spray_dir) {
        /* Align +U along projected velocity direction */
        VectorMA(spray_dir, -DotProduct(spray_dir, n), n, tan_u);
        if (VectorNormalize(tan_u) < 1e-4f) {
            R_Decal_MakeBasis(n, R_Decal_Rand01() * (float)(2.0 * M_PI), tan_u, bitan_v);
        } else {
            CrossProduct(n, tan_u, bitan_v);
            VectorNormalize(bitan_v);
        }
    } else {
        R_Decal_MakeBasis(n, R_Decal_Rand01() * (float)(2.0 * M_PI), tan_u, bitan_v);
    }

    uint8_t tile = (uint8_t)(st->tile_base + (uint32_t)(R_Decal_Rand01() * (float)st->variants) % st->variants);
    const float blood_tile_dim = cfg.blood_atlas_dim > 0 ? ((float)cfg.blood_atlas_dim * 0.25f) : 256.0f;
    int emitted = 0;
    int emitted_faces[6];
    R_BloodDecals_CollectNodeFaces(r_decal_state.world, r_decal_state.world->nodes,
                                   origin, n, tan_u, bitan_v, ru, rv, tile, style,
                                   flags, st->alpha, now_time, cfg.gore_lifetime,
                                   blood_tile_dim, baked_light_rgb, &emitted, emitted_faces);
    return emitted > 0;
}

uint32_t R_BloodDecals_BuildPbrVertices(const r_fx_view_frustum_t *view,
                                        r_blood_decal_vertex_t *out_verts,
                                        uint32_t max_verts)
{
    if (!view || !out_verts || max_verts < 3 || !r_blood_state.ring || r_blood_state.count == 0)
        return 0;

    uint32_t written = 0;
    const uint32_t cap = r_blood_state.capacity;
    const uint32_t count = r_blood_state.count;
    const float now = view->time_seconds;

    /* Pass 1: Collect surviving visible decals newest-to-oldest so recent combat
     * spatters/pools never get dropped when hitting max_verts. */
    uint32_t draw_slots[R_BLOOD_DECAL_HARD_CAP];
    float    draw_ages[R_BLOOD_DECAL_HARD_CAP];
    float    draw_fades[R_BLOOD_DECAL_HARD_CAP];
    uint32_t draw_count = 0;
    uint32_t reserved_verts = 0;

    for (uint32_t i = 0; i < count && draw_count < R_BLOOD_DECAL_HARD_CAP; i++) {
        uint32_t slot = (r_blood_state.head + cap - 1u - i) % cap;
        const r_blood_decal_poly_t *p = &r_blood_state.ring[slot];
        if (p->generation != r_decal_state.world_generation || p->num_verts < 3)
            continue;

        float age = now - p->spawn_time;
        if (age < 0.0f)
            age = 0.0f;
        if (p->lifetime > 0.0f && age >= p->lifetime)
            continue;

        /* Quick behind-camera & frustum sphere cull */
        vec3_t rel;
        VectorSubtract(p->center, view->origin, rel);
        float z = DotProduct(rel, view->forward);
        if (z + p->cull_radius < view->near_z || z - p->cull_radius > view->far_z)
            continue;
        float x = DotProduct(rel, view->right);
        float y = DotProduct(rel, view->up);
        float max_x = max(z, 0.0f) * view->tan_half_fov_x + p->cull_radius * 1.45f;
        float max_y = max(z, 0.0f) * view->tan_half_fov_y + p->cull_radius * 1.45f;
        if (fabsf(x) > max_x || fabsf(y) > max_y)
            continue;

        float fade = 1.0f;
        if (p->lifetime > 0.0f) {
            float fade_win = min(6.0f, p->lifetime * 0.2f);
            float rem = p->lifetime - age;
            if (fade_win > 0.01f && rem < fade_win)
                fade = Q_clipf(rem / fade_win, 0.0f, 1.0f);
        }
        if (fade <= 0.005f)
            continue;

        uint32_t tri_verts = (p->num_verts - 2u) * 3u;
        if (reserved_verts + tri_verts > max_verts)
            break;

        draw_slots[draw_count] = slot;
        draw_ages[draw_count] = age;
        draw_fades[draw_count] = fade;
        draw_count++;
        reserved_verts += tri_verts;
    }

    /* Pass 2: Emit triangles oldest-to-newest (painter's order) so fresh glossy
     * crimson blood layers cleanly over older dried blood instead of underneath it. */
    for (uint32_t j = draw_count; j > 0u; j--) {
        const uint32_t idx = j - 1u;
        const r_blood_decal_poly_t *p = &r_blood_state.ring[draw_slots[idx]];
        const float age = draw_ages[idx];
        const float fade = draw_fades[idx];

        uint32_t alpha_byte = (uint32_t)Q_clip((int)(p->alpha * 255.0f + 0.5f), 0, 255);
        float packed_meta = R_BloodDecals_PackMeta(p->style, p->flags, p->seed, alpha_byte);

        for (uint32_t t = 1u; t + 1u < p->num_verts; t++) {
            const uint32_t idxs[3] = { 0u, t, t + 1u };
            for (int k = 0; k < 3; k++) {
                uint32_t vi = idxs[k];
                r_blood_decal_vertex_t *dv = &out_verts[written++];
                dv->pos_weight[0] = p->pos[vi][0];
                dv->pos_weight[1] = p->pos[vi][1];
                dv->pos_weight[2] = p->pos[vi][2];
                dv->pos_weight[3] = fade;
                dv->uv_local[0] = p->atlas_uv[vi][0];
                dv->uv_local[1] = p->atlas_uv[vi][1];
                dv->uv_local[2] = p->local_uv[vi][0];
                dv->uv_local[3] = p->local_uv[vi][1];
                dv->normal_age[0] = p->normal[0];
                dv->normal_age[1] = p->normal[1];
                dv->normal_age[2] = p->normal[2];
                dv->normal_age[3] = age;
                dv->tangent_sign[0] = p->tangent[0];
                dv->tangent_sign[1] = p->tangent[1];
                dv->tangent_sign[2] = p->tangent[2];
                dv->tangent_sign[3] = p->tangent_sign;
                dv->light_meta[0] = p->baked_light[0];
                dv->light_meta[1] = p->baked_light[1];
                dv->light_meta[2] = p->baked_light[2];
                dv->light_meta[3] = packed_meta;
            }
        }
    }
    return written;
}
