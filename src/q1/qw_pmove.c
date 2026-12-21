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

#include "q1/qw_defs.h"

#include <math.h>
#include <string.h>

#define QW_STEPSIZE         18.0f
#define QW_STOP_EPSILON     0.1f
#define QW_DIST_EPSILON     0.03125f
#define QW_MAX_CLIP_PLANES  5

const vec3_t qw_player_mins = { -16.0f, -16.0f, -24.0f };
const vec3_t qw_player_maxs = {  16.0f,  16.0f,  32.0f };

void QW_Pmove_DefaultMovevars(qw_movevars_t *mv)
{
    if (!mv) {
        return;
    }
    mv->gravity           = 800.0f;
    mv->stopspeed         = 100.0f;
    mv->maxspeed          = 320.0f;
    mv->spectatormaxspeed = 500.0f;
    mv->accelerate        = 10.0f;
    mv->airaccelerate     = 0.7f;
    mv->wateraccelerate   = 10.0f;
    mv->friction          = 6.0f;
    mv->waterfriction     = 1.0f;
    mv->entgravity        = 1.0f;
}

/* =========================================================================
 * Hull & Box Collision Helpers
 * ========================================================================= */

typedef struct {
    q1_hull_t       hull;
    q1_clipnode_t   clipnodes[6];
    cplane_t        planes[6];
} qw_boxhull_t;

static void QW_PM_BuildBoxHull(qw_boxhull_t *bh, const vec3_t mins, const vec3_t maxs)
{
    memset(bh, 0, sizeof(*bh));
    bh->hull.clipnodes = bh->clipnodes;
    bh->hull.planes = bh->planes;
    bh->hull.firstclipnode = 0;
    bh->hull.lastclipnode = 5;

    for (int i = 0; i < 6; i++) {
        bh->clipnodes[i].planenum = i;
        int side = i & 1;
        bh->clipnodes[i].children[side] = Q1_CONTENTS_EMPTY;
        bh->clipnodes[i].children[side ^ 1] = (i != 5) ? (i + 1) : Q1_CONTENTS_SOLID;
        bh->planes[i].type = (byte)(i >> 1);
        bh->planes[i].normal[i >> 1] = 1.0f;
    }

    bh->planes[0].dist = maxs[0];
    bh->planes[1].dist = mins[0];
    bh->planes[2].dist = maxs[1];
    bh->planes[3].dist = mins[1];
    bh->planes[4].dist = maxs[2];
    bh->planes[5].dist = mins[2];
}

int QW_PM_HullPointContents(const q1_hull_t *hull, int num, const vec3_t p)
{
    if (!hull || !hull->clipnodes || !hull->planes) {
        return Q1_CONTENTS_EMPTY;
    }

    while (num >= 0) {
        if (num < hull->firstclipnode || num > hull->lastclipnode) {
            return Q1_CONTENTS_EMPTY;
        }
        const q1_clipnode_t *node = hull->clipnodes + num;
        const cplane_t *plane = hull->planes + node->planenum;

        float d;
        if (plane->type < 3) {
            d = p[plane->type] - plane->dist;
        } else {
            d = DotProduct(plane->normal, p) - plane->dist;
        }
        num = (d < 0.0f) ? node->children[1] : node->children[0];
    }
    return num;
}

static bool QW_PM_RecursiveHullCheck(const q1_hull_t *hull, int num,
                                     float p1f, float p2f,
                                     const vec3_t p1, const vec3_t p2,
                                     qw_pmtrace_t *trace, int depth)
{
    if (depth > 256) {
        return true;
    }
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

    const q1_clipnode_t *node = hull->clipnodes + num;
    const cplane_t *plane = hull->planes + node->planenum;

    float t1, t2;
    if (plane->type < 3) {
        t1 = p1[plane->type] - plane->dist;
        t2 = p2[plane->type] - plane->dist;
    } else {
        t1 = DotProduct(plane->normal, p1) - plane->dist;
        t2 = DotProduct(plane->normal, p2) - plane->dist;
    }

    if (t1 >= 0.0f && t2 >= 0.0f) {
        return QW_PM_RecursiveHullCheck(hull, node->children[0], p1f, p2f, p1, p2, trace, depth + 1);
    }
    if (t1 < 0.0f && t2 < 0.0f) {
        return QW_PM_RecursiveHullCheck(hull, node->children[1], p1f, p2f, p1, p2, trace, depth + 1);
    }

    float denom = t1 - t2;
    float frac;
    if (fabsf(denom) < 1e-6f) {
        frac = 0.0f;
    } else if (t1 < 0.0f) {
        frac = (t1 + QW_DIST_EPSILON) / denom;
    } else {
        frac = (t1 - QW_DIST_EPSILON) / denom;
    }
    if (frac < 0.0f) frac = 0.0f;
    if (frac > 1.0f) frac = 1.0f;

    float midf = p1f + (p2f - p1f) * frac;
    vec3_t mid;
    mid[0] = p1[0] + frac * (p2[0] - p1[0]);
    mid[1] = p1[1] + frac * (p2[1] - p1[1]);
    mid[2] = p1[2] + frac * (p2[2] - p1[2]);

    int side = (t1 < 0.0f) ? 1 : 0;

    if (!QW_PM_RecursiveHullCheck(hull, node->children[side], p1f, midf, p1, mid, trace, depth + 1)) {
        return false;
    }

    if (QW_PM_HullPointContents(hull, node->children[side ^ 1], mid) != Q1_CONTENTS_SOLID) {
        return QW_PM_RecursiveHullCheck(hull, node->children[side ^ 1], midf, p2f, mid, p2, trace, depth + 1);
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

    int guard = 0;
    while (QW_PM_HullPointContents(hull, hull->firstclipnode, mid) == Q1_CONTENTS_SOLID) {
        frac -= 0.1f;
        if (frac < 0.0f || ++guard > 16) {
            trace->fraction = midf;
            VectorCopy(mid, trace->endpos);
            return false;
        }
        midf = p1f + (p2f - p1f) * frac;
        mid[0] = p1[0] + frac * (p2[0] - p1[0]);
        mid[1] = p1[1] + frac * (p2[1] - p1[1]);
        mid[2] = p1[2] + frac * (p2[2] - p1[2]);
    }

    trace->fraction = midf;
    VectorCopy(mid, trace->endpos);
    return false;
}

static const q1_hull_t *QW_PM_HullForPhysent(const qw_physent_t *pe, int hull_idx,
                                             qw_boxhull_t *scratch_box, vec3_t out_offset)
{
    if (pe->bsp && pe->bsp->q1_data && pe->submodel >= 0 &&
        pe->submodel < pe->bsp->q1_data->num_submodels) {
        const q1_hull_t *h = &pe->bsp->q1_data->submodels[pe->submodel].hulls[hull_idx];
        VectorCopy(pe->origin, out_offset);
        return h;
    }

    vec3_t mins, maxs;
    VectorSubtract(pe->mins, qw_player_maxs, mins);
    VectorSubtract(pe->maxs, qw_player_mins, maxs);
    QW_PM_BuildBoxHull(scratch_box, mins, maxs);
    VectorCopy(pe->origin, out_offset);
    return &scratch_box->hull;
}

int QW_PM_PointContents(const qw_playermove_t *pm, const vec3_t p)
{
    if (!pm || pm->numphysent <= 0) {
        return Q1_CONTENTS_EMPTY;
    }
    const qw_physent_t *world = &pm->physents[0];
    if (!world->bsp || !world->bsp->q1_data || world->bsp->q1_data->num_submodels <= 0) {
        return Q1_CONTENTS_EMPTY;
    }
    const q1_hull_t *hull = &world->bsp->q1_data->submodels[0].hulls[0];
    return QW_PM_HullPointContents(hull, hull->firstclipnode, p);
}

bool QW_PM_TestPlayerPosition(const qw_playermove_t *pm, const vec3_t pos)
{
    if (!pm) {
        return true;
    }
    for (int i = 0; i < pm->numphysent; i++) {
        const qw_physent_t *pe = &pm->physents[i];
        qw_boxhull_t bh;
        vec3_t offset;
        const q1_hull_t *hull = QW_PM_HullForPhysent(pe, 1, &bh, offset);
        if (!hull || !hull->clipnodes) {
            continue;
        }
        vec3_t test;
        VectorSubtract(pos, offset, test);
        if (QW_PM_HullPointContents(hull, hull->firstclipnode, test) == Q1_CONTENTS_SOLID) {
            return false;
        }
    }
    return true;
}

qw_pmtrace_t QW_PM_PlayerMove(const qw_playermove_t *pm, const vec3_t start, const vec3_t end)
{
    qw_pmtrace_t total;
    memset(&total, 0, sizeof(total));
    total.fraction = 1.0f;
    total.ent = -1;
    VectorCopy(end, total.endpos);

    if (!pm) {
        return total;
    }

    for (int i = 0; i < pm->numphysent; i++) {
        const qw_physent_t *pe = &pm->physents[i];
        qw_boxhull_t bh;
        vec3_t offset;
        const q1_hull_t *hull = QW_PM_HullForPhysent(pe, 1, &bh, offset);
        if (!hull || !hull->clipnodes) {
            continue;
        }

        vec3_t start_l, end_l;
        VectorSubtract(start, offset, start_l);
        VectorSubtract(end, offset, end_l);

        qw_pmtrace_t trace;
        memset(&trace, 0, sizeof(trace));
        trace.fraction = 1.0f;
        trace.allsolid = true;
        VectorCopy(end_l, trace.endpos);

        QW_PM_RecursiveHullCheck(hull, hull->firstclipnode, 0.0f, 1.0f, start_l, end_l, &trace, 0);

        if (trace.allsolid) {
            trace.startsolid = true;
            total.allsolid = true;
        }
        if (trace.startsolid) {
            trace.fraction = 0.0f;
            total.startsolid = true;
        }
        if (trace.fraction < total.fraction) {
            VectorAdd(trace.endpos, offset, trace.endpos);
            bool saved_allsolid = total.allsolid;
            bool saved_startsolid = total.startsolid;
            total = trace;
            total.allsolid |= saved_allsolid;
            total.startsolid |= saved_startsolid;
            total.ent = i;
        }
    }

    return total;
}

/* =========================================================================
 * Core QuakeWorld Player Movement Physics
 * ========================================================================= */

static int QW_PM_ClipVelocity(const vec3_t in, const vec3_t normal, vec3_t out, float overbounce)
{
    int blocked = 0;
    if (normal[2] > 0.0f) {
        blocked |= 1;
    }
    if (normal[2] == 0.0f) {
        blocked |= 2;
    }

    float backoff = DotProduct(in, normal) * overbounce;
    for (int i = 0; i < 3; i++) {
        out[i] = in[i] - normal[i] * backoff;
        if (out[i] > -QW_STOP_EPSILON && out[i] < QW_STOP_EPSILON) {
            out[i] = 0.0f;
        }
    }
    return blocked;
}

static void QW_PM_AddTouch(qw_playermove_t *pm, int ent_idx)
{
    if (ent_idx < 0 || pm->numtouch >= QW_MAX_PHYSENTS) {
        return;
    }
    pm->touchindex[pm->numtouch++] = ent_idx;
}

static int QW_PM_FlyMove(qw_playermove_t *pm, float frametime)
{
    vec3_t planes[QW_MAX_CLIP_PLANES];
    vec3_t primal_vel, orig_vel;
    VectorCopy(pm->velocity, orig_vel);
    VectorCopy(pm->velocity, primal_vel);

    int numplanes = 0;
    int blocked = 0;
    float time_left = frametime;

    for (int bump = 0; bump < 4; bump++) {
        vec3_t end;
        VectorMA(pm->origin, time_left, pm->velocity, end);

        qw_pmtrace_t trace = QW_PM_PlayerMove(pm, pm->origin, end);
        if (trace.startsolid || trace.allsolid) {
            VectorClear(pm->velocity);
            return 3;
        }

        if (trace.fraction > 0.0f) {
            VectorCopy(trace.endpos, pm->origin);
            numplanes = 0;
        }

        if (trace.fraction == 1.0f) {
            break;
        }

        QW_PM_AddTouch(pm, trace.ent);

        if (trace.plane.normal[2] > 0.7f) {
            blocked |= 1;
        }
        if (trace.plane.normal[2] == 0.0f) {
            blocked |= 2;
        }

        time_left -= time_left * trace.fraction;

        if (numplanes >= QW_MAX_CLIP_PLANES) {
            VectorClear(pm->velocity);
            break;
        }

        VectorCopy(trace.plane.normal, planes[numplanes]);
        numplanes++;

        int i, j;
        for (i = 0; i < numplanes; i++) {
            QW_PM_ClipVelocity(orig_vel, planes[i], pm->velocity, 1.0f);
            for (j = 0; j < numplanes; j++) {
                if (j != i && DotProduct(pm->velocity, planes[j]) < 0.0f) {
                    break;
                }
            }
            if (j == numplanes) {
                break;
            }
        }

        if (i == numplanes) {
            if (numplanes != 2) {
                VectorClear(pm->velocity);
                break;
            }
            vec3_t dir;
            CrossProduct(planes[0], planes[1], dir);
            float d = DotProduct(dir, pm->velocity);
            VectorScale(dir, d, pm->velocity);
        }

        if (DotProduct(pm->velocity, primal_vel) <= 0.0f) {
            VectorClear(pm->velocity);
            break;
        }
    }

    if (pm->waterjumptime > 0.0f) {
        VectorCopy(primal_vel, pm->velocity);
    }
    return blocked;
}

static void QW_PM_GroundMove(qw_playermove_t *pm, float frametime)
{
    pm->velocity[2] = 0.0f;
    if (pm->velocity[0] == 0.0f && pm->velocity[1] == 0.0f) {
        return;
    }

    vec3_t dest;
    dest[0] = pm->origin[0] + pm->velocity[0] * frametime;
    dest[1] = pm->origin[1] + pm->velocity[1] * frametime;
    dest[2] = pm->origin[2];

    qw_pmtrace_t trace = QW_PM_PlayerMove(pm, pm->origin, dest);
    if (trace.fraction == 1.0f) {
        VectorCopy(trace.endpos, pm->origin);
        return;
    }

    vec3_t orig, orig_vel, down, down_vel, up;
    VectorCopy(pm->origin, orig);
    VectorCopy(pm->velocity, orig_vel);

    QW_PM_FlyMove(pm, frametime);
    VectorCopy(pm->origin, down);
    VectorCopy(pm->velocity, down_vel);

    VectorCopy(orig, pm->origin);
    VectorCopy(orig_vel, pm->velocity);

    /* Try stepping up QW_STEPSIZE units */
    VectorCopy(pm->origin, dest);
    dest[2] += QW_STEPSIZE;
    trace = QW_PM_PlayerMove(pm, pm->origin, dest);
    if (!trace.startsolid && !trace.allsolid) {
        VectorCopy(trace.endpos, pm->origin);
    }

    QW_PM_FlyMove(pm, frametime);

    /* Press back down */
    VectorCopy(pm->origin, dest);
    dest[2] -= QW_STEPSIZE;
    trace = QW_PM_PlayerMove(pm, pm->origin, dest);
    if (trace.plane.normal[2] < 0.7f) {
        VectorCopy(down, pm->origin);
        VectorCopy(down_vel, pm->velocity);
        return;
    }
    if (!trace.startsolid && !trace.allsolid) {
        VectorCopy(trace.endpos, pm->origin);
    }
    VectorCopy(pm->origin, up);

    float downdist = (down[0] - orig[0]) * (down[0] - orig[0]) +
                     (down[1] - orig[1]) * (down[1] - orig[1]);
    float updist   = (up[0] - orig[0]) * (up[0] - orig[0]) +
                     (up[1] - orig[1]) * (up[1] - orig[1]);

    if (downdist > updist) {
        VectorCopy(down, pm->origin);
        VectorCopy(down_vel, pm->velocity);
    } else {
        pm->velocity[2] = down_vel[2];
    }
}

static void QW_PM_Friction(qw_playermove_t *pm, const qw_movevars_t *mv, float frametime)
{
    if (pm->waterjumptime > 0.0f) {
        return;
    }

    float *vel = pm->velocity;
    float speed = sqrtf(vel[0] * vel[0] + vel[1] * vel[1] + vel[2] * vel[2]);
    if (speed < 1.0f) {
        vel[0] = 0.0f;
        vel[1] = 0.0f;
        return;
    }

    float friction = mv->friction;
    if (pm->onground != -1) {
        vec3_t start, stop;
        start[0] = stop[0] = pm->origin[0] + (vel[0] / speed) * 16.0f;
        start[1] = stop[1] = pm->origin[1] + (vel[1] / speed) * 16.0f;
        start[2] = pm->origin[2] + qw_player_mins[2];
        stop[2] = start[2] - 34.0f;
        qw_pmtrace_t trace = QW_PM_PlayerMove(pm, start, stop);
        if (trace.fraction == 1.0f) {
            friction *= 2.0f;
        }
    }

    float drop = 0.0f;
    if (pm->waterlevel >= 2) {
        drop += speed * mv->waterfriction * (float)pm->waterlevel * frametime;
    } else if (pm->onground != -1) {
        float control = (speed < mv->stopspeed) ? mv->stopspeed : speed;
        drop += control * friction * frametime;
    }

    float newspeed = speed - drop;
    if (newspeed < 0.0f) {
        newspeed = 0.0f;
    }
    newspeed /= speed;
    VectorScale(vel, newspeed, vel);
}

static void QW_PM_Accelerate(qw_playermove_t *pm, const vec3_t wishdir,
                             float wishspeed, float accel, float frametime)
{
    if (pm->dead || pm->waterjumptime > 0.0f) {
        return;
    }
    float currentspeed = DotProduct(pm->velocity, wishdir);
    float addspeed = wishspeed - currentspeed;
    if (addspeed <= 0.0f) {
        return;
    }
    float accelspeed = accel * frametime * wishspeed;
    if (accelspeed > addspeed) {
        accelspeed = addspeed;
    }
    VectorMA(pm->velocity, accelspeed, wishdir, pm->velocity);
}

static void QW_PM_AirAccelerate(qw_playermove_t *pm, const vec3_t wishdir,
                                float wishspeed, float accel, float frametime)
{
    if (pm->dead || pm->waterjumptime > 0.0f) {
        return;
    }
    float wishspd = (wishspeed > 30.0f) ? 30.0f : wishspeed;
    float currentspeed = DotProduct(pm->velocity, wishdir);
    float addspeed = wishspd - currentspeed;
    if (addspeed <= 0.0f) {
        return;
    }
    float accelspeed = accel * wishspeed * frametime;
    if (accelspeed > addspeed) {
        accelspeed = addspeed;
    }
    VectorMA(pm->velocity, accelspeed, wishdir, pm->velocity);
}

static void QW_PM_WaterMove(qw_playermove_t *pm, const qw_movevars_t *mv,
                            const vec3_t forward, const vec3_t right, float frametime)
{
    vec3_t wishvel;
    for (int i = 0; i < 3; i++) {
        wishvel[i] = forward[i] * pm->cmd.forwardmove + right[i] * pm->cmd.sidemove;
    }
    if (!pm->cmd.forwardmove && !pm->cmd.sidemove && !pm->cmd.upmove) {
        wishvel[2] -= 60.0f;
    } else {
        wishvel[2] += pm->cmd.upmove;
    }

    vec3_t wishdir;
    VectorCopy(wishvel, wishdir);
    float wishspeed = VectorNormalize(wishdir);
    if (wishspeed > mv->maxspeed) {
        wishspeed = mv->maxspeed;
    }
    wishspeed *= 0.7f;

    QW_PM_Accelerate(pm, wishdir, wishspeed, mv->wateraccelerate, frametime);

    vec3_t dest, start;
    VectorMA(pm->origin, frametime, pm->velocity, dest);
    VectorCopy(dest, start);
    start[2] += QW_STEPSIZE + 1.0f;
    qw_pmtrace_t trace = QW_PM_PlayerMove(pm, start, dest);
    if (!trace.startsolid && !trace.allsolid) {
        VectorCopy(trace.endpos, pm->origin);
        return;
    }

    QW_PM_FlyMove(pm, frametime);
}

static void QW_PM_AirMove(qw_playermove_t *pm, const qw_movevars_t *mv,
                          const vec3_t fwd_in, const vec3_t right_in, float frametime)
{
    vec3_t forward = { fwd_in[0], fwd_in[1], 0.0f };
    vec3_t right   = { right_in[0], right_in[1], 0.0f };
    VectorNormalize(forward);
    VectorNormalize(right);

    vec3_t wishvel;
    wishvel[0] = forward[0] * pm->cmd.forwardmove + right[0] * pm->cmd.sidemove;
    wishvel[1] = forward[1] * pm->cmd.forwardmove + right[1] * pm->cmd.sidemove;
    wishvel[2] = 0.0f;

    vec3_t wishdir;
    VectorCopy(wishvel, wishdir);
    float wishspeed = VectorNormalize(wishdir);
    if (wishspeed > mv->maxspeed) {
        wishspeed = mv->maxspeed;
    }

    if (pm->onground != -1) {
        pm->velocity[2] = 0.0f;
        QW_PM_Accelerate(pm, wishdir, wishspeed, mv->accelerate, frametime);
        pm->velocity[2] -= mv->entgravity * mv->gravity * frametime;
        QW_PM_GroundMove(pm, frametime);
    } else {
        QW_PM_AirAccelerate(pm, wishdir, wishspeed, mv->accelerate, frametime);
        pm->velocity[2] -= mv->entgravity * mv->gravity * frametime;
        QW_PM_FlyMove(pm, frametime);
    }
}

static void QW_PM_CategorizePosition(qw_playermove_t *pm)
{
    vec3_t point = { pm->origin[0], pm->origin[1], pm->origin[2] - 1.0f };

    if (pm->velocity[2] > 180.0f) {
        pm->onground = -1;
    } else {
        qw_pmtrace_t tr = QW_PM_PlayerMove(pm, pm->origin, point);
        if (tr.plane.normal[2] < 0.7f) {
            pm->onground = -1;
        } else {
            pm->onground = tr.ent;
        }
        if (pm->onground != -1) {
            pm->waterjumptime = 0.0f;
            if (!tr.startsolid && !tr.allsolid) {
                VectorCopy(tr.endpos, pm->origin);
            }
        }
        if (tr.ent > 0) {
            QW_PM_AddTouch(pm, tr.ent);
        }
    }

    pm->waterlevel = 0;
    pm->watertype = Q1_CONTENTS_EMPTY;

    point[2] = pm->origin[2] + qw_player_mins[2] + 1.0f;
    int cont = QW_PM_PointContents(pm, point);
    if (cont <= Q1_CONTENTS_WATER) {
        pm->watertype = cont;
        pm->waterlevel = 1;
        point[2] = pm->origin[2] + (qw_player_mins[2] + qw_player_maxs[2]) * 0.5f;
        cont = QW_PM_PointContents(pm, point);
        if (cont <= Q1_CONTENTS_WATER) {
            pm->waterlevel = 2;
            point[2] = pm->origin[2] + 22.0f;
            cont = QW_PM_PointContents(pm, point);
            if (cont <= Q1_CONTENTS_WATER) {
                pm->waterlevel = 3;
            }
        }
    }
}

static void QW_PM_JumpButton(qw_playermove_t *pm, float frametime)
{
    if (pm->dead) {
        pm->oldbuttons |= Q1_BUTTON_JUMP;
        return;
    }
    if (pm->waterjumptime > 0.0f) {
        pm->waterjumptime -= frametime;
        if (pm->waterjumptime < 0.0f) {
            pm->waterjumptime = 0.0f;
        }
        return;
    }
    if (pm->waterlevel >= 2) {
        pm->onground = -1;
        if (pm->watertype == Q1_CONTENTS_WATER) {
            pm->velocity[2] = 100.0f;
        } else if (pm->watertype == Q1_CONTENTS_SLIME) {
            pm->velocity[2] = 80.0f;
        } else {
            pm->velocity[2] = 50.0f;
        }
        return;
    }
    if (pm->onground == -1) {
        return;
    }
    if (pm->oldbuttons & Q1_BUTTON_JUMP) {
        return;
    }
    pm->onground = -1;
    pm->velocity[2] += 270.0f;
    pm->oldbuttons |= Q1_BUTTON_JUMP;
}

static void QW_PM_CheckWaterJump(qw_playermove_t *pm, const vec3_t forward)
{
    if (pm->waterjumptime > 0.0f || pm->velocity[2] < -180.0f) {
        return;
    }

    vec3_t flatfwd = { forward[0], forward[1], 0.0f };
    VectorNormalize(flatfwd);

    vec3_t spot;
    VectorMA(pm->origin, 24.0f, flatfwd, spot);
    spot[2] += 8.0f;
    if (QW_PM_PointContents(pm, spot) != Q1_CONTENTS_SOLID) {
        return;
    }
    spot[2] += 24.0f;
    if (QW_PM_PointContents(pm, spot) != Q1_CONTENTS_EMPTY) {
        return;
    }

    VectorScale(flatfwd, 50.0f, pm->velocity);
    pm->velocity[2] = 310.0f;
    pm->waterjumptime = 2.0f;
    pm->oldbuttons |= Q1_BUTTON_JUMP;
}

static void QW_PM_NudgePosition(qw_playermove_t *pm)
{
    static const int sign[3] = { 0, -1, 1 };
    vec3_t base;

    for (int i = 0; i < 3; i++) {
        pm->origin[i] = (float)((int)(pm->origin[i] * 8.0f)) * 0.125f;
    }
    VectorCopy(pm->origin, base);

    for (int z = 0; z < 3; z++) {
        for (int x = 0; x < 3; x++) {
            for (int y = 0; y < 3; y++) {
                pm->origin[0] = base[0] + (float)sign[x] * 0.125f;
                pm->origin[1] = base[1] + (float)sign[y] * 0.125f;
                pm->origin[2] = base[2] + (float)sign[z] * 0.125f;
                if (QW_PM_TestPlayerPosition(pm, pm->origin)) {
                    return;
                }
            }
        }
    }
    VectorCopy(base, pm->origin);
}

static void QW_PM_SpectatorMove(qw_playermove_t *pm, const qw_movevars_t *mv,
                                const vec3_t fwd_in, const vec3_t right_in, float frametime)
{
    float speed = VectorLength(pm->velocity);
    if (speed < 1.0f) {
        VectorClear(pm->velocity);
    } else {
        float friction = mv->friction * 1.5f;
        float control = (speed < mv->stopspeed) ? mv->stopspeed : speed;
        float drop = control * friction * frametime;
        float newspeed = speed - drop;
        if (newspeed < 0.0f) {
            newspeed = 0.0f;
        }
        VectorScale(pm->velocity, newspeed / speed, pm->velocity);
    }

    vec3_t forward, right;
    VectorCopy(fwd_in, forward);
    VectorCopy(right_in, right);
    VectorNormalize(forward);
    VectorNormalize(right);

    vec3_t wishvel;
    for (int i = 0; i < 3; i++) {
        wishvel[i] = forward[i] * pm->cmd.forwardmove + right[i] * pm->cmd.sidemove;
    }
    wishvel[2] += pm->cmd.upmove;

    vec3_t wishdir;
    VectorCopy(wishvel, wishdir);
    float wishspeed = VectorNormalize(wishdir);
    if (wishspeed > mv->spectatormaxspeed) {
        wishspeed = mv->spectatormaxspeed;
    }

    float currentspeed = DotProduct(pm->velocity, wishdir);
    float addspeed = wishspeed - currentspeed;
    if (addspeed > 0.0f) {
        float accelspeed = mv->accelerate * frametime * wishspeed;
        if (accelspeed > addspeed) {
            accelspeed = addspeed;
        }
        VectorMA(pm->velocity, accelspeed, wishdir, pm->velocity);
    }

    VectorMA(pm->origin, frametime, pm->velocity, pm->origin);
}

void QW_PlayerMove(qw_playermove_t *pm, const qw_movevars_t *mv)
{
    if (!pm || !mv) {
        return;
    }

    float frametime = (float)pm->cmd.msec * 0.001f;
    pm->numtouch = 0;

    vec3_t forward, right, up;
    AngleVectors(pm->angles, forward, right, up);

    if (pm->spectator) {
        VectorCopy(pm->cmd.angles, pm->angles);
        AngleVectors(pm->angles, forward, right, up);
        QW_PM_SpectatorMove(pm, mv, forward, right, frametime);
        pm->onground = -1;
        pm->waterlevel = 0;
        pm->watertype = Q1_CONTENTS_EMPTY;
        return;
    }

    QW_PM_NudgePosition(pm);

    VectorCopy(pm->cmd.angles, pm->angles);
    AngleVectors(pm->angles, forward, right, up);

    QW_PM_CategorizePosition(pm);

    if (pm->waterlevel == 2) {
        QW_PM_CheckWaterJump(pm, forward);
    }

    if (pm->velocity[2] < 0.0f) {
        pm->waterjumptime = 0.0f;
    }

    if (pm->cmd.buttons & Q1_BUTTON_JUMP) {
        QW_PM_JumpButton(pm, frametime);
    } else {
        pm->oldbuttons &= ~Q1_BUTTON_JUMP;
    }

    QW_PM_Friction(pm, mv, frametime);

    if (pm->waterlevel >= 2) {
        QW_PM_WaterMove(pm, mv, forward, right, frametime);
    } else {
        QW_PM_AirMove(pm, mv, forward, right, frametime);
    }

    QW_PM_CategorizePosition(pm);
}
