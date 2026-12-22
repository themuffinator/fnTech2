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

#include "vk_rt_bvh.h"

#include <float.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#define VK_RT_BVH_BINS          12u
#define VK_RT_BVH_LEAF_TARGET   4u
#define VK_RT_BVH_LEAF_MAX      64u
#define VK_RT_BVH_SAH_MAX_DEPTH 24u
#define VK_RT_BVH_ABS_MAX_DEPTH 42u
#define VK_RT_BVH_EDGE_EPS      1e-6f

typedef struct {
    float    bmin[3];
    float    bmax[3];
    float    cent2[3]; /* 2 * centroid avoids multiplying by 0.5 per triangle */
    uint32_t src_index;
} vk_rt_bvh_prim_t;

typedef struct {
    uint32_t node_index;
    uint32_t start;
    uint32_t end;
    uint32_t depth;
} vk_rt_bvh_task_t;

typedef struct {
    float    bmin[3];
    float    bmax[3];
    uint32_t count;
} vk_rt_bvh_bin_t;

static inline float bvh_minf(float a, float b)
{
    return a < b ? a : b;
}

static inline float bvh_maxf(float a, float b)
{
    return a > b ? a : b;
}

static inline bool bvh_vec3_finite(const float v[3])
{
    return isfinite(v[0]) && isfinite(v[1]) && isfinite(v[2]);
}

static inline void bvh_bounds_empty(float bmin[3], float bmax[3])
{
    bmin[0] = bmin[1] = bmin[2] = FLT_MAX;
    bmax[0] = bmax[1] = bmax[2] = -FLT_MAX;
}

static inline void bvh_bounds_grow_point(float bmin[3], float bmax[3], const float p[3])
{
    for (int a = 0; a < 3; ++a) {
        if (p[a] < bmin[a]) bmin[a] = p[a];
        if (p[a] > bmax[a]) bmax[a] = p[a];
    }
}

static inline void bvh_bounds_grow_box(float bmin[3], float bmax[3],
                                       const float add_min[3], const float add_max[3])
{
    for (int a = 0; a < 3; ++a) {
        if (add_min[a] < bmin[a]) bmin[a] = add_min[a];
        if (add_max[a] > bmax[a]) bmax[a] = add_max[a];
    }
}

static inline float bvh_half_area(const float bmin[3], const float bmax[3])
{
    float dx = bmax[0] - bmin[0];
    float dy = bmax[1] - bmin[1];
    float dz = bmax[2] - bmin[2];
    if (dx <= 0.0f && dy <= 0.0f && dz <= 0.0f) {
        return 0.0f;
    }
    if (dx < 0.0f) dx = 0.0f;
    if (dy < 0.0f) dy = 0.0f;
    if (dz < 0.0f) dz = 0.0f;
    return dx * dy + dy * dz + dz * dx;
}

void VK_RT_BvhInit(vk_rt_bvh_t *bvh)
{
    if (!bvh) {
        return;
    }
    memset(bvh, 0, sizeof(*bvh));
}

void VK_RT_BvhFree(vk_rt_bvh_t *bvh)
{
    if (!bvh) {
        return;
    }
    free(bvh->nodes);
    free(bvh->tris);
    free(bvh->scratch_prims);
    memset(bvh, 0, sizeof(*bvh));
}

static bool bvh_ensure_capacity(vk_rt_bvh_t *bvh, uint32_t need_nodes, uint32_t need_tris)
{
    if (need_nodes > bvh->node_capacity) {
        uint32_t new_cap = bvh->node_capacity ? bvh->node_capacity : 1024u;
        while (new_cap < need_nodes) {
            if (new_cap > (UINT32_MAX / 2u)) {
                new_cap = need_nodes;
                break;
            }
            new_cap *= 2u;
        }
        vk_rt_bvh_node_t *grown = (vk_rt_bvh_node_t *)realloc(
            bvh->nodes, (size_t)new_cap * sizeof(vk_rt_bvh_node_t));
        if (!grown) {
            return false;
        }
        bvh->nodes = grown;
        bvh->node_capacity = new_cap;
    }

    if (need_tris > bvh->tri_capacity) {
        uint32_t new_cap = bvh->tri_capacity ? bvh->tri_capacity : 1024u;
        while (new_cap < need_tris) {
            if (new_cap > (UINT32_MAX / 2u)) {
                new_cap = need_tris;
                break;
            }
            new_cap *= 2u;
        }
        vk_rt_bvh_tri_t *grown = (vk_rt_bvh_tri_t *)realloc(
            bvh->tris, (size_t)new_cap * sizeof(vk_rt_bvh_tri_t));
        if (!grown) {
            return false;
        }
        bvh->tris = grown;
        bvh->tri_capacity = new_cap;
    }

    return true;
}

static void bvh_write_leaf(vk_rt_bvh_t *bvh,
                           uint32_t node_index,
                           const float bmin[3],
                           const float bmax[3],
                           const vk_rt_bvh_prim_t *prims,
                           const vk_rt_bvh_input_tri_t *input_tris,
                           uint32_t start,
                           uint32_t end)
{
    const uint32_t first_tri = bvh->num_tris;
    const uint32_t count = end - start;
    vk_rt_bvh_node_t *node = &bvh->nodes[node_index];
    memcpy(node->bmin, bmin, sizeof(node->bmin));
    memcpy(node->bmax, bmax, sizeof(node->bmax));
    node->first_child_or_tri = first_tri;
    node->tri_count = count;

    for (uint32_t i = start; i < end; ++i) {
        const vk_rt_bvh_input_tri_t *src = &input_tris[prims[i].src_index];
        vk_rt_bvh_tri_t *dst = &bvh->tris[bvh->num_tris++];
        dst->p0[0] = src->p0[0];
        dst->p0[1] = src->p0[1];
        dst->p0[2] = src->p0[2];
        dst->tri_index = src->tri_index;
        dst->e1[0] = src->p1[0] - src->p0[0];
        dst->e1[1] = src->p1[1] - src->p0[1];
        dst->e1[2] = src->p1[2] - src->p0[2];
        dst->flags = src->flags;
        dst->e2[0] = src->p2[0] - src->p0[0];
        dst->e2[1] = src->p2[1] - src->p0[1];
        dst->e2[2] = src->p2[2] - src->p0[2];
        dst->mat_id = src->mat_id;
    }
}

static bool vk_rt_bvh_build_ex(vk_rt_bvh_t *bvh,
                               const vk_rt_bvh_input_tri_t *input_tris,
                               uint32_t tri_count,
                               uint32_t sah_bins,
                               uint32_t leaf_target,
                               uint32_t sah_max_depth)
{
    if (sah_bins < 2u) sah_bins = 2u;
    if (sah_bins > VK_RT_BVH_BINS) sah_bins = VK_RT_BVH_BINS;
    if (leaf_target < 1u) leaf_target = 1u;
    if (!bvh) {
        return false;
    }
    bvh->num_nodes = 0;
    bvh->num_tris = 0;
    bvh->max_depth = 0;
    bvh->root_bmin[0] = bvh->root_bmin[1] = bvh->root_bmin[2] = 0.0f;
    bvh->root_bmax[0] = bvh->root_bmax[1] = bvh->root_bmax[2] = 0.0f;

    if (!input_tris || tri_count == 0) {
        return true;
    }
    if (tri_count > VK_RT_BVH_MAX_TRIS) {
        tri_count = VK_RT_BVH_MAX_TRIS;
    }

    if (tri_count > bvh->scratch_prim_cap) {
        uint32_t new_cap = bvh->scratch_prim_cap ? bvh->scratch_prim_cap : 1024u;
        while (new_cap < tri_count) {
            if (new_cap > (UINT32_MAX / 2u)) {
                new_cap = tri_count;
                break;
            }
            new_cap *= 2u;
        }
        void *grown = realloc(bvh->scratch_prims, (size_t)new_cap * sizeof(vk_rt_bvh_prim_t));
        if (!grown) {
            return false;
        }
        bvh->scratch_prims = grown;
        bvh->scratch_prim_cap = new_cap;
    }
    vk_rt_bvh_prim_t *prims = (vk_rt_bvh_prim_t *)bvh->scratch_prims;

    uint32_t valid_count = 0;
    for (uint32_t i = 0; i < tri_count; ++i) {
        const vk_rt_bvh_input_tri_t *t = &input_tris[i];
        if (!bvh_vec3_finite(t->p0) || !bvh_vec3_finite(t->p1) || !bvh_vec3_finite(t->p2)) {
            continue;
        }
        float e1[3] = { t->p1[0] - t->p0[0], t->p1[1] - t->p0[1], t->p1[2] - t->p0[2] };
        float e2[3] = { t->p2[0] - t->p0[0], t->p2[1] - t->p0[1], t->p2[2] - t->p0[2] };
        float cx = e1[1] * e2[2] - e1[2] * e2[1];
        float cy = e1[2] * e2[0] - e1[0] * e2[2];
        float cz = e1[0] * e2[1] - e1[1] * e2[0];
        if ((cx * cx + cy * cy + cz * cz) <= 1e-14f) {
            continue;
        }

        vk_rt_bvh_prim_t *p = &prims[valid_count++];
        for (int a = 0; a < 3; ++a) {
            float lo = bvh_minf(t->p0[a], bvh_minf(t->p1[a], t->p2[a]));
            float hi = bvh_maxf(t->p0[a], bvh_maxf(t->p1[a], t->p2[a]));
            p->bmin[a] = lo;
            p->bmax[a] = hi;
            p->cent2[a] = lo + hi;
        }
        p->src_index = i;
    }

    if (valid_count == 0) {
        return true;
    }

    const uint32_t max_nodes = valid_count * 2u + 1u;
    if (!bvh_ensure_capacity(bvh, max_nodes, valid_count)) {
        return false;
    }

    vk_rt_bvh_task_t stack[128];
    uint32_t sp = 0;

    bvh->num_nodes = 1u;
    stack[sp++] = (vk_rt_bvh_task_t){
        .node_index = 0u,
        .start = 0u,
        .end = valid_count,
        .depth = 0u,
    };

    while (sp > 0u) {
        const vk_rt_bvh_task_t task = stack[--sp];
        const uint32_t count = task.end - task.start;
        if (task.depth > bvh->max_depth) {
            bvh->max_depth = task.depth;
        }

        float bmin[3], bmax[3], cmin[3], cmax[3];
        bvh_bounds_empty(bmin, bmax);
        bvh_bounds_empty(cmin, cmax);
        for (uint32_t i = task.start; i < task.end; ++i) {
            bvh_bounds_grow_box(bmin, bmax, prims[i].bmin, prims[i].bmax);
            bvh_bounds_grow_point(cmin, cmax, prims[i].cent2);
        }
        if (task.node_index == 0u) {
            memcpy(bvh->root_bmin, bmin, sizeof(bvh->root_bmin));
            memcpy(bvh->root_bmax, bmax, sizeof(bvh->root_bmax));
        }

        if (count <= leaf_target || task.depth >= VK_RT_BVH_ABS_MAX_DEPTH || sp + 2u >= 128u) {
            bvh_write_leaf(bvh, task.node_index, bmin, bmax, prims, input_tris, task.start, task.end);
            continue;
        }

        uint32_t mid = task.start + (count >> 1);
        bool do_split = false;

        if (task.depth < sah_max_depth) {
            const float parent_area = bvh_half_area(bmin, bmax);
            float best_cost = FLT_MAX;
            int best_axis = -1;
            uint32_t best_bin = 0;
            float best_cmin = 0.0f;
            float best_scale = 0.0f;

            if (parent_area > 1e-12f) {
                for (int axis = 0; axis < 3; ++axis) {
                    const float extent = cmax[axis] - cmin[axis];
                    if (extent <= 1e-6f) {
                        continue;
                    }
                    vk_rt_bvh_bin_t bins[VK_RT_BVH_BINS];
                    for (uint32_t b = 0; b < sah_bins; ++b) {
                        bvh_bounds_empty(bins[b].bmin, bins[b].bmax);
                        bins[b].count = 0u;
                    }
                    const float scale = (float)sah_bins / extent;
                    for (uint32_t i = task.start; i < task.end; ++i) {
                        int bi = (int)((prims[i].cent2[axis] - cmin[axis]) * scale);
                        if (bi < 0) bi = 0;
                        if (bi >= (int)sah_bins) bi = (int)sah_bins - 1;
                        bvh_bounds_grow_box(bins[bi].bmin, bins[bi].bmax, prims[i].bmin, prims[i].bmax);
                        bins[bi].count++;
                    }

                    float left_area[VK_RT_BVH_BINS - 1];
                    uint32_t left_count[VK_RT_BVH_BINS - 1];
                    float cur_min[3], cur_max[3];
                    bvh_bounds_empty(cur_min, cur_max);
                    uint32_t running = 0u;
                    for (uint32_t b = 0; b < sah_bins - 1u; ++b) {
                        if (bins[b].count > 0u) {
                            bvh_bounds_grow_box(cur_min, cur_max, bins[b].bmin, bins[b].bmax);
                            running += bins[b].count;
                        }
                        left_count[b] = running;
                        left_area[b] = running ? bvh_half_area(cur_min, cur_max) : 0.0f;
                    }

                    bvh_bounds_empty(cur_min, cur_max);
                    running = 0u;
                    for (int b = (int)sah_bins - 1; b >= 1; --b) {
                        if (bins[b].count > 0u) {
                            bvh_bounds_grow_box(cur_min, cur_max, bins[b].bmin, bins[b].bmax);
                            running += bins[b].count;
                        }
                        const uint32_t lc = left_count[b - 1];
                        if (lc == 0u || running == 0u) {
                            continue;
                        }
                        const float ra = bvh_half_area(cur_min, cur_max);
                        const float cost = 0.25f + (left_area[b - 1] * (float)lc + ra * (float)running) / parent_area;
                        if (cost < best_cost) {
                            best_cost = cost;
                            best_axis = axis;
                            best_bin = (uint32_t)b;
                            best_cmin = cmin[axis];
                            best_scale = scale;
                        }
                    }
                }
            }

            if (best_axis >= 0 && (best_cost < (float)count || count > VK_RT_BVH_LEAF_MAX)) {
                uint32_t i = task.start;
                uint32_t j = task.end;
                while (i < j) {
                    int bi = (int)((prims[i].cent2[best_axis] - best_cmin) * best_scale);
                    if (bi < 0) bi = 0;
                    if (bi >= (int)sah_bins) bi = (int)sah_bins - 1;
                    if ((uint32_t)bi < best_bin) {
                        ++i;
                    } else {
                        --j;
                        vk_rt_bvh_prim_t tmp = prims[i];
                        prims[i] = prims[j];
                        prims[j] = tmp;
                    }
                }
                if (i > task.start && i < task.end) {
                    mid = i;
                    do_split = true;
                }
            }
        }

        if (!do_split) {
            if (count <= VK_RT_BVH_LEAF_MAX && task.depth < sah_max_depth) {
                bvh_write_leaf(bvh, task.node_index, bmin, bmax, prims, input_tris, task.start, task.end);
                continue;
            }
            /* Spatial midpoint split along longest centroid axis, else even index split */
            int axis = 0;
            float best_ext = cmax[0] - cmin[0];
            if ((cmax[1] - cmin[1]) > best_ext) { axis = 1; best_ext = cmax[1] - cmin[1]; }
            if ((cmax[2] - cmin[2]) > best_ext) { axis = 2; best_ext = cmax[2] - cmin[2]; }
            if (best_ext > 1e-6f) {
                const float split_val = 0.5f * (cmin[axis] + cmax[axis]);
                uint32_t i = task.start;
                uint32_t j = task.end;
                while (i < j) {
                    if (prims[i].cent2[axis] < split_val) {
                        ++i;
                    } else {
                        --j;
                        vk_rt_bvh_prim_t tmp = prims[i];
                        prims[i] = prims[j];
                        prims[j] = tmp;
                    }
                }
                mid = (i > task.start && i < task.end) ? i : (task.start + (count >> 1));
            } else {
                mid = task.start + (count >> 1);
            }
        }

        const uint32_t left_node = bvh->num_nodes;
        bvh->num_nodes += 2u;
        if (bvh->num_nodes > bvh->node_capacity) {
            /* Safe defensive fallback if capacity ever tightened */
            bvh->num_nodes -= 2u;
            bvh_write_leaf(bvh, task.node_index, bmin, bmax, prims, input_tris, task.start, task.end);
            continue;
        }

        vk_rt_bvh_node_t *node = &bvh->nodes[task.node_index];
        memcpy(node->bmin, bmin, sizeof(node->bmin));
        memcpy(node->bmax, bmax, sizeof(node->bmax));
        node->first_child_or_tri = left_node;
        node->tri_count = 0u;

        /* Push larger child first so smaller child is processed sooner (keeps stack shallow). */
        const uint32_t left_cnt = mid - task.start;
        const uint32_t right_cnt = task.end - mid;
        if (left_cnt >= right_cnt) {
            stack[sp++] = (vk_rt_bvh_task_t){ left_node, task.start, mid, task.depth + 1u };
            stack[sp++] = (vk_rt_bvh_task_t){ left_node + 1u, mid, task.end, task.depth + 1u };
        } else {
            stack[sp++] = (vk_rt_bvh_task_t){ left_node + 1u, mid, task.end, task.depth + 1u };
            stack[sp++] = (vk_rt_bvh_task_t){ left_node, task.start, mid, task.depth + 1u };
        }
    }

    return true;
}

bool VK_RT_BvhBuild(vk_rt_bvh_t *bvh, const vk_rt_bvh_input_tri_t *input_tris, uint32_t tri_count)
{
    return vk_rt_bvh_build_ex(bvh, input_tris, tri_count,
                              VK_RT_BVH_BINS, VK_RT_BVH_LEAF_TARGET, VK_RT_BVH_SAH_MAX_DEPTH);
}

bool VK_RT_BvhBuildFast(vk_rt_bvh_t *bvh, const vk_rt_bvh_input_tri_t *input_tris, uint32_t tri_count)
{
    return vk_rt_bvh_build_ex(bvh, input_tris, tri_count, 6u, 6u, 18u);
}

static inline float bvh_ray_box(const float orig[3],
                                const float inv_dir[3],
                                const vk_rt_bvh_node_t *node,
                                float t_min,
                                float t_max)
{
    float t0x = (node->bmin[0] - orig[0]) * inv_dir[0];
    float t1x = (node->bmax[0] - orig[0]) * inv_dir[0];
    float lox = bvh_minf(t0x, t1x);
    float hix = bvh_maxf(t0x, t1x);

    float t0y = (node->bmin[1] - orig[1]) * inv_dir[1];
    float t1y = (node->bmax[1] - orig[1]) * inv_dir[1];
    float loy = bvh_minf(t0y, t1y);
    float hiy = bvh_maxf(t0y, t1y);

    float t0z = (node->bmin[2] - orig[2]) * inv_dir[2];
    float t1z = (node->bmax[2] - orig[2]) * inv_dir[2];
    float loz = bvh_minf(t0z, t1z);
    float hiz = bvh_maxf(t0z, t1z);

    float enter = bvh_maxf(bvh_maxf(lox, loy), bvh_maxf(loz, t_min));
    float leave = bvh_minf(bvh_minf(hix, hiy), bvh_minf(hiz, t_max));
    return (enter <= leave) ? enter : -1.0f;
}

static inline bool bvh_ray_tri(const float orig[3],
                               const float dir[3],
                               const vk_rt_bvh_tri_t *tri,
                               float t_min,
                               float t_max,
                               float *out_t,
                               float *out_u,
                               float *out_v,
                               bool *out_front)
{
    float p[3] = {
        dir[1] * tri->e2[2] - dir[2] * tri->e2[1],
        dir[2] * tri->e2[0] - dir[0] * tri->e2[2],
        dir[0] * tri->e2[1] - dir[1] * tri->e2[0],
    };
    float det = tri->e1[0] * p[0] + tri->e1[1] * p[1] + tri->e1[2] * p[2];
    if (fabsf(det) < 1e-12f) {
        return false;
    }
    float inv_det = 1.0f / det;
    float s[3] = { orig[0] - tri->p0[0], orig[1] - tri->p0[1], orig[2] - tri->p0[2] };
    float u = (s[0] * p[0] + s[1] * p[1] + s[2] * p[2]) * inv_det;
    if (u < -VK_RT_BVH_EDGE_EPS || u > 1.0f + VK_RT_BVH_EDGE_EPS) {
        return false;
    }
    float q[3] = {
        s[1] * tri->e1[2] - s[2] * tri->e1[1],
        s[2] * tri->e1[0] - s[0] * tri->e1[2],
        s[0] * tri->e1[1] - s[1] * tri->e1[0],
    };
    float v = (dir[0] * q[0] + dir[1] * q[1] + dir[2] * q[2]) * inv_det;
    if (v < -VK_RT_BVH_EDGE_EPS || u + v > 1.0f + VK_RT_BVH_EDGE_EPS) {
        return false;
    }
    float t = (tri->e2[0] * q[0] + tri->e2[1] * q[1] + tri->e2[2] * q[2]) * inv_det;
    if (!(t > t_min && t < t_max)) {
        return false;
    }
    *out_t = t;
    *out_u = bvh_minf(bvh_maxf(u, 0.0f), 1.0f);
    *out_v = bvh_minf(bvh_maxf(v, 0.0f), 1.0f);
    *out_front = det < 0.0f;
    return true;
}

bool VK_RT_BvhTraceRay(const vk_rt_bvh_t *bvh,
                       const float origin[3],
                       const float dir[3],
                       float t_min,
                       float t_max,
                       bool any_hit,
                       vk_rt_bvh_hit_t *out_hit)
{
    if (out_hit) {
        memset(out_hit, 0, sizeof(*out_hit));
        out_hit->t = t_max;
    }
    if (!bvh || bvh->num_nodes == 0u || !bvh->nodes || !bvh->tris || !origin || !dir) {
        return false;
    }
    if (!bvh_vec3_finite(origin) || !bvh_vec3_finite(dir) || !(t_max > t_min)) {
        return false;
    }

    float inv_dir[3];
    for (int a = 0; a < 3; ++a) {
        float d = fabsf(dir[a]) > 1e-12f ? dir[a] : (dir[a] < 0.0f ? -1e-12f : 1e-12f);
        inv_dir[a] = 1.0f / d;
    }

    if (bvh_ray_box(origin, inv_dir, &bvh->nodes[0], t_min, t_max) < 0.0f) {
        return false;
    }

    uint32_t stack_node[VK_RT_BVH_STACK_MAX];
    float stack_dist[VK_RT_BVH_STACK_MAX];
    uint32_t sp = 0u;
    uint32_t cur = 0u;
    float best_t = t_max;
    bool found = false;

    for (;;) {
        const vk_rt_bvh_node_t *node = &bvh->nodes[cur];
        if (node->tri_count == 0u) {
            const uint32_t left = node->first_child_or_tri;
            const uint32_t right = left + 1u;
            const float tl = bvh_ray_box(origin, inv_dir, &bvh->nodes[left], t_min, best_t);
            const float tr = bvh_ray_box(origin, inv_dir, &bvh->nodes[right], t_min, best_t);
            if (tl >= 0.0f && tr >= 0.0f) {
                const bool left_first = tl <= tr;
                if (sp < VK_RT_BVH_STACK_MAX) {
                    stack_node[sp] = left_first ? right : left;
                    stack_dist[sp] = left_first ? tr : tl;
                    sp++;
                }
                cur = left_first ? left : right;
                continue;
            }
            if (tl >= 0.0f) {
                cur = left;
                continue;
            }
            if (tr >= 0.0f) {
                cur = right;
                continue;
            }
        } else {
            const uint32_t end = node->first_child_or_tri + node->tri_count;
            for (uint32_t ti = node->first_child_or_tri; ti < end; ++ti) {
                float ht = 0.0f, hu = 0.0f, hv = 0.0f;
                bool hfront = false;
                if (bvh_ray_tri(origin, dir, &bvh->tris[ti], t_min, best_t,
                                &ht, &hu, &hv, &hfront)) {
                    best_t = ht;
                    found = true;
                    if (out_hit) {
                        out_hit->hit = true;
                        out_hit->t = ht;
                        out_hit->u = hu;
                        out_hit->v = hv;
                        out_hit->front_face = hfront;
                        out_hit->tri_index = bvh->tris[ti].tri_index;
                        out_hit->mat_id = bvh->tris[ti].mat_id;
                        out_hit->flags = bvh->tris[ti].flags;
                    }
                    if (any_hit) {
                        return true;
                    }
                }
            }
        }

        bool popped = false;
        while (sp > 0u) {
            --sp;
            if (stack_dist[sp] <= best_t) {
                cur = stack_node[sp];
                popped = true;
                break;
            }
        }
        if (!popped) {
            break;
        }
    }

    return found;
}
