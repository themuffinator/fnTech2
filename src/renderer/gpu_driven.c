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

#include "renderer/gpu_driven.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

static void normalize_plane(float p[4])
{
    float len = sqrtf(p[0] * p[0] + p[1] * p[1] + p[2] * p[2]);
    if (len > 1e-6f) {
        float inv = 1.0f / len;
        p[0] *= inv;
        p[1] *= inv;
        p[2] *= inv;
        p[3] *= inv;
    }
}

void R_GpuCull_ExtractFrustumPlanes(const float m[16], float out_planes[6][4])
{
    if (!m || !out_planes) {
        return;
    }
    /* Column-major 4x4 matrix rows: row r = (m[r], m[4+r], m[8+r], m[12+r]) */
    /* Left: row3 + row0 */
    out_planes[0][0] = m[3]  + m[0];
    out_planes[0][1] = m[7]  + m[4];
    out_planes[0][2] = m[11] + m[8];
    out_planes[0][3] = m[15] + m[12];
    /* Right: row3 - row0 */
    out_planes[1][0] = m[3]  - m[0];
    out_planes[1][1] = m[7]  - m[4];
    out_planes[1][2] = m[11] - m[8];
    out_planes[1][3] = m[15] - m[12];
    /* Bottom: row3 + row1 */
    out_planes[2][0] = m[3]  + m[1];
    out_planes[2][1] = m[7]  + m[5];
    out_planes[2][2] = m[11] + m[9];
    out_planes[2][3] = m[15] + m[13];
    /* Top: row3 - row1 */
    out_planes[3][0] = m[3]  - m[1];
    out_planes[3][1] = m[7]  - m[5];
    out_planes[3][2] = m[11] - m[9];
    out_planes[3][3] = m[15] - m[13];
    /* Near: row3 + row2 (OpenGL [-1,1] safe superset of Vulkan [0,1]) */
    out_planes[4][0] = m[3]  + m[2];
    out_planes[4][1] = m[7]  + m[6];
    out_planes[4][2] = m[11] + m[10];
    out_planes[4][3] = m[15] + m[14];
    /* Far: row3 - row2 */
    out_planes[5][0] = m[3]  - m[2];
    out_planes[5][1] = m[7]  - m[6];
    out_planes[5][2] = m[11] - m[10];
    out_planes[5][3] = m[15] - m[14];

    for (int i = 0; i < 6; i++) {
        normalize_plane(out_planes[i]);
    }
}

static bool aabb_in_frustum(const float planes[6][4], const float bmin[3], const float bmax[3])
{
    for (int i = 0; i < 6; i++) {
        const float *p = planes[i];
        float px = (p[0] >= 0.0f) ? bmax[0] : bmin[0];
        float py = (p[1] >= 0.0f) ? bmax[1] : bmin[1];
        float pz = (p[2] >= 0.0f) ? bmax[2] : bmin[2];
        if (p[0] * px + p[1] * py + p[2] * pz + p[3] < 0.0f) {
            return false;
        }
    }
    return true;
}

static bool aabb_occluded_hiz(const r_gpu_cull_uniform_t *u,
                              const float bmin[3], const float bmax[3],
                              const float *hiz_mip0)
{
    if (!hiz_mip0 || u->hiz_width == 0 || u->hiz_height == 0) {
        return false;
    }

    float min_x = 1.0f, min_y = 1.0f, max_x = -1.0f, max_y = -1.0f;
    float min_z = 1.0f;

    for (int c = 0; c < 8; c++) {
        float wx = (c & 1) ? bmax[0] : bmin[0];
        float wy = (c & 2) ? bmax[1] : bmin[1];
        float wz = (c & 4) ? bmax[2] : bmin[2];
        const float *m = u->view_proj;
        float cx = m[0] * wx + m[4] * wy + m[8]  * wz + m[12];
        float cy = m[1] * wx + m[5] * wy + m[9]  * wz + m[13];
        float cz = m[2] * wx + m[6] * wy + m[10] * wz + m[14];
        float cw = m[3] * wx + m[7] * wy + m[11] * wz + m[15];
        if (cw <= 1e-4f) {
            /* Corner intersects or sits behind camera near plane -> conservatively visible */
            return false;
        }
        float inv_w = 1.0f / cw;
        float nx = cx * inv_w;
        float ny = cy * inv_w;
        /* Map GL clip NDC Z [-1..1] to depth [0..1] to match GPU Hi-Z depth pyramid */
        float nz = fmaxf(0.0f, fminf(1.0f, cz * inv_w * 0.5f + 0.5f));
        if (nx < min_x) min_x = nx;
        if (nx > max_x) max_x = nx;
        if (ny < min_y) min_y = ny;
        if (ny > max_y) max_y = ny;
        if (nz < min_z) min_z = nz;
    }

    float u0 = fmaxf(0.0f, fminf(1.0f, min_x * 0.5f + 0.5f));
    float u1 = fmaxf(0.0f, fminf(1.0f, max_x * 0.5f + 0.5f));
    float v0 = fmaxf(0.0f, fminf(1.0f, min_y * 0.5f + 0.5f));
    float v1 = fmaxf(0.0f, fminf(1.0f, max_y * 0.5f + 0.5f));

    uint32_t x0 = (uint32_t)(u0 * (float)(u->hiz_width - 1u));
    uint32_t x1 = (uint32_t)(u1 * (float)(u->hiz_width - 1u));
    uint32_t y0 = (uint32_t)(v0 * (float)(u->hiz_height - 1u));
    uint32_t y1 = (uint32_t)(v1 * (float)(u->hiz_height - 1u));

    /* Conservative 4-corner max-depth test (for larger spans sample a 4x4 grid) */
    float max_hiz = 0.0f;
    uint32_t step_x = (x1 > x0) ? ((x1 - x0 + 3u) / 4u) : 1u;
    uint32_t step_y = (y1 > y0) ? ((y1 - y0 + 3u) / 4u) : 1u;
    if (step_x == 0) step_x = 1u;
    if (step_y == 0) step_y = 1u;

    for (uint32_t y = y0; y <= y1; y += step_y) {
        for (uint32_t x = x0; x <= x1; x += step_x) {
            float d = hiz_mip0[(size_t)y * u->hiz_width + x];
            if (d > max_hiz) max_hiz = d;
        }
        float d_edge = hiz_mip0[(size_t)y * u->hiz_width + x1];
        if (d_edge > max_hiz) max_hiz = d_edge;
    }
    for (uint32_t x = x0; x <= x1; x += step_x) {
        float d_edge = hiz_mip0[(size_t)y1 * u->hiz_width + x];
        if (d_edge > max_hiz) max_hiz = d_edge;
    }
    float d_corner = hiz_mip0[(size_t)y1 * u->hiz_width + x1];
    if (d_corner > max_hiz) max_hiz = d_corner;

    /* Standard depth [0..1]: occluded only if closest AABB corner is strictly farther
       than the farthest depth across its projected Hi-Z footprint (with bias). */
    return (max_hiz > 0.0f && max_hiz < 0.99999f) && (min_z > (max_hiz + 0.001f));
}

uint32_t R_GpuCull_EvaluateCpu(const r_gpu_cull_uniform_t *u,
                               const r_gpu_cull_surface_t *surfaces,
                               const float *hiz_mip0,
                               r_draw_indexed_indirect_cmd_t *out_cmds,
                               uint32_t max_cmds)
{
    if (!u || !surfaces || !out_cmds || max_cmds == 0) {
        return 0;
    }

    const int cull_mode = (int)(u->view_origin[3] + 0.5f);
    uint32_t out_count = 0;

    for (uint32_t i = 0; i < u->surface_count && out_count < max_cmds; i++) {
        const r_gpu_cull_surface_t *s = &surfaces[i];
        uint32_t first_index = 0;
        uint32_t index_count = 0;
        memcpy(&first_index, &s->bounds_min[3], sizeof(uint32_t));
        memcpy(&index_count, &s->bounds_max[3], sizeof(uint32_t));
        if (index_count == 0) {
            continue;
        }

        bool visible = true;
        if (cull_mode >= 1 && (s->draw_flags & R_GPU_CULL_FLAG_FORCE_VIS) == 0) {
            if (!aabb_in_frustum(u->frustum_planes, s->bounds_min, s->bounds_max)) {
                visible = false;
            }
            if (visible && (s->draw_flags & R_GPU_CULL_FLAG_BACKFACE)) {
                float d = s->plane[0] * u->view_origin[0] +
                          s->plane[1] * u->view_origin[1] +
                          s->plane[2] * u->view_origin[2] - s->plane[3];
                if (d < -0.01f) {
                    visible = false;
                }
            }
            if (visible && cull_mode >= 2 && hiz_mip0) {
                if (aabb_occluded_hiz(u, s->bounds_min, s->bounds_max, hiz_mip0)) {
                    visible = false;
                }
            }
        }

        if (visible) {
            out_cmds[out_count++] = (r_draw_indexed_indirect_cmd_t){
                .index_count = index_count,
                .instance_count = 1u,
                .first_index = first_index,
                .vertex_offset = s->vertex_offset,
                .first_instance = s->batch_id,
            };
        }
    }

    return out_count;
}

static int entity_sort_cmp(const void *a, const void *b)
{
    const r_entity_sort_entry_t *ea = (const r_entity_sort_entry_t *)a;
    const r_entity_sort_entry_t *eb = (const r_entity_sort_entry_t *)b;
    if (ea->sort_key < eb->sort_key) return -1;
    if (ea->sort_key > eb->sort_key) return 1;
    return (ea->original_index < eb->original_index) ? -1 :
           (ea->original_index > eb->original_index ? 1 : 0);
}

void R_SortEntityKeys(r_entity_sort_entry_t *entries, uint32_t count)
{
    if (!entries || count < 2u) {
        return;
    }
    qsort(entries, count, sizeof(*entries), entity_sort_cmp);
}
