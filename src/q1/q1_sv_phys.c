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
#include "q1/h2_defs.h"
#include "common/common.h"
#include "common/game_profile.h"
#include "common/math.h"
#include "common/zone.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#define Q1_STOP_EPSILON     0.1f
#define Q1_MAX_CLIP_PLANES  5
#define Q1_STEPSIZE         18.0f

static void Q1_SV_CheckVelocity(q1_edict_t *ent)
{
    float maxvel = q1_sv_maxvelocity ? q1_sv_maxvelocity->value : 2000.0f;
    for (int i = 0; i < 3; i++) {
        if (isnan(ent->v.velocity[i])) ent->v.velocity[i] = 0.0f;
        if (isnan(ent->v.origin[i]))   ent->v.origin[i] = 0.0f;
        if (ent->v.velocity[i] > maxvel)  ent->v.velocity[i] = maxvel;
        if (ent->v.velocity[i] < -maxvel) ent->v.velocity[i] = -maxvel;
    }
}

static bool Q1_SV_RunThink(q1_edict_t *ent)
{
    float thinktime = ent->v.nextthink;
    if (thinktime <= 0.0f || thinktime > q1_sv.time + q1_host_frametime) {
        return true;
    }
    if (thinktime < (float)q1_sv.time) {
        thinktime = (float)q1_sv.time;
    }

    ent->v.nextthink = 0.0f;
    if (!ent->v.think) {
        Com_DPrintf("Q1_SV_RunThink: NULL ent->v.think on %s\n",
                    Q1_PR_GetString(ent->v.classname));
        return true;
    }

    q1_pr.global_struct->time = thinktime;
    q1_pr.global_struct->self = Q1_EDICT_TO_PROG(ent);
    q1_pr.global_struct->other = Q1_EDICT_TO_PROG(Q1_EDICT_NUM(0));
    Q1_PR_ExecuteProgram(ent->v.think);
    return !ent->free;
}

static void Q1_SV_Impact(q1_edict_t *e1, q1_edict_t *e2)
{
    int32_t old_self = q1_pr.global_struct->self;
    int32_t old_other = q1_pr.global_struct->other;

    q1_pr.global_struct->time = (float)q1_sv.time;
    if (e1->v.touch && e1->v.solid != Q1_SOLID_NOT) {
        q1_pr.global_struct->self = Q1_EDICT_TO_PROG(e1);
        q1_pr.global_struct->other = Q1_EDICT_TO_PROG(e2);
        Q1_PR_ExecuteProgram(e1->v.touch);
    }
    if (e2->v.touch && e2->v.solid != Q1_SOLID_NOT) {
        q1_pr.global_struct->self = Q1_EDICT_TO_PROG(e2);
        q1_pr.global_struct->other = Q1_EDICT_TO_PROG(e1);
        Q1_PR_ExecuteProgram(e2->v.touch);
    }

    q1_pr.global_struct->self = old_self;
    q1_pr.global_struct->other = old_other;
}

static int Q1_ClipVelocity(const vec3_t in, const vec3_t normal, vec3_t out, float overbounce)
{
    int blocked = 0;
    if (normal[2] > 0.0f) blocked |= 1; // floor
    if (!normal[2])       blocked |= 2; // step

    float backoff = DotProduct(in, normal) * overbounce;
    for (int i = 0; i < 3; i++) {
        float change = normal[i] * backoff;
        out[i] = in[i] - change;
        if (out[i] > -Q1_STOP_EPSILON && out[i] < Q1_STOP_EPSILON) {
            out[i] = 0.0f;
        }
    }
    return blocked;
}

static int Q1_SV_FlyMove(q1_edict_t *ent, float time, q1_trace_t *steptrace)
{
    vec3_t planes[Q1_MAX_CLIP_PLANES];
    vec3_t primal_velocity, original_velocity, new_velocity;
    VectorCopy(ent->v.velocity, original_velocity);
    VectorCopy(ent->v.velocity, primal_velocity);

    int numplanes = 0;
    int blocked = 0;
    float time_left = time;

    for (int bumpcount = 0; bumpcount < 4; bumpcount++) {
        if (!ent->v.velocity[0] && !ent->v.velocity[1] && !ent->v.velocity[2]) {
            break;
        }

        vec3_t end;
        VectorMA(ent->v.origin, time_left, ent->v.velocity, end);

        q1_trace_t tr = Q1_SV_Move(ent->v.origin, ent->v.mins, ent->v.maxs,
                                   end, Q1_MOVE_NORMAL, ent);
        if (tr.allsolid) {
            VectorClear(ent->v.velocity);
            return 3;
        }

        if (tr.fraction > 0.0f) {
            VectorCopy(tr.endpos, ent->v.origin);
            VectorCopy(ent->v.velocity, original_velocity);
            numplanes = 0;
        }

        if (tr.fraction == 1.0f) {
            break;
        }

        if (tr.plane.normal[2] > 0.7f) {
            blocked |= 1; // floor
            if (tr.ent && tr.ent->v.solid == Q1_SOLID_BSP) {
                ent->v.flags = (float)((int)ent->v.flags | Q1_FL_ONGROUND);
                ent->v.groundentity = Q1_EDICT_TO_PROG(tr.ent);
            }
        }
        if (!tr.plane.normal[2]) {
            blocked |= 2; // step
            if (steptrace) {
                *steptrace = tr;
            }
        }

        if (tr.ent) {
            Q1_SV_Impact(ent, tr.ent);
            if (ent->free) break;
        }

        time_left -= time_left * tr.fraction;

        if (numplanes >= Q1_MAX_CLIP_PLANES) {
            VectorClear(ent->v.velocity);
            return 3;
        }

        VectorCopy(tr.plane.normal, planes[numplanes]);
        numplanes++;

        int i, j;
        for (i = 0; i < numplanes; i++) {
            Q1_ClipVelocity(original_velocity, planes[i], new_velocity, 1.0f);
            for (j = 0; j < numplanes; j++) {
                if (j != i && DotProduct(new_velocity, planes[j]) < 0.0f) {
                    break;
                }
            }
            if (j == numplanes) break;
        }

        if (i != numplanes) {
            VectorCopy(new_velocity, ent->v.velocity);
        } else {
            if (numplanes != 2) {
                VectorClear(ent->v.velocity);
                return 7;
            }
            vec3_t dir;
            CrossProduct(planes[0], planes[1], dir);
            float d = DotProduct(dir, ent->v.velocity);
            VectorScale(dir, d, ent->v.velocity);
        }

        if (DotProduct(ent->v.velocity, primal_velocity) <= 0.0f) {
            VectorClear(ent->v.velocity);
            return blocked;
        }
    }

    return blocked;
}

static void Q1_SV_AddGravity(q1_edict_t *ent)
{
    float ent_grav = 1.0f;
    if (q1_pr.ofs_gravity >= 0) {
        q1_eval_t *vg = Q1_GetEdictFieldValue(ent, q1_pr.ofs_gravity);
        if (vg && vg->_float != 0.0f) {
            ent_grav = vg->_float;
        }
    }
    float grav = q1_sv_gravity ? q1_sv_gravity->value : 800.0f;
    ent->v.velocity[2] -= ent_grav * grav * (float)q1_host_frametime;
}

static q1_trace_t Q1_SV_PushEntity(q1_edict_t *ent, const vec3_t push)
{
    vec3_t end;
    VectorAdd(ent->v.origin, push, end);

    int movetype;
    if (ent->v.movetype == Q1_MOVETYPE_FLYMISSILE) {
        movetype = Q1_MOVE_MISSILE;
    } else if (ent->v.solid == Q1_SOLID_TRIGGER || ent->v.solid == Q1_SOLID_NOT) {
        movetype = Q1_MOVE_NOMONSTERS;
    } else {
        movetype = Q1_MOVE_NORMAL;
    }

    q1_trace_t tr = Q1_SV_Move(ent->v.origin, ent->v.mins, ent->v.maxs, end, movetype, ent);
    VectorCopy(tr.endpos, ent->v.origin);
    Q1_SV_LinkEdict(ent, true);

    if (tr.ent) {
        Q1_SV_Impact(ent, tr.ent);
    }
    return tr;
}

static int s_push_depth;

void Q1_SV_ResetPhysicsState(void)
{
    s_push_depth = 0;
}

static void Q1_SV_PushMove(q1_edict_t *pusher, float movetime)
{
    const bool has_vel = (pusher->v.velocity[0] != 0.0f || pusher->v.velocity[1] != 0.0f || pusher->v.velocity[2] != 0.0f);
    const bool has_avel = (pusher->v.avelocity[0] != 0.0f || pusher->v.avelocity[1] != 0.0f || pusher->v.avelocity[2] != 0.0f);

    if (!has_vel && !has_avel) {
        pusher->v.ltime += movetime;
        return;
    }

    vec3_t move, amove, mins, maxs;
    for (int i = 0; i < 3; i++) {
        move[i] = pusher->v.velocity[i] * movetime;
        amove[i] = pusher->v.avelocity[i] * movetime;
    }

    vec3_t pushorig, pushangles;
    VectorCopy(pusher->v.origin, pushorig);
    VectorCopy(pusher->v.angles, pushangles);

    VectorAdd(pusher->v.origin, move, pusher->v.origin);
    VectorAdd(pusher->v.angles, amove, pusher->v.angles);
    pusher->v.ltime += movetime;
    Q1_SV_LinkEdict(pusher, false);

    VectorCopy(pusher->v.absmin, mins);
    VectorCopy(pusher->v.absmax, maxs);

    vec3_t forward, right, up;
    if (has_avel) {
        AngleVectors(amove, forward, right, up);
    }

    // Reusable static scratch buffers eliminate heap traffic on the common non-reentrant
    // push path while falling back to TAG_SERVER heap storage if blocked() recurses.
    static q1_edict_t *s_moved_edict[Q1_MAX_EDICTS];
    static vec3_t      s_moved_from[Q1_MAX_EDICTS];
    static vec3_t      s_moved_angles[Q1_MAX_EDICTS];
    int max_moved = q1_sv.num_edicts < Q1_MAX_EDICTS ? q1_sv.num_edicts : Q1_MAX_EDICTS;
    bool heap_scratch = (s_push_depth > 0);
    s_push_depth++;
    q1_edict_t **moved_edict = heap_scratch
        ? Z_TagMalloc((size_t)max(max_moved, 1) * sizeof(*moved_edict), TAG_SERVER)
        : s_moved_edict;
    vec3_t *moved_from = heap_scratch
        ? Z_TagMalloc((size_t)max(max_moved, 1) * sizeof(*moved_from), TAG_SERVER)
        : s_moved_from;
    vec3_t *moved_angles = heap_scratch
        ? Z_TagMalloc((size_t)max(max_moved, 1) * sizeof(*moved_angles), TAG_SERVER)
        : s_moved_angles;
    int num_moved = 0;
    const int32_t pusher_prog = Q1_EDICT_TO_PROG(pusher);

    for (int e = 1; e < q1_sv.num_edicts; e++) {
        q1_edict_t *check = Q1_EDICT_NUM(e);
        if (check->free) continue;
        if (check->v.movetype == Q1_MOVETYPE_PUSH ||
            check->v.movetype == Q1_MOVETYPE_NONE ||
            check->v.movetype == Q1_MOVETYPE_NOCLIP) {
            continue;
        }

        // Only move entities standing on the pusher or inside its swept bbox
        if (!(((int)check->v.flags & Q1_FL_ONGROUND) &&
              check->v.groundentity == pusher_prog)) {
            if (check->v.absmin[0] >= maxs[0] || check->v.absmin[1] >= maxs[1] ||
                check->v.absmin[2] >= maxs[2] || check->v.absmax[0] <= mins[0] ||
                check->v.absmax[1] <= mins[1] || check->v.absmax[2] <= mins[2]) {
                continue;
            }
            if (!Q1_SV_TestEntityPosition(check)) {
                continue;
            }
        }

        if (check->v.movetype != Q1_MOVETYPE_WALK) {
            check->v.flags = (float)((int)check->v.flags & ~Q1_FL_ONGROUND);
        }

        vec3_t entorig, entangles;
        VectorCopy(check->v.origin, entorig);
        VectorCopy(check->v.angles, entangles);
        if (num_moved < max_moved) {
            VectorCopy(check->v.origin, moved_from[num_moved]);
            VectorCopy(check->v.angles, moved_angles[num_moved]);
            moved_edict[num_moved++] = check;
        }

        vec3_t delta;
        VectorCopy(move, delta);
        if (has_avel) {
            vec3_t rel, rotated;
            VectorSubtract(check->v.origin, pushorig, rel);
            for (int k = 0; k < 3; k++) {
                rotated[k] = rel[0] * forward[k] - rel[1] * right[k] + rel[2] * up[k];
                delta[k] += rotated[k] - rel[k];
            }
            check->v.angles[YAW] += amove[YAW];
        }

        // Temporarily make pusher non-solid so pushed entity can slide cleanly
        float saved_solid = pusher->v.solid;
        pusher->v.solid = Q1_SOLID_NOT;
        Q1_SV_PushEntity(check, delta);
        pusher->v.solid = saved_solid;

        q1_edict_t *block = Q1_SV_TestEntityPosition(check);
        if (block) {
            if (check->v.mins[0] == check->v.maxs[0]) continue;
            if (check->v.solid == Q1_SOLID_NOT || check->v.solid == Q1_SOLID_TRIGGER) {
                check->v.mins[0] = check->v.mins[1] = 0.0f;
                VectorCopy(check->v.mins, check->v.maxs);
                Q1_SV_LinkEdict(check, false);
                continue;
            }

            VectorCopy(entorig, check->v.origin);
            VectorCopy(entangles, check->v.angles);
            Q1_SV_LinkEdict(check, true);

            VectorCopy(pushorig, pusher->v.origin);
            VectorCopy(pushangles, pusher->v.angles);
            Q1_SV_LinkEdict(pusher, false);
            pusher->v.ltime -= movetime;

            if (pusher->v.blocked) {
                q1_pr.global_struct->self = pusher_prog;
                q1_pr.global_struct->other = Q1_EDICT_TO_PROG(check);
                Q1_PR_ExecuteProgram(pusher->v.blocked);
            }

            for (int i = 0; i < num_moved; i++) {
                if (moved_edict[i]->free)
                    continue;
                VectorCopy(moved_from[i], moved_edict[i]->v.origin);
                VectorCopy(moved_angles[i], moved_edict[i]->v.angles);
                Q1_SV_LinkEdict(moved_edict[i], false);
            }
            if (heap_scratch) {
                Z_Free(moved_edict);
                Z_Free(moved_from);
                Z_Free(moved_angles);
            }
            s_push_depth--;
            return;
        }
    }
    if (heap_scratch) {
        Z_Free(moved_edict);
        Z_Free(moved_from);
        Z_Free(moved_angles);
    }
    s_push_depth--;
}

static void Q1_SV_Physics_Pusher(q1_edict_t *ent)
{
    float oldltime = ent->v.ltime;
    float thinktime = ent->v.nextthink;
    float movetime;

    if (thinktime < ent->v.ltime + (float)q1_host_frametime) {
        movetime = thinktime - ent->v.ltime;
        if (movetime < 0.0f) movetime = 0.0f;
    } else {
        movetime = (float)q1_host_frametime;
    }

    if (movetime > 0.0f) {
        Q1_SV_PushMove(ent, movetime);
    }

    if (thinktime > oldltime && thinktime <= ent->v.ltime) {
        ent->v.nextthink = 0.0f;
        q1_pr.global_struct->time = (float)q1_sv.time;
        q1_pr.global_struct->self = Q1_EDICT_TO_PROG(ent);
        q1_pr.global_struct->other = Q1_EDICT_TO_PROG(Q1_EDICT_NUM(0));
        if (ent->v.think) {
            Q1_PR_ExecuteProgram(ent->v.think);
        }
    }
}

static void Q1_SV_CheckStuck(q1_edict_t *ent)
{
    if (!Q1_SV_TestEntityPosition(ent)) {
        VectorCopy(ent->v.origin, ent->v.oldorigin);
        return;
    }

    vec3_t org;
    VectorCopy(ent->v.origin, org);
    VectorCopy(ent->v.oldorigin, ent->v.origin);
    if (!Q1_SV_TestEntityPosition(ent)) {
        Q1_SV_LinkEdict(ent, true);
        return;
    }

    for (int z = 0; z < 18; z++) {
        for (int i = -1; i <= 1; i++) {
            for (int j = -1; j <= 1; j++) {
                ent->v.origin[0] = org[0] + (float)i;
                ent->v.origin[1] = org[1] + (float)j;
                ent->v.origin[2] = org[2] + (float)z;
                if (!Q1_SV_TestEntityPosition(ent)) {
                    Q1_SV_LinkEdict(ent, true);
                    return;
                }
            }
        }
    }

    VectorCopy(org, ent->v.origin);
}

static bool Q1_SV_CheckWater(q1_edict_t *ent)
{
    vec3_t point = {
        ent->v.origin[0],
        ent->v.origin[1],
        ent->v.origin[2] + ent->v.mins[2] + 1.0f
    };

    ent->v.waterlevel = 0.0f;
    ent->v.watertype = (float)Q1_CONTENTS_EMPTY;

    int cont = Q1_SV_PointContents(point);
    if (cont <= Q1_CONTENTS_WATER) {
        ent->v.watertype = (float)cont;
        ent->v.waterlevel = 1.0f;
        point[2] = ent->v.origin[2] + (ent->v.mins[2] + ent->v.maxs[2]) * 0.5f;
        cont = Q1_SV_PointContents(point);
        if (cont <= Q1_CONTENTS_WATER) {
            ent->v.waterlevel = 2.0f;
            point[2] = ent->v.origin[2] + ent->v.view_ofs[2];
            cont = Q1_SV_PointContents(point);
            if (cont <= Q1_CONTENTS_WATER) {
                ent->v.waterlevel = 3.0f;
            }
        }
    }
    return ent->v.waterlevel > 1.0f;
}

static void Q1_SV_WallFriction(q1_edict_t *ent, const q1_trace_t *trace)
{
    vec3_t forward, right, up;
    AngleVectors(ent->v.v_angle, forward, right, up);
    float d = DotProduct(trace->plane.normal, forward);
    d += 0.5f;
    if (d >= 0.0f) return;

    float i = DotProduct(trace->plane.normal, ent->v.velocity);
    vec3_t into, side;
    VectorScale(trace->plane.normal, i, into);
    VectorSubtract(ent->v.velocity, into, side);

    ent->v.velocity[0] = side[0] * (1.0f + d);
    ent->v.velocity[1] = side[1] * (1.0f + d);
}

static int Q1_SV_TryUnstick(q1_edict_t *ent, const vec3_t oldvel)
{
    static const float offsets[8][2] = {
        {  2.0f,  0.0f }, {  0.0f,  2.0f }, { -2.0f,  0.0f }, {  0.0f, -2.0f },
        {  2.0f,  2.0f }, { -2.0f,  2.0f }, {  2.0f, -2.0f }, { -2.0f, -2.0f },
    };

    vec3_t oldorg;
    VectorCopy(ent->v.origin, oldorg);

    for (int i = 0; i < 8; i++) {
        vec3_t dir = { offsets[i][0], offsets[i][1], 0.0f };
        Q1_SV_PushEntity(ent, dir);
        ent->v.velocity[0] = oldvel[0];
        ent->v.velocity[1] = oldvel[1];
        ent->v.velocity[2] = 0.0f;

        q1_trace_t steptrace;
        memset(&steptrace, 0, sizeof(steptrace));
        int clip = Q1_SV_FlyMove(ent, (float)q1_host_frametime, &steptrace);
        if (fabsf(oldorg[0] - ent->v.origin[0]) > 0.03125f ||
            fabsf(oldorg[1] - ent->v.origin[1]) > 0.03125f) {
            return clip;
        }
        VectorCopy(oldorg, ent->v.origin);
    }

    VectorClear(ent->v.velocity);
    return 7;
}

static void Q1_SV_WalkMovePlayer(q1_edict_t *ent)
{
    int oldonground = (int)ent->v.flags & Q1_FL_ONGROUND;
    ent->v.flags = (float)((int)ent->v.flags & ~Q1_FL_ONGROUND);

    vec3_t oldorg, oldvel;
    VectorCopy(ent->v.origin, oldorg);
    VectorCopy(ent->v.velocity, oldvel);

    q1_trace_t nostep_trace;
    memset(&nostep_trace, 0, sizeof(nostep_trace));
    int clip = Q1_SV_FlyMove(ent, (float)q1_host_frametime, &nostep_trace);

    if (!(clip & 2)) {
        return; // didn't hit a step
    }
    if (!oldonground && ent->v.waterlevel == 0.0f) {
        return; // don't stair-step while airborne
    }
    if (ent->v.movetype != Q1_MOVETYPE_WALK) {
        return;
    }
    if (q1_sv_nostep && q1_sv_nostep->value) {
        return;
    }
    if ((int)ent->v.flags & Q1_FL_WATERJUMP) {
        return;
    }

    vec3_t nosteporg, nostepvel;
    VectorCopy(ent->v.origin, nosteporg);
    VectorCopy(ent->v.velocity, nostepvel);
    float nostep_flags = ent->v.flags;
    int32_t nostep_ground = ent->v.groundentity;
    int nostep_clip = clip;

    // Try stepping up Q1_STEPSIZE and moving forward again
    VectorCopy(oldorg, ent->v.origin);
    vec3_t upmove = { 0.0f, 0.0f, Q1_STEPSIZE };
    vec3_t downmove = { 0.0f, 0.0f, -Q1_STEPSIZE + oldvel[2] * (float)q1_host_frametime };

    Q1_SV_PushEntity(ent, upmove);
    ent->v.velocity[0] = oldvel[0];
    ent->v.velocity[1] = oldvel[1];
    ent->v.velocity[2] = 0.0f;

    q1_trace_t steptrace;
    memset(&steptrace, 0, sizeof(steptrace));
    clip = Q1_SV_FlyMove(ent, (float)q1_host_frametime, &steptrace);

    float nostep_dx = nosteporg[0] - oldorg[0];
    float nostep_dy = nosteporg[1] - oldorg[1];
    float nostep_d2 = nostep_dx * nostep_dx + nostep_dy * nostep_dy;

    if (clip &&
        fabsf(oldorg[1] - ent->v.origin[1]) < 0.03125f &&
        fabsf(oldorg[0] - ent->v.origin[0]) < 0.03125f &&
        nostep_d2 < (0.03125f * 0.03125f)) {
        // Blocked both normally and on step up: nudge free of clip hull seam
        clip = Q1_SV_TryUnstick(ent, oldvel);
    }

    float step_dx = ent->v.origin[0] - oldorg[0];
    float step_dy = ent->v.origin[1] - oldorg[1];
    float step_d2 = step_dx * step_dx + step_dy * step_dy;

    q1_trace_t downtrace = Q1_SV_PushEntity(ent, downmove);
    if (downtrace.plane.normal[2] > 0.7f && step_d2 + 1e-4f >= nostep_d2) {
        if (downtrace.ent && downtrace.ent->v.solid == Q1_SOLID_BSP) {
            ent->v.flags = (float)((int)ent->v.flags | Q1_FL_ONGROUND);
            ent->v.groundentity = Q1_EDICT_TO_PROG(downtrace.ent);
        }
        if ((clip & 2) && steptrace.plane.normal[2] == 0.0f) {
            Q1_SV_WallFriction(ent, &steptrace);
        }
    } else {
        // Not a valid step top or step-up lost progress (e.g. doorway lintel): restore original move
        VectorCopy(nosteporg, ent->v.origin);
        VectorCopy(nostepvel, ent->v.velocity);
        ent->v.flags = nostep_flags;
        ent->v.groundentity = nostep_ground;
        if ((nostep_clip & 2) && nostep_trace.plane.normal[2] == 0.0f) {
            Q1_SV_WallFriction(ent, &nostep_trace);
        }
    }
}

static void Q1_SV_CheckWaterTransition(q1_edict_t *ent)
{
    int cont = Q1_SV_PointContents(ent->v.origin);
    if (!ent->v.watertype) {
        ent->v.watertype = (float)cont;
        ent->v.waterlevel = 1.0f;
        return;
    }
    if (cont <= Q1_CONTENTS_WATER) {
        if (ent->v.watertype == Q1_CONTENTS_EMPTY) {
            Q1_SV_StartSound(ent, 0, "misc/h2ohit1.wav", 255, 1.0f);
        }
        ent->v.watertype = (float)cont;
        ent->v.waterlevel = 1.0f;
    } else {
        if (ent->v.watertype != Q1_CONTENTS_EMPTY) {
            Q1_SV_StartSound(ent, 0, "misc/h2ohit1.wav", 255, 1.0f);
        }
        ent->v.watertype = (float)Q1_CONTENTS_EMPTY;
        ent->v.waterlevel = (float)cont;
    }
}

static bool Q1_SV_ValidateTossGround(q1_edict_t *ent)
{
    if (ent->v.velocity[2] > 0.0f) {
        ent->v.flags = (float)((int)ent->v.flags & ~Q1_FL_ONGROUND);
        ent->v.groundentity = 0;
        return false;
    }

    if (ent->v.groundentity <= 0) {
        return true; /* resting on worldspawn (edict 0) */
    }

    if (q1_pr.edict_size <= 0) {
        ent->v.flags = (float)((int)ent->v.flags & ~Q1_FL_ONGROUND);
        ent->v.groundentity = 0;
        return false;
    }

    int ground_num = ent->v.groundentity / q1_pr.edict_size;
    if (ground_num <= 0 || ground_num >= q1_sv.num_edicts) {
        ent->v.flags = (float)((int)ent->v.flags & ~Q1_FL_ONGROUND);
        ent->v.groundentity = 0;
        return false;
    }

    q1_edict_t *ground = Q1_EDICT_NUM(ground_num);
    if (ground->free ||
        ground->v.solid == Q1_SOLID_NOT ||
        ground->v.solid == Q1_SOLID_TRIGGER) {
        ent->v.flags = (float)((int)ent->v.flags & ~Q1_FL_ONGROUND);
        ent->v.groundentity = 0;
        return false;
    }

    /* Non-world support may have moved/slid/teleported away (e.g. func_door or
     * setorigin); verify solid support still exists immediately below. */
    vec3_t down;
    VectorCopy(ent->v.origin, down);
    down[2] -= 1.0f;
    int movetype = (ent->v.solid == Q1_SOLID_TRIGGER || ent->v.solid == Q1_SOLID_NOT)
                       ? Q1_MOVE_NOMONSTERS
                       : Q1_MOVE_NORMAL;
    q1_trace_t tr = Q1_SV_Move(ent->v.origin, ent->v.mins, ent->v.maxs, down, movetype, ent);
    if (tr.fraction == 1.0f && !tr.startsolid) {
        ent->v.flags = (float)((int)ent->v.flags & ~Q1_FL_ONGROUND);
        ent->v.groundentity = 0;
        return false;
    }

    return true;
}

static void Q1_SV_Physics_Toss(q1_edict_t *ent)
{
    if (!Q1_SV_RunThink(ent)) return;
    Q1_SV_CheckVelocity(ent);
    if ((int)ent->v.flags & Q1_FL_ONGROUND) {
        if (Q1_SV_ValidateTossGround(ent)) {
            return;
        }
    }
    if (ent->v.movetype != Q1_MOVETYPE_FLY &&
        ent->v.movetype != Q1_MOVETYPE_FLYMISSILE &&
        ent->v.movetype != H2_MOVETYPE_BOUNCEMISSILE) {
        Q1_SV_AddGravity(ent);
    }

    VectorMA(ent->v.angles, (float)q1_host_frametime, ent->v.avelocity, ent->v.angles);

    vec3_t move;
    VectorScale(ent->v.velocity, (float)q1_host_frametime, move);
    q1_trace_t tr = Q1_SV_PushEntity(ent, move);

    if (tr.fraction == 1.0f || ent->free) {
        Q1_SV_CheckWaterTransition(ent);
        return;
    }

    float backoff = (ent->v.movetype == H2_MOVETYPE_BOUNCEMISSILE) ? 2.0f
                    : (ent->v.movetype == Q1_MOVETYPE_BOUNCE) ? 1.5f : 1.0f;
    Q1_ClipVelocity(ent->v.velocity, tr.plane.normal, ent->v.velocity, backoff);

    if (tr.plane.normal[2] > 0.7f && ent->v.movetype != H2_MOVETYPE_BOUNCEMISSILE) {
        if (ent->v.velocity[2] < 60.0f || ent->v.movetype != Q1_MOVETYPE_BOUNCE) {
            ent->v.flags = (float)((int)ent->v.flags | Q1_FL_ONGROUND);
            ent->v.groundentity = Q1_EDICT_TO_PROG(tr.ent ? tr.ent : Q1_EDICT_NUM(0));
            VectorClear(ent->v.velocity);
            VectorClear(ent->v.avelocity);
        }
    }

    Q1_SV_CheckWaterTransition(ent);
}

static void H2_SV_PropagateMovechain(q1_edict_t *ent, const vec3_t old_org, const vec3_t old_ang)
{
    if (!q1_pr.is_hexen2 || q1_pr.h2_f.movechain < 0) return;
    int32_t chain_prog = H2_E_GetInt(ent, q1_pr.h2_f.movechain);
    if (!chain_prog) return;

    vec3_t dorg, dang;
    VectorSubtract(ent->v.origin, old_org, dorg);
    VectorSubtract(ent->v.angles, old_ang, dang);
    if (VectorEmpty(dorg) && VectorEmpty(dang)) return;

    int depth = 0;
    while (chain_prog && depth++ < 32) {
        q1_edict_t *child = Q1_PROG_TO_EDICT(chain_prog);
        if (!child || child->free || child == ent) break;
        VectorAdd(child->v.origin, dorg, child->v.origin);
        if ((int)child->v.flags & (int)H2_FL_MOVECHAIN_ANGLE) {
            VectorAdd(child->v.angles, dang, child->v.angles);
        }
        Q1_SV_LinkEdict(child, false);
        if (q1_pr.h2_f.chainmoved >= 0) {
            q1_func_t fn = (q1_func_t)H2_E_GetInt(child, q1_pr.h2_f.chainmoved);
            if (fn > 0 && fn < q1_pr.progs->numfunctions) {
                int32_t old_self = q1_pr.global_struct->self;
                int32_t old_other = q1_pr.global_struct->other;
                q1_pr.global_struct->self = Q1_EDICT_TO_PROG(child);
                q1_pr.global_struct->other = Q1_EDICT_TO_PROG(ent);
                Q1_PR_ExecuteProgram(fn);
                q1_pr.global_struct->self = old_self;
                q1_pr.global_struct->other = old_other;
            }
        }
        chain_prog = H2_E_GetInt(child, q1_pr.h2_f.movechain);
    }
}

static void H2_SV_Physics_Follow(q1_edict_t *ent)
{
    if (!Q1_SV_RunThink(ent)) return;
    if (ent->v.aiment) {
        q1_edict_t *target = Q1_PROG_TO_EDICT(ent->v.aiment);
        if (target && !target->free) {
            VectorAdd(target->v.origin, ent->v.view_ofs, ent->v.origin);
            VectorCopy(target->v.angles, ent->v.angles);
            Q1_SV_LinkEdict(ent, false);
        }
    }
}

static void H2_SV_Physics_PushPull(q1_edict_t *ent)
{
    if (!Q1_SV_RunThink(ent)) return;
    Q1_SV_CheckVelocity(ent);
    if (!((int)ent->v.flags & Q1_FL_ONGROUND)) {
        Q1_SV_AddGravity(ent);
    }
    vec3_t move;
    VectorScale(ent->v.velocity, (float)q1_host_frametime, move);
    q1_trace_t tr = Q1_SV_PushEntity(ent, move);
    if (tr.fraction < 1.0f) {
        Q1_ClipVelocity(ent->v.velocity, tr.plane.normal, ent->v.velocity, 1.0f);
        if (tr.plane.normal[2] > 0.7f) {
            ent->v.flags = (float)((int)ent->v.flags | Q1_FL_ONGROUND);
            ent->v.groundentity = Q1_EDICT_TO_PROG(tr.ent ? tr.ent : Q1_EDICT_NUM(0));
        }
    }
    float fric = H2_E_GetFloat(ent, q1_pr.h2_f.friction, 1.0f);
    if (fric <= 0.0f) fric = 1.0f;
    float damp = 1.0f - (float)q1_host_frametime * 4.0f * fric;
    if (damp < 0.0f) damp = 0.0f;
    ent->v.velocity[0] *= damp;
    ent->v.velocity[1] *= damp;
    Q1_SV_CheckWaterTransition(ent);
}

static void H2_SV_Physics_Swim(q1_edict_t *ent)
{
    if (!Q1_SV_RunThink(ent)) return;
    Q1_SV_CheckVelocity(ent);
    vec3_t old_org;
    VectorCopy(ent->v.origin, old_org);
    vec3_t move;
    VectorScale(ent->v.velocity, (float)q1_host_frametime, move);
    Q1_SV_PushEntity(ent, move);
    if (Q1_SV_PointContents(ent->v.origin) > Q1_CONTENTS_WATER) {
        VectorCopy(old_org, ent->v.origin);
        ent->v.velocity[2] = 0.0f;
        Q1_SV_LinkEdict(ent, false);
    }
    Q1_SV_CheckWaterTransition(ent);
}

static void Q1_SV_Physics_Step(q1_edict_t *ent)
{
    bool hitsound = false;

    if (!((int)ent->v.flags & (Q1_FL_ONGROUND | Q1_FL_FLY | Q1_FL_SWIM))) {
        float grav = q1_sv_gravity ? q1_sv_gravity->value : 800.0f;
        if (ent->v.velocity[2] < grav * -0.1f) {
            hitsound = true;
        }
        Q1_SV_AddGravity(ent);
        Q1_SV_CheckVelocity(ent);
        Q1_SV_FlyMove(ent, (float)q1_host_frametime, NULL);
        Q1_SV_LinkEdict(ent, true);

        if (((int)ent->v.flags & Q1_FL_ONGROUND) && hitsound) {
            Q1_SV_StartSound(ent, 0, "demon/dland2.wav", 255, 1.0f);
        }
    }

    Q1_SV_RunThink(ent);
    Q1_SV_CheckWaterTransition(ent);
}

static void Q1_SV_Physics_Noclip(q1_edict_t *ent)
{
    if (!Q1_SV_RunThink(ent)) return;
    VectorMA(ent->v.angles, (float)q1_host_frametime, ent->v.avelocity, ent->v.angles);
    VectorMA(ent->v.origin, (float)q1_host_frametime, ent->v.velocity, ent->v.origin);
    Q1_SV_LinkEdict(ent, false);
}

/* =========================================================================
 * Player movement (SV_ClientThink)
 * ========================================================================= */

static vec3_t q1_p_forward, q1_p_right, q1_p_up;

static void Q1_SV_DropPunchAngle(void)
{
    float len = VectorNormalize(q1_sv_player->v.punchangle);
    len -= 10.0f * (float)q1_host_frametime;
    if (len < 0.0f) len = 0.0f;
    VectorScale(q1_sv_player->v.punchangle, len, q1_sv_player->v.punchangle);
}

void Q1_SV_UserFriction(void)
{
    float *vel = q1_sv_player->v.velocity;
    float speed = sqrtf(vel[0] * vel[0] + vel[1] * vel[1]);
    if (speed == 0.0f) return;

    // Edge friction check
    vec3_t start, stop;
    start[0] = stop[0] = q1_sv_player->v.origin[0] + vel[0] / speed * 16.0f;
    start[1] = stop[1] = q1_sv_player->v.origin[1] + vel[1] / speed * 16.0f;
    start[2] = q1_sv_player->v.origin[2] + q1_sv_player->v.mins[2];
    stop[2]  = start[2] - 34.0f;

    q1_trace_t tr = Q1_SV_Move(start, vec3_origin, vec3_origin, stop, Q1_MOVE_NOMONSTERS, q1_sv_player);
    float friction = q1_sv_friction ? q1_sv_friction->value : 4.0f;
    if (tr.fraction == 1.0f) {
        friction *= (q1_sv_edgefriction ? q1_sv_edgefriction->value : 2.0f);
    }

    float stopspeed = q1_sv_stopspeed ? q1_sv_stopspeed->value : 100.0f;
    float control = (speed < stopspeed) ? stopspeed : speed;
    float newspeed = speed - (float)q1_host_frametime * control * friction;
    if (newspeed < 0.0f) newspeed = 0.0f;
    newspeed /= speed;

    vel[0] *= newspeed;
    vel[1] *= newspeed;
    vel[2] *= newspeed;
}

static void Q1_SV_Accelerate(float wishspeed, const vec3_t wishdir)
{
    float accel = q1_sv_accelerate ? q1_sv_accelerate->value : 10.0f;
    float currentspeed = DotProduct(q1_sv_player->v.velocity, wishdir);
    float addspeed = wishspeed - currentspeed;
    if (addspeed <= 0.0f) return;
    float accelspeed = accel * (float)q1_host_frametime * wishspeed;
    if (accelspeed > addspeed) accelspeed = addspeed;
    for (int i = 0; i < 3; i++) {
        q1_sv_player->v.velocity[i] += accelspeed * wishdir[i];
    }
}

static void Q1_SV_AirAccelerate(float wishspeed, const vec3_t wishveloc)
{
    vec3_t wishdir;
    VectorCopy(wishveloc, wishdir);
    float wishspd = VectorNormalize(wishdir);
    if (wishspd > 30.0f) wishspd = 30.0f;

    float accel = q1_sv_accelerate ? q1_sv_accelerate->value : 10.0f;
    float currentspeed = DotProduct(q1_sv_player->v.velocity, wishdir);
    float addspeed = wishspd - currentspeed;
    if (addspeed <= 0.0f) return;

    float accelspeed = accel * wishspeed * (float)q1_host_frametime;
    if (accelspeed > addspeed) accelspeed = addspeed;
    for (int i = 0; i < 3; i++) {
        q1_sv_player->v.velocity[i] += accelspeed * wishdir[i];
    }
}

static void Q1_SV_WaterMove(void)
{
    AngleVectors(q1_sv_player->v.v_angle, q1_p_forward, q1_p_right, q1_p_up);

    const q1_usercmd_t *cmd = &q1_host_client->cmd;
    vec3_t wishvel;
    for (int i = 0; i < 3; i++) {
        wishvel[i] = q1_p_forward[i] * cmd->forwardmove + q1_p_right[i] * cmd->sidemove;
    }
    if (!cmd->forwardmove && !cmd->sidemove && !cmd->upmove) {
        wishvel[2] -= 60.0f; // drift toward bottom
    } else {
        wishvel[2] += cmd->upmove;
    }

    float maxspeed = q1_sv_maxspeed ? q1_sv_maxspeed->value : 320.0f;
    float wishspeed = VectorLength(wishvel);
    if (wishspeed > maxspeed) {
        VectorScale(wishvel, maxspeed / wishspeed, wishvel);
        wishspeed = maxspeed;
    }
    wishspeed *= 0.7f;

    float speed = VectorLength(q1_sv_player->v.velocity);
    float friction = q1_sv_friction ? q1_sv_friction->value : 4.0f;
    float newspeed = 0.0f;
    if (speed > 0.0f) {
        newspeed = speed - (float)q1_host_frametime * speed * friction;
        if (newspeed < 0.0f) newspeed = 0.0f;
        VectorScale(q1_sv_player->v.velocity, newspeed / speed, q1_sv_player->v.velocity);
    }

    if (wishspeed == 0.0f) return;

    float addspeed = wishspeed - newspeed;
    if (addspeed <= 0.0f) return;

    VectorNormalize(wishvel);
    float accel = q1_sv_accelerate ? q1_sv_accelerate->value : 10.0f;
    float accelspeed = accel * wishspeed * (float)q1_host_frametime;
    if (accelspeed > addspeed) accelspeed = addspeed;
    for (int i = 0; i < 3; i++) {
        q1_sv_player->v.velocity[i] += accelspeed * wishvel[i];
    }
}

static void Q1_SV_WaterJump(void)
{
    if (q1_sv.time > q1_sv_player->v.teleport_time || !q1_sv_player->v.waterlevel) {
        q1_sv_player->v.flags = (float)((int)q1_sv_player->v.flags & ~Q1_FL_WATERJUMP);
        q1_sv_player->v.teleport_time = 0.0f;
    }
    q1_sv_player->v.velocity[0] = q1_sv_player->v.movedir[0];
    q1_sv_player->v.velocity[1] = q1_sv_player->v.movedir[1];
}

static void Q1_SV_AirMove(void)
{
    const q1_usercmd_t *cmd = &q1_host_client->cmd;
    float fmove = cmd->forwardmove;
    float smove = cmd->sidemove;
    bool onground = ((int)q1_sv_player->v.flags & Q1_FL_ONGROUND) != 0;

    if (q1_sv.time < q1_sv_player->v.teleport_time && fmove < 0.0f) {
        fmove = 0.0f;
    }

    vec3_t wishvel;
    for (int i = 0; i < 3; i++) {
        wishvel[i] = q1_p_forward[i] * fmove + q1_p_right[i] * smove;
    }
    if (q1_sv_player->v.movetype != Q1_MOVETYPE_WALK) {
        wishvel[2] = cmd->upmove;
    } else {
        wishvel[2] = 0.0f;
    }

    vec3_t wishdir;
    VectorCopy(wishvel, wishdir);
    float wishspeed = VectorNormalize(wishdir);
    float maxspeed = q1_sv_maxspeed ? q1_sv_maxspeed->value : 320.0f;
    if (wishspeed > maxspeed) {
        VectorScale(wishvel, maxspeed / wishspeed, wishvel);
        wishspeed = maxspeed;
    }

    if (q1_sv_player->v.movetype == Q1_MOVETYPE_NOCLIP) {
        VectorCopy(wishvel, q1_sv_player->v.velocity);
    } else if (onground) {
        Q1_SV_UserFriction();
        Q1_SV_Accelerate(wishspeed, wishdir);
    } else {
        Q1_SV_AirAccelerate(wishspeed, wishvel);
    }
}

void Q1_SV_ClientThink(void)
{
    if (q1_sv_player->v.movetype == Q1_MOVETYPE_NONE) {
        return;
    }

    Q1_SV_DropPunchAngle();

    if (q1_sv_player->v.health <= 0.0f) {
        return;
    }

    vec3_t v_angle;
    VectorAdd(q1_sv_player->v.v_angle, q1_sv_player->v.punchangle, v_angle);
    q1_sv_player->v.angles[2] = 0.0f;
    if (!q1_sv_player->v.fixangle) {
        q1_sv_player->v.angles[0] = -v_angle[0] / 3.0f;
        q1_sv_player->v.angles[1] = v_angle[1];
    }

    if ((int)q1_sv_player->v.flags & Q1_FL_WATERJUMP) {
        Q1_SV_WaterJump();
        return;
    }

    if (q1_sv_player->v.waterlevel >= 2.0f &&
        q1_sv_player->v.movetype != Q1_MOVETYPE_NOCLIP) {
        Q1_SV_WaterMove();
        return;
    }

    vec3_t flat_angles = { 0.0f, q1_sv_player->v.v_angle[1], 0.0f };
    AngleVectors(flat_angles, q1_p_forward, q1_p_right, q1_p_up);
    Q1_SV_AirMove();
}

static void Q1_SV_Physics_Client(q1_edict_t *ent, int num)
{
    if (!q1_svs.clients[num - 1].active) {
        return;
    }

    q1_host_client = &q1_svs.clients[num - 1];
    q1_sv_player = ent;

    q1_pr.global_struct->time = (float)q1_sv.time;
    q1_pr.global_struct->self = Q1_EDICT_TO_PROG(ent);
    Q1_PR_ExecuteProgram(q1_pr.global_struct->PlayerPreThink);

    Q1_SV_CheckVelocity(ent);

    switch ((int)ent->v.movetype) {
    case Q1_MOVETYPE_NONE:
        if (!Q1_SV_RunThink(ent)) return;
        break;
    case Q1_MOVETYPE_WALK:
        if (!Q1_SV_RunThink(ent)) return;
        if (!Q1_SV_CheckWater(ent) && !((int)ent->v.flags & Q1_FL_WATERJUMP)) {
            Q1_SV_AddGravity(ent);
        }
        Q1_SV_CheckStuck(ent);
        Q1_SV_WalkMovePlayer(ent);
        break;
    case Q1_MOVETYPE_TOSS:
    case Q1_MOVETYPE_BOUNCE:
        Q1_SV_Physics_Toss(ent);
        break;
    case Q1_MOVETYPE_FLY:
        if (!Q1_SV_RunThink(ent)) return;
        Q1_SV_FlyMove(ent, (float)q1_host_frametime, NULL);
        break;
    case Q1_MOVETYPE_NOCLIP:
        if (!Q1_SV_RunThink(ent)) return;
        VectorMA(ent->v.origin, (float)q1_host_frametime, ent->v.velocity, ent->v.origin);
        break;
    default:
        break;
    }

    Q1_SV_LinkEdict(ent, true);

    q1_pr.global_struct->time = (float)q1_sv.time;
    q1_pr.global_struct->self = Q1_EDICT_TO_PROG(ent);
    Q1_PR_ExecuteProgram(q1_pr.global_struct->PlayerPostThink);
}

void Q1_SV_Physics_TossSingle(q1_edict_t *ent, double dt)
{
    if (!ent || ent->free || dt <= 0.0) {
        return;
    }
    double saved = q1_host_frametime;
    q1_host_frametime = dt;
    Q1_SV_Physics_Toss(ent);
    q1_host_frametime = saved;
}

void Q1_SV_Physics(void)
{
    q1_pr.global_struct->self = Q1_EDICT_TO_PROG(Q1_EDICT_NUM(0));
    q1_pr.global_struct->other = Q1_EDICT_TO_PROG(Q1_EDICT_NUM(0));
    q1_pr.global_struct->time = (float)q1_sv.time;
    if (q1_pr.global_struct->StartFrame) {
        Q1_PR_ExecuteProgram(q1_pr.global_struct->StartFrame);
    }

    for (int i = 0; i < q1_sv.num_edicts; i++) {
        q1_edict_t *ent = Q1_EDICT_NUM(i);
        if (ent->free) continue;

        if (q1_pr.global_struct->force_retouch) {
            Q1_SV_LinkEdict(ent, true);
        }

        if (i > 0 && i <= q1_svs.maxclients) {
            if (!Com_GameIsQW() && !Com_GameIsHexenWorld()) {
                Q1_SV_Physics_Client(ent, i);
            }
            continue;
        }

        vec3_t old_org, old_ang;
        VectorCopy(ent->v.origin, old_org);
        VectorCopy(ent->v.angles, old_ang);

        switch ((int)ent->v.movetype) {
        case Q1_MOVETYPE_PUSH:
            Q1_SV_Physics_Pusher(ent);
            break;
        case Q1_MOVETYPE_NONE:
            Q1_SV_RunThink(ent);
            break;
        case Q1_MOVETYPE_NOCLIP:
            Q1_SV_Physics_Noclip(ent);
            break;
        case Q1_MOVETYPE_STEP:
            Q1_SV_Physics_Step(ent);
            break;
        case Q1_MOVETYPE_TOSS:
        case Q1_MOVETYPE_BOUNCE:
        case Q1_MOVETYPE_FLY:
        case Q1_MOVETYPE_FLYMISSILE:
        case H2_MOVETYPE_BOUNCEMISSILE:
            Q1_SV_Physics_Toss(ent);
            break;
        case H2_MOVETYPE_FOLLOW:
            H2_SV_Physics_Follow(ent);
            break;
        case H2_MOVETYPE_PUSHPULL:
            H2_SV_Physics_PushPull(ent);
            break;
        case H2_MOVETYPE_SWIM:
            H2_SV_Physics_Swim(ent);
            break;
        default:
            Q1_SV_RunThink(ent);
            break;
        }

        if (!ent->free) {
            H2_SV_PropagateMovechain(ent, old_org, old_ang);
        }
    }

    if (q1_pr.global_struct->force_retouch) {
        q1_pr.global_struct->force_retouch -= 1.0f;
    }

    q1_sv.time += q1_host_frametime;
}
