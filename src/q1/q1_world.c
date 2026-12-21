/*
===========================================================================
Copyright (C) 1996-1997 Id Software, Inc.
Copyright (C) 2026 fnTech2 contributors

This file is part of fnTech2.

fnTech2 is free software; you can redistribute it and/or modify it under the
terms of the GNU General Public License as published by the Free Software
Foundation; either version 2 of the License, or (at your option) any later
version.
===========================================================================
*/

#include "q1/q1_world.h"
#include "q1/h2_defs.h"
#include "q1/q1_server.h"
#include "common/common.h"
#include "common/math.h"
#include "common/zone.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#define Q1_AREA_DEPTH       4
#define Q1_AREA_NODES       32
#define Q1_DIST_EPSILON     0.03125f

typedef struct q1_areanode_s {
    int                     axis;       // -1 = leaf node
    float                   dist;
    struct q1_areanode_s    *children[2];
    q1_link_t               trigger_edicts;
    q1_link_t               solid_edicts;
} q1_areanode_t;

static q1_areanode_t    q1_areanodes[Q1_AREA_NODES];
static int              q1_numareanodes;

/* Dynamic 6-plane box hull for bounding-box entities */
static q1_hull_t        q1_box_hull;
static q1_clipnode_t    q1_box_clipnodes[6];
static cplane_t         q1_box_planes[6];

static void Q1_ClearLink(q1_link_t *l)
{
    l->prev = l->next = l;
}

static void Q1_RemoveLink(q1_link_t *l)
{
    if (!l->next || !l->prev) return;
    l->next->prev = l->prev;
    l->prev->next = l->next;
    l->next = l->prev = NULL;
}

static void Q1_InsertLinkBefore(q1_link_t *l, q1_link_t *before)
{
    l->next = before;
    l->prev = before->prev;
    l->prev->next = l;
    l->next->prev = l;
}

#define Q1_EDICT_FROM_AREA(l) ((q1_edict_t *)((byte *)(l) - offsetof(q1_edict_t, area)))

static void Q1_SV_InitBoxHull(void)
{
    q1_box_hull.clipnodes = q1_box_clipnodes;
    q1_box_hull.planes = q1_box_planes;
    q1_box_hull.firstclipnode = 0;
    q1_box_hull.lastclipnode = 5;

    for (int i = 0; i < 6; i++) {
        q1_box_clipnodes[i].planenum = i;
        int side = i & 1;
        q1_box_clipnodes[i].children[side] = Q1_CONTENTS_EMPTY;
        q1_box_clipnodes[i].children[side ^ 1] = (i != 5) ? (i + 1) : Q1_CONTENTS_SOLID;

        q1_box_planes[i].type = (byte)(i >> 1);
        VectorClear(q1_box_planes[i].normal);
        q1_box_planes[i].normal[i >> 1] = 1.0f;
        q1_box_planes[i].signbits = 0;
    }
}

static const q1_hull_t *Q1_SV_HullForBox(const vec3_t mins, const vec3_t maxs)
{
    q1_box_planes[0].dist = maxs[0];
    q1_box_planes[1].dist = mins[0];
    q1_box_planes[2].dist = maxs[1];
    q1_box_planes[3].dist = mins[1];
    q1_box_planes[4].dist = maxs[2];
    q1_box_planes[5].dist = mins[2];
    return &q1_box_hull;
}

static const q1_submodel_t *q1_submodel_cache[Q1_MAX_MODELS];
static bool                 q1_submodel_is_h2[Q1_MAX_MODELS];
static const bsp_t         *q1_submodel_cache_world;

static void Q1_SV_ResetSubmodelCache(void)
{
    memset((void *)q1_submodel_cache, 0, sizeof(q1_submodel_cache));
    memset(q1_submodel_is_h2, 0, sizeof(q1_submodel_is_h2));
    q1_submodel_cache_world = q1_sv.worldmodel;
}

static const q1_hull_t *Q1_SV_HullForEntity(const q1_edict_t *ent,
                                            const vec3_t mins, const vec3_t maxs,
                                            vec3_t offset, int force_hull)
{
    if (ent->v.solid == Q1_SOLID_BSP) {
        int m_idx = (int)ent->v.modelindex;
        const q1_submodel_t *sm = NULL;
        bool is_h2 = false;

        if (m_idx >= 1 && m_idx < Q1_MAX_MODELS) {
            if (q1_submodel_cache_world != q1_sv.worldmodel) {
                Q1_SV_ResetSubmodelCache();
            }
            sm = q1_submodel_cache[m_idx];
            if (sm) {
                is_h2 = q1_submodel_is_h2[m_idx];
            } else {
                const char *mname = q1_sv.model_precache[m_idx];
                if (mname[0] == '*' && q1_sv.worldmodel && q1_sv.worldmodel->q1_data) {
                    int sub = atoi(mname + 1);
                    if (sub >= 0 && sub < q1_sv.worldmodel->q1_data->num_submodels) {
                        sm = &q1_sv.worldmodel->q1_data->submodels[sub];
                        is_h2 = q1_sv.worldmodel->q1_data->is_hexen2;
                    }
                } else if (m_idx == 1 && q1_sv.worldmodel && q1_sv.worldmodel->q1_data) {
                    sm = &q1_sv.worldmodel->q1_data->submodels[0];
                    is_h2 = q1_sv.worldmodel->q1_data->is_hexen2;
                } else if (q1_sv.models[m_idx] && q1_sv.models[m_idx]->q1_data &&
                           q1_sv.models[m_idx]->q1_data->num_submodels > 0) {
                    sm = &q1_sv.models[m_idx]->q1_data->submodels[0];
                    is_h2 = q1_sv.models[m_idx]->q1_data->is_hexen2;
                }
                if (sm) {
                    q1_submodel_cache[m_idx] = sm;
                    q1_submodel_is_h2[m_idx] = is_h2;
                }
            }
        }

        if (sm) {
            vec3_t size;
            VectorSubtract(maxs, mins, size);
            const q1_hull_t *hull = NULL;
            if (is_h2 && force_hull >= H2_HULL_POINT && force_hull <= H2_HULL_GOLEM) {
                hull = &sm->hulls[force_hull - 1];
            } else if (is_h2) {
                if (size[0] < 3.0f) {
                    hull = &sm->hulls[0];
                } else if (size[0] <= 16.1f && sm->hulls[4].clip_maxs[0] <= 8.1f && sm->hulls[4].clip_maxs[0] > 0.0f) {
                    hull = &sm->hulls[4];
                } else if (size[0] <= 32.1f && size[2] <= 28.1f) {
                    hull = &sm->hulls[3];
                } else if (size[0] <= 32.1f) {
                    hull = &sm->hulls[1];
                } else if (size[0] <= 48.1f) {
                    hull = &sm->hulls[2];
                } else {
                    hull = &sm->hulls[5];
                }
            } else {
                if (size[0] < 3.0f) {
                    hull = &sm->hulls[0];
                } else if (size[0] <= 32.0f) {
                    hull = &sm->hulls[1];
                } else {
                    hull = &sm->hulls[2];
                }
            }
            VectorSubtract(hull->clip_mins, mins, offset);
            VectorAdd(offset, ent->v.origin, offset);
            return hull;
        }
    }

    vec3_t hullmins, hullmaxs;
    VectorSubtract(ent->v.mins, maxs, hullmins);
    VectorSubtract(ent->v.maxs, mins, hullmaxs);
    VectorCopy(ent->v.origin, offset);
    return Q1_SV_HullForBox(hullmins, hullmaxs);
}

static q1_areanode_t *Q1_SV_CreateAreaNode(int depth, const vec3_t mins, const vec3_t maxs)
{
    q1_areanode_t *anode = &q1_areanodes[q1_numareanodes++];
    Q1_ClearLink(&anode->trigger_edicts);
    Q1_ClearLink(&anode->solid_edicts);

    if (depth == Q1_AREA_DEPTH) {
        anode->axis = -1;
        anode->children[0] = anode->children[1] = NULL;
        return anode;
    }

    vec3_t size;
    VectorSubtract(maxs, mins, size);
    anode->axis = (size[0] > size[1]) ? 0 : 1;
    anode->dist = 0.5f * (maxs[anode->axis] + mins[anode->axis]);

    vec3_t mins1, mins2, maxs1, maxs2;
    VectorCopy(mins, mins1);
    VectorCopy(mins, mins2);
    VectorCopy(maxs, maxs1);
    VectorCopy(maxs, maxs2);
    maxs1[anode->axis] = mins2[anode->axis] = anode->dist;

    anode->children[0] = Q1_SV_CreateAreaNode(depth + 1, mins2, maxs2);
    anode->children[1] = Q1_SV_CreateAreaNode(depth + 1, mins1, maxs1);
    return anode;
}

void Q1_SV_ClearWorld(void)
{
    Q1_SV_ResetPhysicsState();
    Q1_SV_InitBoxHull();
    Q1_SV_ResetSubmodelCache();
    memset(q1_areanodes, 0, sizeof(q1_areanodes));
    q1_numareanodes = 0;

    vec3_t mins = { -4096, -4096, -4096 };
    vec3_t maxs = {  4096,  4096,  4096 };
    if (q1_sv.worldmodel && q1_sv.worldmodel->q1_data && q1_sv.worldmodel->q1_data->num_submodels > 0) {
        VectorCopy(q1_sv.worldmodel->q1_data->submodels[0].mins, mins);
        VectorCopy(q1_sv.worldmodel->q1_data->submodels[0].maxs, maxs);
    }
    Q1_SV_CreateAreaNode(0, mins, maxs);
}

void Q1_SV_UnlinkEdict(q1_edict_t *ent)
{
    if (!ent || !ent->area.prev) {
        return;
    }
    Q1_RemoveLink(&ent->area);
}

static void Q1_SV_TouchLinks(q1_edict_t *ent, q1_areanode_t *node)
{
    /* Snapshot candidate triggers in this areanode before invoking QuakeC touch
     * callbacks so removing or relinking another trigger inside touch() (e.g.
     * end.bsp teleport/hurt_touch chains) cannot corrupt iteration or spin (#110). */
    q1_edict_t *stack_buf[64];
    q1_edict_t **touches = stack_buf;
    int cap = (int)q_countof(stack_buf);
    int count = 0;

    for (q1_link_t *l = node->trigger_edicts.next; l && l != &node->trigger_edicts; l = l->next) {
        q1_edict_t *touch = Q1_EDICT_FROM_AREA(l);
        if (touch == ent || touch->free) continue;
        if (!touch->v.touch || touch->v.solid != Q1_SOLID_TRIGGER) continue;
        if (ent->v.absmin[0] > touch->v.absmax[0] ||
            ent->v.absmin[1] > touch->v.absmax[1] ||
            ent->v.absmin[2] > touch->v.absmax[2] ||
            ent->v.absmax[0] < touch->v.absmin[0] ||
            ent->v.absmax[1] < touch->v.absmin[1] ||
            ent->v.absmax[2] < touch->v.absmin[2]) {
            continue;
        }
        if (count >= cap) {
            int new_cap = cap * 2;
            q1_edict_t **grown = (touches == stack_buf)
                                     ? Z_Malloc((size_t)new_cap * sizeof(*grown))
                                     : Z_Realloc(touches, (size_t)new_cap * sizeof(*grown));
            if (!grown) break;
            if (touches == stack_buf) {
                memcpy(grown, stack_buf, (size_t)count * sizeof(*grown));
            }
            touches = grown;
            cap = new_cap;
        }
        touches[count++] = touch;
    }

    for (int i = 0; i < count; i++) {
        if (ent->free) break;
        q1_edict_t *touch = touches[i];
        if (touch->free || !touch->v.touch || touch->v.solid != Q1_SOLID_TRIGGER) continue;
        if (ent->v.absmin[0] > touch->v.absmax[0] ||
            ent->v.absmin[1] > touch->v.absmax[1] ||
            ent->v.absmin[2] > touch->v.absmax[2] ||
            ent->v.absmax[0] < touch->v.absmin[0] ||
            ent->v.absmax[1] < touch->v.absmin[1] ||
            ent->v.absmax[2] < touch->v.absmin[2]) {
            continue;
        }

        int32_t old_self = q1_pr.global_struct->self;
        int32_t old_other = q1_pr.global_struct->other;

        q1_pr.global_struct->self = Q1_EDICT_TO_PROG(touch);
        q1_pr.global_struct->other = Q1_EDICT_TO_PROG(ent);
        q1_pr.global_struct->time = (float)q1_sv.time;
        Q1_PR_ExecuteProgram(touch->v.touch);

        q1_pr.global_struct->self = old_self;
        q1_pr.global_struct->other = old_other;
    }

    if (touches != stack_buf) {
        Z_Free(touches);
    }

    if (ent->free || node->axis == -1) return;
    if (ent->v.absmax[node->axis] > node->dist) {
        Q1_SV_TouchLinks(ent, node->children[0]);
    }
    if (!ent->free && ent->v.absmin[node->axis] < node->dist) {
        Q1_SV_TouchLinks(ent, node->children[1]);
    }
}

static void Q1_SV_FindTouchedLeafs(q1_edict_t *ent, const mnode_t *node)
{
    if (!node || ent->num_leafs >= Q1_MAX_ENT_LEAFS) return;
    if (!node->plane) {
        const mleaf_t *leaf = (const mleaf_t *)node;
        if (leaf->cluster < 0) return;
        ent->leafnums[ent->num_leafs++] = leaf->cluster;
        return;
    }

    int sides = BoxOnPlaneSideFast(ent->v.absmin, ent->v.absmax, node->plane);
    if (sides & 1) Q1_SV_FindTouchedLeafs(ent, node->children[0]);
    if ((sides & 2) && ent->num_leafs < Q1_MAX_ENT_LEAFS) {
        Q1_SV_FindTouchedLeafs(ent, node->children[1]);
    }
}

void Q1_SV_LinkEdict(q1_edict_t *ent, bool touch_triggers)
{
    if (!ent) return;
    if (ent->area.prev) {
        Q1_SV_UnlinkEdict(ent);
    }
    if (ent == Q1_EDICT_NUM(0) || ent->free) {
        return;
    }

    if (ent->v.solid == Q1_SOLID_BSP &&
        (ent->v.angles[0] != 0.0f || ent->v.angles[1] != 0.0f || ent->v.angles[2] != 0.0f)) {
        /* DP_SV_ROTATINGBMODEL: expand world AABB to bounding sphere around rotated brush */
        float maxdist = 0.0f;
        for (int i = 0; i < 3; i++) {
            float a = fabsf(ent->v.mins[i]);
            float b = fabsf(ent->v.maxs[i]);
            float m = (a > b) ? a : b;
            maxdist += m * m;
        }
        float radius = sqrtf(maxdist) + 1.0f;
        for (int i = 0; i < 3; i++) {
            ent->v.absmin[i] = ent->v.origin[i] - radius;
            ent->v.absmax[i] = ent->v.origin[i] + radius;
        }
    } else {
        VectorAdd(ent->v.origin, ent->v.mins, ent->v.absmin);
        VectorAdd(ent->v.origin, ent->v.maxs, ent->v.absmax);

        // Retail Q1 expands item bboxes by 15 units on X/Y to make pickups forgiving
        if ((int)ent->v.flags & Q1_FL_ITEM) {
            ent->v.absmin[0] -= 15.0f;
            ent->v.absmin[1] -= 15.0f;
            ent->v.absmax[0] += 15.0f;
            ent->v.absmax[1] += 15.0f;
        } else {
            ent->v.absmin[0] -= 1.0f;
            ent->v.absmin[1] -= 1.0f;
            ent->v.absmin[2] -= 1.0f;
            ent->v.absmax[0] += 1.0f;
            ent->v.absmax[1] += 1.0f;
            ent->v.absmax[2] += 1.0f;
        }
    }

    ent->num_leafs = 0;
    if (ent->v.modelindex && q1_sv.worldmodel && q1_sv.worldmodel->nodes) {
        Q1_SV_FindTouchedLeafs(ent, q1_sv.worldmodel->nodes);
    }

    if (ent->v.solid == Q1_SOLID_NOT) {
        return;
    }

    q1_areanode_t *node = q1_areanodes;
    while (node->axis != -1) {
        if (ent->v.absmin[node->axis] > node->dist) {
            node = node->children[0];
        } else if (ent->v.absmax[node->axis] < node->dist) {
            node = node->children[1];
        } else {
            break;
        }
    }

    if (ent->v.solid == Q1_SOLID_TRIGGER) {
        Q1_InsertLinkBefore(&ent->area, &node->trigger_edicts);
    } else {
        Q1_InsertLinkBefore(&ent->area, &node->solid_edicts);
    }

    if (touch_triggers) {
        Q1_SV_TouchLinks(ent, q1_areanodes);
    }
}

static void Q1_SV_AreaSolidEdicts_r(const q1_areanode_t *node,
                                    const vec3_t mins, const vec3_t maxs,
                                    q1_edict_t **list, int *count, int maxcount)
{
    if (!node || *count >= maxcount) {
        return;
    }

    for (q1_link_t *l = node->solid_edicts.next; l && l != &node->solid_edicts; l = l->next) {
        q1_edict_t *check = Q1_EDICT_FROM_AREA(l);
        if (check->free) {
            continue;
        }
        if (check->v.absmin[0] > maxs[0] || check->v.absmax[0] < mins[0] ||
            check->v.absmin[1] > maxs[1] || check->v.absmax[1] < mins[1] ||
            check->v.absmin[2] > maxs[2] || check->v.absmax[2] < mins[2]) {
            continue;
        }
        list[(*count)++] = check;
        if (*count >= maxcount) {
            return;
        }
    }

    if (node->axis == -1) {
        return;
    }
    if (maxs[node->axis] > node->dist) {
        Q1_SV_AreaSolidEdicts_r(node->children[0], mins, maxs, list, count, maxcount);
    }
    if (mins[node->axis] < node->dist && *count < maxcount) {
        Q1_SV_AreaSolidEdicts_r(node->children[1], mins, maxs, list, count, maxcount);
    }
}

int Q1_SV_AreaSolidEdicts(const vec3_t mins, const vec3_t maxs,
                          q1_edict_t **list, int maxcount)
{
    if (!mins || !maxs || !list || maxcount <= 0 || q1_numareanodes <= 0) {
        return 0;
    }
    int count = 0;
    Q1_SV_AreaSolidEdicts_r(&q1_areanodes[0], mins, maxs, list, &count, maxcount);
    return count;
}

int Q1_SV_HullPointContents(const q1_hull_t *hull, int num, const vec3_t p)
{
    if (!hull || !hull->clipnodes || !hull->planes) {
        return Q1_CONTENTS_EMPTY;
    }
    while (num >= 0) {
        if (num < hull->firstclipnode || num > hull->lastclipnode) {
            return Q1_CONTENTS_EMPTY;
        }
        const q1_clipnode_t *node = &hull->clipnodes[num];
        const cplane_t *plane = &hull->planes[node->planenum];
        float d = (plane->type < 3) ? (p[plane->type] - plane->dist)
                                    : (DotProduct(plane->normal, p) - plane->dist);
        num = (d < 0.0f) ? node->children[1] : node->children[0];
    }
    return num;
}

int Q1_SV_PointContents(const vec3_t p)
{
    if (!q1_sv.worldmodel || !q1_sv.worldmodel->q1_data ||
        q1_sv.worldmodel->q1_data->num_submodels <= 0) {
        return Q1_CONTENTS_EMPTY;
    }
    const q1_hull_t *hull = &q1_sv.worldmodel->q1_data->submodels[0].hulls[0];
    int cont = Q1_SV_HullPointContents(hull, hull->firstclipnode, p);
    if (cont <= Q1_CONTENTS_EMPTY && cont >= Q1_CONTENTS_SKY) {
        return cont;
    }
    return Q1_CONTENTS_WATER;
}

q1_edict_t *Q1_SV_TestEntityPosition(q1_edict_t *ent)
{
    int movetype = (ent->v.solid == Q1_SOLID_TRIGGER || ent->v.solid == Q1_SOLID_NOT)
                       ? Q1_MOVE_NOMONSTERS
                       : Q1_MOVE_NORMAL;
    q1_trace_t tr = Q1_SV_Move(ent->v.origin, ent->v.mins, ent->v.maxs,
                               ent->v.origin, movetype, ent);
    if (tr.startsolid) {
        return Q1_EDICT_NUM(0);
    }
    return NULL;
}

bool Q1_SV_RecursiveHullCheck(const q1_hull_t *hull, int num, float p1f, float p2f,
                              const vec3_t p1, const vec3_t p2, q1_trace_t *trace)
{
    if (num < 0) {
        if (num != Q1_CONTENTS_SOLID) {
            trace->allsolid = false;
            if (num == Q1_CONTENTS_EMPTY) {
                trace->inopen = true;
            } else {
                trace->inwater = true;
            }
        } else {
            trace->startsolid = true;
        }
        return true;
    }

    if (!hull || !hull->clipnodes || !hull->planes ||
        num < hull->firstclipnode || num > hull->lastclipnode) {
        trace->allsolid = false;
        return true;
    }

    const q1_clipnode_t *node = &hull->clipnodes[num];
    const cplane_t *plane = &hull->planes[node->planenum];

    float t1, t2;
    if (plane->type < 3) {
        t1 = p1[plane->type] - plane->dist;
        t2 = p2[plane->type] - plane->dist;
    } else {
        t1 = DotProduct(plane->normal, p1) - plane->dist;
        t2 = DotProduct(plane->normal, p2) - plane->dist;
    }

    if (t1 >= 0.0f && t2 >= 0.0f) {
        return Q1_SV_RecursiveHullCheck(hull, node->children[0], p1f, p2f, p1, p2, trace);
    }
    if (t1 < 0.0f && t2 < 0.0f) {
        return Q1_SV_RecursiveHullCheck(hull, node->children[1], p1f, p2f, p1, p2, trace);
    }

    float frac;
    if (t1 < 0.0f) {
        frac = (t1 + Q1_DIST_EPSILON) / (t1 - t2);
    } else {
        frac = (t1 - Q1_DIST_EPSILON) / (t1 - t2);
    }
    if (frac < 0.0f) frac = 0.0f;
    if (frac > 1.0f) frac = 1.0f;

    float midf = p1f + (p2f - p1f) * frac;
    vec3_t mid;
    for (int i = 0; i < 3; i++) {
        mid[i] = p1[i] + frac * (p2[i] - p1[i]);
    }

    int side = (t1 < 0.0f) ? 1 : 0;

    if (!Q1_SV_RecursiveHullCheck(hull, node->children[side], p1f, midf, p1, mid, trace)) {
        return false;
    }

    if (Q1_SV_HullPointContents(hull, node->children[side ^ 1], mid) != Q1_CONTENTS_SOLID) {
        return Q1_SV_RecursiveHullCheck(hull, node->children[side ^ 1], midf, p2f, mid, p2, trace);
    }

    if (trace->allsolid) {
        return false;
    }

    if (!side) {
        VectorCopy(plane->normal, trace->plane.normal);
        trace->plane.dist = plane->dist;
    } else {
        VectorNegate(plane->normal, trace->plane.normal);
        trace->plane.dist = -plane->dist;
    }

    while (Q1_SV_HullPointContents(hull, hull->firstclipnode, mid) == Q1_CONTENTS_SOLID) {
        frac -= 0.1f;
        if (frac < 0.0f) {
            trace->fraction = midf;
            VectorCopy(mid, trace->endpos);
            return false;
        }
        midf = p1f + (p2f - p1f) * frac;
        for (int i = 0; i < 3; i++) {
            mid[i] = p1[i] + frac * (p2[i] - p1[i]);
        }
    }

    trace->fraction = midf;
    VectorCopy(mid, trace->endpos);
    return false;
}

static q1_trace_t Q1_SV_ClipMoveToEntity(q1_edict_t *ent,
                                         const vec3_t start, const vec3_t mins, const vec3_t maxs,
                                         const vec3_t end, int force_hull)
{
    q1_trace_t trace;
    memset(&trace, 0, sizeof(trace));
    trace.fraction = 1.0f;
    trace.allsolid = true;
    VectorCopy(end, trace.endpos);

    vec3_t offset;
    const q1_hull_t *hull = Q1_SV_HullForEntity(ent, mins, maxs, offset, force_hull);

    vec3_t start_l, end_l;
    VectorSubtract(start, offset, start_l);
    VectorSubtract(end, offset, end_l);

    bool rotated = (ent->v.solid == Q1_SOLID_BSP) &&
                   (ent->v.angles[0] != 0.0f || ent->v.angles[1] != 0.0f || ent->v.angles[2] != 0.0f);
    vec3_t forward, right, up;
    if (rotated) {
        AngleVectors(ent->v.angles, forward, right, up);
        vec3_t tmp;
        VectorCopy(start_l, tmp);
        start_l[0] = DotProduct(tmp, forward);
        start_l[1] = -DotProduct(tmp, right);
        start_l[2] = DotProduct(tmp, up);
        VectorCopy(end_l, tmp);
        end_l[0] = DotProduct(tmp, forward);
        end_l[1] = -DotProduct(tmp, right);
        end_l[2] = DotProduct(tmp, up);
    }

    Q1_SV_RecursiveHullCheck(hull, hull->firstclipnode, 0.0f, 1.0f, start_l, end_l, &trace);

    if (rotated && trace.fraction != 1.0f) {
        vec3_t tmp;
        VectorCopy(trace.plane.normal, tmp);
        for (int i = 0; i < 3; i++) {
            trace.plane.normal[i] = tmp[0] * forward[i] - tmp[1] * right[i] + tmp[2] * up[i];
        }
        VectorNormalize(trace.plane.normal);
        for (int i = 0; i < 3; i++) {
            trace.endpos[i] = start[i] + trace.fraction * (end[i] - start[i]);
        }
    } else if (trace.fraction != 1.0f) {
        VectorAdd(trace.endpos, offset, trace.endpos);
    }
    if (trace.fraction < 1.0f || trace.startsolid) {
        trace.ent = ent;
    }
    return trace;
}

typedef struct {
    vec3_t      boxmins, boxmaxs;
    const float *mins;
    const float *maxs;
    vec3_t      mins2, maxs2;
    const float *start;
    const float *end;
    q1_trace_t  trace;
    int         type;
    q1_edict_t  *passedict;
} q1_moveclip_t;

static void Q1_SV_ClipToLinks(q1_areanode_t *node, q1_moveclip_t *clip)
{
    q1_link_t *l, *next;
    for (l = node->solid_edicts.next; l != &node->solid_edicts; l = next) {
        next = l->next;
        q1_edict_t *touch = Q1_EDICT_FROM_AREA(l);
        if (touch->v.solid == Q1_SOLID_NOT) continue;
        if (touch == clip->passedict) continue;
        if (touch->v.solid == Q1_SOLID_TRIGGER) continue;

        if (clip->type == Q1_MOVE_NOMONSTERS && touch->v.solid != Q1_SOLID_BSP) {
            continue;
        }

        if (clip->boxmins[0] > touch->v.absmax[0] ||
            clip->boxmins[1] > touch->v.absmax[1] ||
            clip->boxmins[2] > touch->v.absmax[2] ||
            clip->boxmaxs[0] < touch->v.absmin[0] ||
            clip->boxmaxs[1] < touch->v.absmin[1] ||
            clip->boxmaxs[2] < touch->v.absmin[2]) {
            continue;
        }

        if (clip->passedict && clip->passedict->v.size[0] && !touch->v.size[0]) {
            continue; // points never interact
        }

        if (clip->trace.allsolid) return;

        if (clip->passedict) {
            if (Q1_PROG_TO_EDICT(touch->v.owner) == clip->passedict) continue;
            if (Q1_PROG_TO_EDICT(clip->passedict->v.owner) == touch) continue;
            if (q1_pr.is_hexen2) {
                bool p_phase = ((int)clip->passedict->v.solid == H2_SOLID_PHASE);
                bool t_phase = ((int)touch->v.solid == H2_SOLID_PHASE);
                if (p_phase && (((int)touch->v.flags & Q1_FL_MONSTER) || (int)touch->v.movetype == Q1_MOVETYPE_WALK))
                    continue;
                if (t_phase && (((int)clip->passedict->v.flags & Q1_FL_MONSTER) || (int)clip->passedict->v.movetype == Q1_MOVETYPE_WALK))
                    continue;
            }
        }

        q1_trace_t tr;
        int fhull = (q1_pr.is_hexen2 && clip->passedict)
                        ? (int)H2_E_GetFloat(clip->passedict, q1_pr.h2_f.hull, 0.0f)
                        : 0;
        if ((int)touch->v.flags & Q1_FL_MONSTER) {
            tr = Q1_SV_ClipMoveToEntity(touch, clip->start, clip->mins2, clip->maxs2, clip->end, fhull);
        } else {
            tr = Q1_SV_ClipMoveToEntity(touch, clip->start, clip->mins, clip->maxs, clip->end, fhull);
        }

        if (tr.allsolid || tr.startsolid || tr.fraction < clip->trace.fraction) {
            tr.ent = touch;
            if (clip->trace.startsolid) {
                clip->trace = tr;
                clip->trace.startsolid = true;
            } else {
                clip->trace = tr;
            }
        } else if (tr.startsolid) {
            clip->trace.startsolid = true;
        }
    }

    if (node->axis == -1) return;
    if (clip->boxmaxs[node->axis] > node->dist) {
        Q1_SV_ClipToLinks(node->children[0], clip);
    }
    if (clip->boxmins[node->axis] < node->dist) {
        Q1_SV_ClipToLinks(node->children[1], clip);
    }
}

static void Q1_SV_MoveBounds(const vec3_t start, const vec3_t mins, const vec3_t maxs,
                             const vec3_t end, vec3_t boxmins, vec3_t boxmaxs)
{
    for (int i = 0; i < 3; i++) {
        if (end[i] > start[i]) {
            boxmins[i] = start[i] + mins[i] - 1.0f;
            boxmaxs[i] = end[i] + maxs[i] + 1.0f;
        } else {
            boxmins[i] = end[i] + mins[i] - 1.0f;
            boxmaxs[i] = start[i] + maxs[i] + 1.0f;
        }
    }
}

q1_trace_t Q1_SV_Move(const vec3_t start, const vec3_t mins, const vec3_t maxs,
                      const vec3_t end, int type, q1_edict_t *passedict)
{
    q1_moveclip_t clip;
    memset(&clip, 0, sizeof(clip));

    int fhull = (q1_pr.is_hexen2 && passedict)
                    ? (int)H2_E_GetFloat(passedict, q1_pr.h2_f.hull, 0.0f)
                    : 0;
    clip.trace = Q1_SV_ClipMoveToEntity(Q1_EDICT_NUM(0), start, mins, maxs, end, fhull);
    if (clip.trace.allsolid) {
        return clip.trace;
    }
    clip.start = start;
    clip.end = end;
    clip.mins = mins;
    clip.maxs = maxs;
    clip.type = type;
    clip.passedict = passedict;

    if (type == Q1_MOVE_MISSILE) {
        for (int i = 0; i < 3; i++) {
            clip.mins2[i] = -15.0f;
            clip.maxs2[i] = 15.0f;
        }
    } else {
        VectorCopy(mins, clip.mins2);
        VectorCopy(maxs, clip.maxs2);
    }

    Q1_SV_MoveBounds(start, clip.mins2, clip.maxs2,
                     clip.trace.fraction < 1.0f ? clip.trace.endpos : end,
                     clip.boxmins, clip.boxmaxs);
    Q1_SV_ClipToLinks(q1_areanodes, &clip);
    return clip.trace;
}
