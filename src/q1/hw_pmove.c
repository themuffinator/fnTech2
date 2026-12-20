/*
===========================================================================
Copyright (C) 1996-1997 Id Software, Inc.
Copyright (C) 1997-1998 Raven Software Corp.
Copyright (C) 2026 fnTech2 contributors

This file is part of fnTech2.

fnTech2 is free software; you can redistribute it and/or modify it under the
terms of the GNU General Public License as published by the Free Software
Foundation; either version 2 of the License, or (at your option) any later
version.
===========================================================================
*/

#include "q1/hw_defs.h"

#include <math.h>
#include <string.h>

#define HW_STEPSIZE         18.0f
#define HW_STOP_EPSILON     0.1f
#define HW_DIST_EPSILON     0.03125f
#define HW_MAX_CLIP_PLANES  5
#define HW_BUTTON_JUMP      2

/* Exact Hexen II / HexenWorld player hulls (origin at feet, z = 0) */
const vec3_t hw_player_mins        = { -16.0f, -16.0f,  0.0f };
const vec3_t hw_player_maxs        = {  16.0f,  16.0f, 56.0f };
const vec3_t hw_player_maxs_crouch = {  16.0f,  16.0f, 28.0f };

void HW_Pmove_DefaultMovevars(qw_movevars_t *mv)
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

typedef struct {
    q1_hull_t       hull;
    q1_clipnode_t   clipnodes[6];
    cplane_t        planes[6];
} hw_boxhull_t;

static void HW_PM_BuildBoxHull(hw_boxhull_t *bh, const vec3_t mins, const vec3_t maxs)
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

static bool HW_PM_RecursiveHullCheck(const q1_hull_t *hull, int num,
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
        return HW_PM_RecursiveHullCheck(hull, node->children[0], p1f, p2f, p1, p2, trace, depth + 1);
    }
    if (t1 < 0.0f && t2 < 0.0f) {
        return HW_PM_RecursiveHullCheck(hull, node->children[1], p1f, p2f, p1, p2, trace, depth + 1);
    }

    float denom = t1 - t2;
    float frac;
    if (fabsf(denom) < 1e-6f) {
        frac = 0.0f;
    } else if (t1 < 0.0f) {
        frac = (t1 + HW_DIST_EPSILON) / denom;
    } else {
        frac = (t1 - HW_DIST_EPSILON) / denom;
    }
    if (frac < 0.0f) frac = 0.0f;
    if (frac > 1.0f) frac = 1.0f;

    float midf = p1f + (p2f - p1f) * frac;
    vec3_t mid;
    mid[0] = p1[0] + frac * (p2[0] - p1[0]);
    mid[1] = p1[1] + frac * (p2[1] - p1[1]);
    mid[2] = p1[2] + frac * (p2[2] - p1[2]);

    int side = (t1 < 0.0f) ? 1 : 0;

    if (!HW_PM_RecursiveHullCheck(hull, node->children[side], p1f, midf, p1, mid, trace, depth + 1)) {
        return false;
    }

    if (QW_PM_HullPointContents(hull, node->children[side ^ 1], mid) != Q1_CONTENTS_SOLID) {
        return HW_PM_RecursiveHullCheck(hull, node->children[side ^ 1], midf, p2f, mid, p2, trace, depth + 1);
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

static const q1_hull_t *HW_PM_HullForPhysent(const qw_physent_t *pe, bool crouched,
                                             hw_boxhull_t *scratch_box, vec3_t out_offset)
{
    if (pe->bsp && pe->bsp->q1_data && pe->submodel >= 0 &&
        pe->submodel < pe->bsp->q1_data->num_submodels) {
        int hull_idx = crouched ? 3 : 1;
        const q1_hull_t *h = &pe->bsp->q1_data->submodels[pe->submodel].hulls[hull_idx];
        if (!h->clipnodes && crouched) {
            /* Graceful fallback for non-Hexen II 4-hull BSPs */
            h = &pe->bsp->q1_data->submodels[pe->submodel].hulls[1];
        }
        VectorCopy(pe->origin, out_offset);
        return h;
    }

    vec3_t mins, maxs;
    VectorSubtract(pe->mins, crouched ? hw_player_maxs_crouch : hw_player_maxs, mins);
    VectorSubtract(pe->maxs, hw_player_mins, maxs);
    HW_PM_BuildBoxHull(scratch_box, mins, maxs);
    VectorCopy(pe->origin, out_offset);
    return &scratch_box->hull;
}

int HW_PM_PointContents(const hw_playermove_t *pm, const vec3_t p)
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

qw_pmtrace_t HW_PM_PlayerMove(const hw_playermove_t *pm, const vec3_t start, const vec3_t end)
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
        hw_boxhull_t bh;
        vec3_t offset;
        const q1_hull_t *hull = HW_PM_HullForPhysent(pe, pm->crouched, &bh, offset);
        if (!hull || !hull->clipnodes) {
            continue;
        }

        vec3_t start_l, end_l;
        VectorSubtract(start, offset, start_l);
        VectorSubtract(end, offset, end_l);

        /* HexenWorld foot-origin (z=0) to centered BSP clip-hull coordinate shift */
        start_l[2] -= hull->clip_mins[2];
        end_l[2]   -= hull->clip_mins[2];

        qw_pmtrace_t trace;
        memset(&trace, 0, sizeof(trace));
        trace.fraction = 1.0f;
        trace.allsolid = true;
        VectorCopy(end_l, trace.endpos);

        HW_PM_RecursiveHullCheck(hull, hull->firstclipnode, 0.0f, 1.0f, start_l, end_l, &trace, 0);

        trace.endpos[2] += hull->clip_mins[2];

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

bool HW_PM_TestPlayerPosition(const hw_playermove_t *pm, const vec3_t pos)
{
    if (!pm) {
        return true;
    }
    qw_pmtrace_t tr = HW_PM_PlayerMove(pm, pos, pos);
    return !(tr.allsolid || tr.startsolid);
}

static int HW_PM_ClipVelocity(const vec3_t in, const vec3_t normal, vec3_t out, float overbounce)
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
        float change = normal[i] * backoff;
        out[i] = in[i] - change;
        if (out[i] > -HW_STOP_EPSILON && out[i] < HW_STOP_EPSILON) {
            out[i] = 0.0f;
        }
    }
    return blocked;
}

static int HW_PM_FlyMove(hw_playermove_t *pm, float frametime)
{
    vec3_t original_velocity, primal_velocity;
    vec3_t planes[HW_MAX_CLIP_PLANES];
    int numplanes = 0;
    int blocked = 0;
    float time_left = frametime;

    VectorCopy(pm->velocity, original_velocity);
    VectorCopy(pm->velocity, primal_velocity);

    for (int bumpcount = 0; bumpcount < 4; bumpcount++) {
        vec3_t end;
        for (int i = 0; i < 3; i++) {
            end[i] = pm->origin[i] + time_left * pm->velocity[i];
        }

        qw_pmtrace_t trace = HW_PM_PlayerMove(pm, pm->origin, end);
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

        if (pm->numtouch < HW_MAX_PHYSENTS && trace.ent >= 0) {
            pm->touchindex[pm->numtouch++] = trace.ent;
        }

        if (trace.plane.normal[2] > 0.7f) blocked |= 1;
        if (trace.plane.normal[2] == 0.0f) blocked |= 2;

        time_left -= time_left * trace.fraction;
        if (numplanes >= HW_MAX_CLIP_PLANES) {
            VectorClear(pm->velocity);
            break;
        }

        VectorCopy(trace.plane.normal, planes[numplanes]);
        numplanes++;

        int i, j;
        for (i = 0; i < numplanes; i++) {
            HW_PM_ClipVelocity(original_velocity, planes[i], pm->velocity, 1.0f);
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

        if (DotProduct(pm->velocity, primal_velocity) <= 0.0f) {
            VectorClear(pm->velocity);
            break;
        }
    }

    if (pm->waterjumptime > 0.0f) {
        VectorCopy(primal_velocity, pm->velocity);
    }
    return blocked;
}

static void HW_PM_GroundMove(hw_playermove_t *pm, float frametime)
{
    pm->velocity[2] = 0.0f;
    if (!pm->velocity[0] && !pm->velocity[1]) {
        return;
    }

    vec3_t dest = {
        pm->origin[0] + pm->velocity[0] * frametime,
        pm->origin[1] + pm->velocity[1] * frametime,
        pm->origin[2]
    };

    qw_pmtrace_t trace = HW_PM_PlayerMove(pm, pm->origin, dest);
    if (trace.fraction == 1.0f) {
        VectorCopy(trace.endpos, pm->origin);
        return;
    }

    vec3_t original, originalvel, down, downvel, up;
    VectorCopy(pm->origin, original);
    VectorCopy(pm->velocity, originalvel);

    HW_PM_FlyMove(pm, frametime);
    VectorCopy(pm->origin, down);
    VectorCopy(pm->velocity, downvel);

    VectorCopy(original, pm->origin);
    VectorCopy(originalvel, pm->velocity);

    VectorCopy(pm->origin, dest);
    dest[2] += HW_STEPSIZE;
    trace = HW_PM_PlayerMove(pm, pm->origin, dest);
    if (!trace.startsolid && !trace.allsolid) {
        VectorCopy(trace.endpos, pm->origin);
    }

    HW_PM_FlyMove(pm, frametime);

    VectorCopy(pm->origin, dest);
    dest[2] -= HW_STEPSIZE;
    trace = HW_PM_PlayerMove(pm, pm->origin, dest);
    if (trace.plane.normal[2] < 0.7f) {
        VectorCopy(down, pm->origin);
        VectorCopy(downvel, pm->velocity);
        return;
    }
    if (!trace.startsolid && !trace.allsolid) {
        VectorCopy(trace.endpos, pm->origin);
    }
    VectorCopy(pm->origin, up);

    float downdist = (down[0] - original[0]) * (down[0] - original[0]) +
                     (down[1] - original[1]) * (down[1] - original[1]);
    float updist   = (up[0]   - original[0]) * (up[0]   - original[0]) +
                     (up[1]   - original[1]) * (up[1]   - original[1]);

    if (downdist > updist) {
        VectorCopy(down, pm->origin);
        VectorCopy(downvel, pm->velocity);
    } else {
        pm->velocity[2] = downvel[2];
    }
}

static void HW_PM_Friction(hw_playermove_t *pm, const qw_movevars_t *mv, float frametime)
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

    float drop = 0.0f;
    if (pm->onground != -1 || pm->movetype == Q1_MOVETYPE_FLY) {
        float control = (speed < mv->stopspeed) ? mv->stopspeed : speed;
        drop += control * mv->friction * frametime;
    }
    if (pm->waterlevel > 0) {
        drop += speed * mv->waterfriction * (float)pm->waterlevel * frametime;
    }

    float newspeed = speed - drop;
    if (newspeed < 0.0f) {
        newspeed = 0.0f;
    }
    newspeed /= speed;

    vel[0] *= newspeed;
    vel[1] *= newspeed;
    vel[2] *= newspeed;
}

static void HW_PM_Accelerate(hw_playermove_t *pm, const vec3_t wishdir,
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
    for (int i = 0; i < 3; i++) {
        pm->velocity[i] += accelspeed * wishdir[i];
    }
}

static void HW_PM_AirAccelerate(hw_playermove_t *pm, const vec3_t wishdir,
                                float wishspeed, float accel, float frametime)
{
    if (pm->dead || pm->waterjumptime > 0.0f) {
        return;
    }
    float wishspd = wishspeed;
    if (wishspd > 30.0f) {
        wishspd = 30.0f;
    }
    float currentspeed = DotProduct(pm->velocity, wishdir);
    float addspeed = wishspd - currentspeed;
    if (addspeed <= 0.0f) {
        return;
    }
    float accelspeed = accel * wishspeed * frametime;
    if (accelspeed > addspeed) {
        accelspeed = addspeed;
    }
    for (int i = 0; i < 3; i++) {
        pm->velocity[i] += accelspeed * wishdir[i];
    }
}

static float HW_PM_EffectiveHaste(const hw_playermove_t *pm)
{
    return (pm->hasted > 0.01f) ? pm->hasted : 1.0f;
}

static float HW_ClampAxis(float v, float limit)
{
    if (v > limit) return limit;
    if (v < -limit) return -limit;
    return v;
}

static void HW_PM_WaterMove(hw_playermove_t *pm, const qw_movevars_t *mv,
                            const vec3_t forward, const vec3_t right, float frametime)
{
    float hasted = HW_PM_EffectiveHaste(pm);
    float clamp = mv->maxspeed * hasted;
    float fmove = HW_ClampAxis((float)pm->cmd.forwardmove, clamp);
    float smove = HW_ClampAxis((float)pm->cmd.sidemove, clamp);

    float denom = pm->crouched ? 600.0f : 400.0f;
    fmove = (fmove / denom) * mv->maxspeed;
    smove = (smove / denom) * mv->maxspeed;

    vec3_t wishvel;
    for (int i = 0; i < 3; i++) {
        wishvel[i] = forward[i] * fmove + right[i] * smove;
    }

    if (!pm->cmd.forwardmove && !pm->cmd.sidemove && !pm->cmd.upmove && pm->crouched) {
        wishvel[2] -= 120.0f;
    } else if ((!pm->cmd.forwardmove && !pm->cmd.sidemove && !pm->cmd.upmove) || pm->crouched) {
        wishvel[2] -= 60.0f;
    } else {
        wishvel[2] += (float)pm->cmd.upmove;
    }

    vec3_t wishdir;
    VectorCopy(wishvel, wishdir);
    float wishspeed = VectorNormalize(wishdir);

    if (wishspeed > clamp) {
        VectorScale(wishvel, clamp / wishspeed, wishvel);
        wishspeed = clamp;
    }
    wishspeed *= 0.7f;

    HW_PM_Accelerate(pm, wishdir, wishspeed, mv->wateraccelerate, frametime);

    vec3_t dest, start;
    VectorMA(pm->origin, frametime, pm->velocity, dest);
    VectorCopy(dest, start);
    start[2] += HW_STEPSIZE + 1.0f;
    qw_pmtrace_t trace = HW_PM_PlayerMove(pm, start, dest);
    if (!trace.startsolid && !trace.allsolid) {
        VectorCopy(trace.endpos, pm->origin);
        return;
    }

    HW_PM_FlyMove(pm, frametime);
}

static void HW_PM_AirMove(hw_playermove_t *pm, const qw_movevars_t *mv,
                          vec3_t forward, vec3_t right, float frametime)
{
    float hasted = HW_PM_EffectiveHaste(pm);
    float fmove = 0.0f, smove = 0.0f;
    if (pm->teleport_time <= pm->realtime) {
        fmove = (float)pm->cmd.forwardmove;
        smove = (float)pm->cmd.sidemove;
    }

    float clamp = mv->maxspeed * hasted;
    fmove = HW_ClampAxis(fmove, clamp);
    smove = HW_ClampAxis(smove, clamp);

    fmove = (fmove / 400.0f) * mv->maxspeed;
    smove = (smove / 400.0f) * mv->maxspeed;

    forward[2] = 0.0f;
    right[2]   = 0.0f;
    VectorNormalize(forward);
    VectorNormalize(right);

    vec3_t wishvel;
    wishvel[0] = forward[0] * fmove * hasted + right[0] * smove * hasted;
    wishvel[1] = forward[1] * fmove * hasted + right[1] * smove * hasted;
    wishvel[2] = 0.0f;

    vec3_t wishdir;
    VectorCopy(wishvel, wishdir);
    float wishspeed = VectorNormalize(wishdir);

    if (wishspeed > clamp) {
        VectorScale(wishvel, clamp / wishspeed, wishvel);
        wishspeed = clamp;
    }

    if (pm->onground != -1) {
        pm->velocity[2] = 0.0f;
        HW_PM_Accelerate(pm, wishdir, wishspeed, mv->accelerate, frametime);
        HW_PM_GroundMove(pm, frametime);
    } else {
        HW_PM_AirAccelerate(pm, wishdir, wishspeed, mv->accelerate, frametime);
        HW_PM_FlyMove(pm, frametime);
        float entgrav = (mv->entgravity > 0.0f) ? mv->entgravity : 1.0f;
        pm->velocity[2] -= entgrav * mv->gravity * frametime;
    }
}

static void HW_PM_FlyingMove(hw_playermove_t *pm, const qw_movevars_t *mv,
                             vec3_t forward, vec3_t right, vec3_t up, float frametime)
{
    float hasted = HW_PM_EffectiveHaste(pm);
    float clamp = mv->maxspeed * hasted;
    float fmove = HW_ClampAxis((float)pm->cmd.forwardmove, clamp);
    float smove = HW_ClampAxis((float)pm->cmd.sidemove, clamp);
    float umove = HW_ClampAxis((float)pm->cmd.upmove, clamp);

    fmove = (fmove / 400.0f) * mv->maxspeed;
    smove = (smove / 400.0f) * mv->maxspeed;
    umove = (umove / 400.0f) * mv->maxspeed;

    VectorNormalize(forward);
    VectorNormalize(right);
    VectorNormalize(up);

    vec3_t wishvel;
    for (int i = 0; i < 3; i++) {
        wishvel[i] = forward[i] * fmove + right[i] * smove + up[i] * umove;
    }

    vec3_t wishdir;
    VectorCopy(wishvel, wishdir);
    float wishspeed = VectorNormalize(wishdir);

    HW_PM_Accelerate(pm, wishdir, wishspeed, mv->accelerate, frametime);
    HW_PM_FlyMove(pm, frametime);
}

static void HW_PM_CategorizePosition(hw_playermove_t *pm)
{
    vec3_t point = { pm->origin[0], pm->origin[1], pm->origin[2] - 1.0f };

    if (pm->velocity[2] > 180.0f) {
        pm->onground = -1;
    } else {
        qw_pmtrace_t tr = HW_PM_PlayerMove(pm, pm->origin, point);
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
        if (tr.ent > 0 && pm->numtouch < HW_MAX_PHYSENTS) {
            pm->touchindex[pm->numtouch++] = tr.ent;
        }
    }

    pm->waterlevel = 0;
    pm->watertype = Q1_CONTENTS_EMPTY;

    point[2] = pm->origin[2] + hw_player_mins[2] + 1.0f;
    int cont = HW_PM_PointContents(pm, point);
    if (cont <= Q1_CONTENTS_WATER) {
        pm->watertype = cont;
        pm->waterlevel = 1;
        point[2] += 26.0f;
        cont = HW_PM_PointContents(pm, point);
        if (cont <= Q1_CONTENTS_WATER) {
            pm->waterlevel = 2;
            point[2] += 22.0f;
            cont = HW_PM_PointContents(pm, point);
            if (cont <= Q1_CONTENTS_WATER) {
                pm->waterlevel = 3;
            }
        }
    }
}

static void HW_PM_JumpButton(hw_playermove_t *pm, float frametime)
{
    if (pm->dead) {
        pm->oldbuttons |= HW_BUTTON_JUMP;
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
        if (pm->watertype == Q1_CONTENTS_WATER)      pm->velocity[2] = 100.0f;
        else if (pm->watertype == Q1_CONTENTS_SLIME) pm->velocity[2] = 80.0f;
        else                                         pm->velocity[2] = 50.0f;
        return;
    }
    if (pm->onground == -1) {
        return;
    }
    if (pm->oldbuttons & HW_BUTTON_JUMP) {
        return;
    }

    pm->onground = -1;
    pm->velocity[2] += 270.0f;
    pm->oldbuttons |= HW_BUTTON_JUMP;
}

static void HW_PM_CheckWaterJump(hw_playermove_t *pm, const vec3_t forward)
{
    if (pm->waterjumptime > 0.0f || pm->velocity[2] < -180.0f) {
        return;
    }

    vec3_t flatforward = { forward[0], forward[1], 0.0f };
    VectorNormalize(flatforward);

    vec3_t spot;
    VectorMA(pm->origin, 24.0f, flatforward, spot);
    spot[2] += 32.0f;
    if (HW_PM_PointContents(pm, spot) != Q1_CONTENTS_SOLID) {
        return;
    }
    spot[2] += 24.0f;
    if (HW_PM_PointContents(pm, spot) != Q1_CONTENTS_EMPTY) {
        return;
    }

    VectorScale(forward, 200.0f, pm->velocity);
    pm->velocity[2] = 275.0f;
    pm->waterjumptime = 2.0f;
    pm->oldbuttons |= HW_BUTTON_JUMP;
}

static void HW_PM_NudgePosition(hw_playermove_t *pm)
{
    vec3_t base;
    VectorCopy(pm->origin, base);

    for (int i = 0; i < 3; i++) {
        pm->origin[i] = (float)((int)(pm->origin[i] * 8.0f)) * 0.125f;
    }
    pm->origin[2] += 0.124f;

    if (HW_PM_TestPlayerPosition(pm, pm->origin)) {
        return;
    }

    for (int z = -1; z <= 1; z++) {
        for (int x = -1; x <= 1; x++) {
            for (int y = -1; y <= 1; y++) {
                pm->origin[0] = base[0] + (float)x * 0.125f;
                pm->origin[1] = base[1] + (float)y * 0.125f;
                pm->origin[2] = base[2] + (float)z * 0.125f;
                if (HW_PM_TestPlayerPosition(pm, pm->origin)) {
                    return;
                }
            }
        }
    }
    VectorCopy(base, pm->origin);
}

static void HW_PM_SpectatorMove(hw_playermove_t *pm, const qw_movevars_t *mv,
                                vec3_t forward, vec3_t right, float frametime)
{
    float speed = VectorLength(pm->velocity);
    if (speed < 1.0f) {
        VectorClear(pm->velocity);
    } else {
        float friction = mv->friction * 1.5f;
        float control = (speed < mv->stopspeed) ? mv->stopspeed : speed;
        float drop = control * friction * frametime;
        float newspeed = speed - drop;
        if (newspeed < 0.0f) newspeed = 0.0f;
        VectorScale(pm->velocity, newspeed / speed, pm->velocity);
    }

    VectorNormalize(forward);
    VectorNormalize(right);

    vec3_t wishvel;
    for (int i = 0; i < 3; i++) {
        wishvel[i] = forward[i] * (float)pm->cmd.forwardmove +
                     right[i]   * (float)pm->cmd.sidemove;
    }
    wishvel[2] += (float)pm->cmd.upmove;

    vec3_t wishdir;
    VectorCopy(wishvel, wishdir);
    float wishspeed = VectorNormalize(wishdir);

    if (wishspeed > mv->spectatormaxspeed) {
        VectorScale(wishvel, mv->spectatormaxspeed / wishspeed, wishvel);
        wishspeed = mv->spectatormaxspeed;
    }

    float currentspeed = DotProduct(pm->velocity, wishdir);
    float addspeed = wishspeed - currentspeed;
    if (addspeed > 0.0f) {
        float accelspeed = mv->accelerate * frametime * wishspeed;
        if (accelspeed > addspeed) accelspeed = addspeed;
        for (int i = 0; i < 3; i++) {
            pm->velocity[i] += accelspeed * wishdir[i];
        }
    }

    VectorMA(pm->origin, frametime, pm->velocity, pm->origin);
}

void HW_PlayerMove(hw_playermove_t *pm, const qw_movevars_t *mv)
{
    if (!pm || !mv) {
        return;
    }

    float frametime = (float)pm->cmd.msec * 0.001f;
    pm->numtouch = 0;

    if (pm->movetype == Q1_MOVETYPE_NONE) {
        pm->oldbuttons = 0;
        pm->cmd.buttons = 0;
        return;
    }

    VectorCopy(pm->cmd.angles, pm->angles);

    vec3_t forward, right, up;
    AngleVectors(pm->angles, forward, right, up);

    if (pm->spectator || pm->movetype == Q1_MOVETYPE_NOCLIP) {
        HW_PM_SpectatorMove(pm, mv, forward, right, frametime);
        return;
    }

    HW_PM_NudgePosition(pm);

    HW_PM_CategorizePosition(pm);

    if (pm->waterlevel == 1) {
        HW_PM_CheckWaterJump(pm, forward);
    }

    if (pm->velocity[2] < 0.0f && pm->waterjumptime > 0.0f) {
        pm->waterjumptime = 0.0f;
    }

    if (pm->cmd.buttons & HW_BUTTON_JUMP) {
        HW_PM_JumpButton(pm, frametime);
    } else {
        pm->oldbuttons &= ~HW_BUTTON_JUMP;
    }

    HW_PM_Friction(pm, mv, frametime);

    if (pm->waterlevel >= 2) {
        HW_PM_WaterMove(pm, mv, forward, right, frametime);
    } else if (pm->movetype == Q1_MOVETYPE_FLY) {
        HW_PM_FlyingMove(pm, mv, forward, right, up, frametime);
    } else {
        HW_PM_AirMove(pm, mv, forward, right, frametime);
    }

    HW_PM_CategorizePosition(pm);
}
