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

#include "q1/q1_server.h"
#include "common/math.h"

#include <math.h>
#include <stdlib.h>

#define Q1_STEPSIZE     18.0f
#define Q1_DI_NODIR     -1.0f

bool Q1_SV_CheckBottom(q1_edict_t *ent)
{
    vec3_t mins, maxs, start, stop;
    VectorAdd(ent->v.origin, ent->v.mins, mins);
    VectorAdd(ent->v.origin, ent->v.maxs, maxs);

    // Fast path: all four corners directly above solid ground
    start[2] = mins[2] - 1.0f;
    for (int x = 0; x <= 1; x++) {
        for (int y = 0; y <= 1; y++) {
            start[0] = x ? maxs[0] : mins[0];
            start[1] = y ? maxs[1] : mins[1];
            if (Q1_SV_PointContents(start) != Q1_CONTENTS_SOLID) {
                goto realcheck;
            }
        }
    }
    return true;

realcheck:
    start[2] = mins[2];
    start[0] = stop[0] = (mins[0] + maxs[0]) * 0.5f;
    start[1] = stop[1] = (mins[1] + maxs[1]) * 0.5f;
    stop[2] = start[2] - 2.0f * Q1_STEPSIZE;

    q1_trace_t tr = Q1_SV_Move(start, vec3_origin, vec3_origin, stop, Q1_MOVE_NOMONSTERS, ent);
    if (tr.fraction == 1.0f) {
        return false;
    }
    float mid = tr.endpos[2];
    float bottom = mid;

    for (int x = 0; x <= 1; x++) {
        for (int y = 0; y <= 1; y++) {
            start[0] = stop[0] = x ? maxs[0] : mins[0];
            start[1] = stop[1] = y ? maxs[1] : mins[1];
            tr = Q1_SV_Move(start, vec3_origin, vec3_origin, stop, Q1_MOVE_NOMONSTERS, ent);
            if (tr.fraction != 1.0f && tr.endpos[2] > bottom) {
                bottom = tr.endpos[2];
            }
            if (tr.fraction == 1.0f || mid - tr.endpos[2] > Q1_STEPSIZE) {
                return false;
            }
        }
    }
    return true;
}

bool Q1_SV_movestep(q1_edict_t *ent, const vec3_t move, bool relink)
{
    vec3_t oldorg, neworg, end;
    VectorCopy(ent->v.origin, oldorg);

    // Flying & swimming monsters
    if ((int)ent->v.flags & (Q1_FL_SWIM | Q1_FL_FLY)) {
        for (int i = 0; i < 2; i++) {
            VectorAdd(ent->v.origin, move, neworg);
            q1_edict_t *enemy = Q1_PROG_TO_EDICT(ent->v.enemy);
            if (i == 0 && enemy != Q1_EDICT_NUM(0)) {
                float dz = ent->v.origin[2] - enemy->v.origin[2];
                if (dz > 40.0f) neworg[2] -= 8.0f;
                if (dz < 30.0f) neworg[2] += 8.0f;
            }
            q1_trace_t tr = Q1_SV_Move(ent->v.origin, ent->v.mins, ent->v.maxs,
                                       neworg, Q1_MOVE_NORMAL, ent);
            if (tr.fraction == 1.0f) {
                if (((int)ent->v.flags & Q1_FL_SWIM) &&
                    Q1_SV_PointContents(tr.endpos) == Q1_CONTENTS_EMPTY) {
                    return false;
                }
                VectorCopy(tr.endpos, ent->v.origin);
                if (relink) Q1_SV_LinkEdict(ent, true);
                return true;
            }
            if (enemy == Q1_EDICT_NUM(0)) break;
        }
        return false;
    }

    // Walking monsters: push down from a step height above the destination
    neworg[0] = ent->v.origin[0] + move[0];
    neworg[1] = ent->v.origin[1] + move[1];
    neworg[2] = ent->v.origin[2] + Q1_STEPSIZE;
    VectorCopy(neworg, end);
    end[2] -= Q1_STEPSIZE * 2.0f;

    q1_trace_t tr = Q1_SV_Move(neworg, ent->v.mins, ent->v.maxs, end, Q1_MOVE_NORMAL, ent);
    if (tr.allsolid) {
        return false;
    }
    if (tr.startsolid) {
        neworg[2] -= Q1_STEPSIZE;
        tr = Q1_SV_Move(neworg, ent->v.mins, ent->v.maxs, end, Q1_MOVE_NORMAL, ent);
        if (tr.allsolid || tr.startsolid) {
            return false;
        }
    }

    if (tr.fraction == 1.0f) {
        if ((int)ent->v.flags & Q1_FL_PARTIALGROUND) {
            VectorAdd(ent->v.origin, move, ent->v.origin);
            if (relink) Q1_SV_LinkEdict(ent, true);
            ent->v.flags = (float)((int)ent->v.flags & ~Q1_FL_ONGROUND);
            return true;
        }
        return false;
    }

    VectorCopy(tr.endpos, ent->v.origin);
    if (!Q1_SV_CheckBottom(ent)) {
        if ((int)ent->v.flags & Q1_FL_PARTIALGROUND) {
            if (relink) Q1_SV_LinkEdict(ent, true);
            return true;
        }
        VectorCopy(oldorg, ent->v.origin);
        return false;
    }

    if ((int)ent->v.flags & Q1_FL_PARTIALGROUND) {
        ent->v.flags = (float)((int)ent->v.flags & ~Q1_FL_PARTIALGROUND);
    }
    ent->v.groundentity = Q1_EDICT_TO_PROG(tr.ent ? tr.ent : Q1_EDICT_NUM(0));

    if (relink) {
        Q1_SV_LinkEdict(ent, true);
    }
    return true;
}

static bool Q1_SV_StepDirection(q1_edict_t *ent, float yaw, float dist)
{
    ent->v.ideal_yaw = yaw;
    // Call changeyaw logic
    {
        float current = anglemod(ent->v.angles[1]);
        float move_a = yaw - current;
        if (yaw > current) {
            if (move_a >= 180.0f) move_a -= 360.0f;
        } else {
            if (move_a <= -180.0f) move_a += 360.0f;
        }
        float speed = ent->v.yaw_speed;
        if (move_a > 0.0f) { if (move_a > speed) move_a = speed; }
        else               { if (move_a < -speed) move_a = -speed; }
        ent->v.angles[1] = anglemod(current + move_a);
    }

    float rad = yaw * (M_PIf * 2.0f / 360.0f);
    vec3_t move = { cosf(rad) * dist, sinf(rad) * dist, 0.0f };
    vec3_t oldorigin;
    VectorCopy(ent->v.origin, oldorigin);

    if (Q1_SV_movestep(ent, move, false)) {
        float delta = ent->v.angles[1] - ent->v.ideal_yaw;
        if (delta > 45.0f && delta < 315.0f) {
            VectorCopy(oldorigin, ent->v.origin);
        }
        Q1_SV_LinkEdict(ent, true);
        return true;
    }
    Q1_SV_LinkEdict(ent, true);
    return false;
}

static void Q1_SV_FixCheckBottom(q1_edict_t *ent)
{
    ent->v.flags = (float)((int)ent->v.flags | Q1_FL_PARTIALGROUND);
}

static void Q1_SV_NewChaseDir(q1_edict_t *actor, q1_edict_t *enemy, float dist)
{
    float olddir = anglemod((float)((int)(actor->v.ideal_yaw / 45.0f) * 45));
    float turnaround = anglemod(olddir - 180.0f);

    float deltax = enemy->v.origin[0] - actor->v.origin[0];
    float deltay = enemy->v.origin[1] - actor->v.origin[1];
    float d[3];

    if (deltax > 10.0f)       d[1] = 0.0f;
    else if (deltax < -10.0f) d[1] = 180.0f;
    else                      d[1] = Q1_DI_NODIR;

    if (deltay < -10.0f)      d[2] = 270.0f;
    else if (deltay > 10.0f)  d[2] = 90.0f;
    else                      d[2] = Q1_DI_NODIR;

    // Try direct diagonal
    if (d[1] != Q1_DI_NODIR && d[2] != Q1_DI_NODIR) {
        float tdir;
        if (d[1] == 0.0f) tdir = (d[2] == 90.0f) ? 45.0f : 315.0f;
        else              tdir = (d[2] == 90.0f) ? 135.0f : 215.0f;
        if (tdir != turnaround && Q1_SV_StepDirection(actor, tdir, dist)) {
            return;
        }
    }

    // Try other directions
    if (((Q_rand() & 3) & 1) || fabsf(deltay) > fabsf(deltax)) {
        float tdir = d[1];
        d[1] = d[2];
        d[2] = tdir;
    }

    if (d[1] != Q1_DI_NODIR && d[1] != turnaround && Q1_SV_StepDirection(actor, d[1], dist)) return;
    if (d[2] != Q1_DI_NODIR && d[2] != turnaround && Q1_SV_StepDirection(actor, d[2], dist)) return;
    if (olddir != Q1_DI_NODIR && Q1_SV_StepDirection(actor, olddir, dist)) return;

    if (Q_rand() & 1) {
        for (float tdir = 0.0f; tdir <= 315.0f; tdir += 45.0f) {
            if (tdir != turnaround && Q1_SV_StepDirection(actor, tdir, dist)) return;
        }
    } else {
        for (float tdir = 315.0f; tdir >= 0.0f; tdir -= 45.0f) {
            if (tdir != turnaround && Q1_SV_StepDirection(actor, tdir, dist)) return;
        }
    }

    if (turnaround != Q1_DI_NODIR && Q1_SV_StepDirection(actor, turnaround, dist)) return;

    actor->v.ideal_yaw = olddir;
    if (!Q1_SV_CheckBottom(actor)) {
        Q1_SV_FixCheckBottom(actor);
    }
}

static bool Q1_SV_CloseEnough(const q1_edict_t *ent, const q1_edict_t *goal, float dist)
{
    for (int i = 0; i < 3; i++) {
        if (goal->v.absmin[i] > ent->v.absmax[i] + dist) return false;
        if (goal->v.absmax[i] < ent->v.absmin[i] - dist) return false;
    }
    return true;
}

void Q1_SV_MoveToGoal(void)
{
    q1_edict_t *ent = Q1_PROG_TO_EDICT(q1_pr.global_struct->self);
    q1_edict_t *goal = Q1_PROG_TO_EDICT(ent->v.goalentity);
    float dist = Q1_G_FLOAT(Q1_OFS_PARM0);

    if (!((int)ent->v.flags & (Q1_FL_ONGROUND | Q1_FL_FLY | Q1_FL_SWIM))) {
        Q1_G_FLOAT(Q1_OFS_RETURN) = 0.0f;
        return;
    }

    if (Q1_PROG_TO_EDICT(ent->v.enemy) != Q1_EDICT_NUM(0) &&
        Q1_SV_CloseEnough(ent, goal, dist)) {
        return;
    }

    if ((Q_rand() & 3) == 1 || !Q1_SV_StepDirection(ent, ent->v.ideal_yaw, dist)) {
        Q1_SV_NewChaseDir(ent, goal, dist);
    }
}

bool Q1_SV_WalkMove(q1_edict_t *ent, float yaw, float dist)
{
    if (!((int)ent->v.flags & (Q1_FL_ONGROUND | Q1_FL_FLY | Q1_FL_SWIM))) {
        return false;
    }
    float rad = yaw * (M_PIf * 2.0f / 360.0f);
    vec3_t move = { cosf(rad) * dist, sinf(rad) * dist, 0.0f };
    return Q1_SV_movestep(ent, move, true);
}
