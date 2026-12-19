/*
===========================================================================
Copyright (C) 1997-2001 Id Software, Inc.
Copyright (C) 2001-2026 Knightmare (KMQuake2)
Copyright (C) 2008-2026 Blendo Games (Gravity Bone / Thirty Flights of Loving)
Copyright (C) 2026 fnTech2 contributors

This file is part of fnTech2.

fnTech2 is free software; you can redistribute it and/or modify it under the
terms of the GNU General Public License as published by the Free Software
Foundation; either version 2 of the License, or (at your option) any later
version.
===========================================================================
*/

/*
 * Isolated KMQuake2 player movement implementation operating directly on the
 * frozen kmq2_pmove_t (LARGE_MAP_SIZE int origin[3]) and per-player speed
 * overrides used by Gravity Bone and Thirty Flights of Loving.
 */

#include "kmq2_proxy.h"
#include "shared/game3_shared.h"

#include <math.h>
#include <string.h>

#define KMQ2_STEPSIZE           18.0f
#define KMQ2_STOP_EPSILON       0.1f
#define KMQ2_MIN_STEP_NORMAL    0.7f
#define KMQ2_MAX_CLIP_PLANES    5

#define KMQ2_DEFAULT_MAXSPEED   300.0f
#define KMQ2_DEFAULT_DUCKSPEED  100.0f
#define KMQ2_DEFAULT_WATERSPEED 400.0f
#define KMQ2_DEFAULT_ACCELERATE 10.0f
#define KMQ2_DEFAULT_STOPSPEED  100.0f

typedef struct {
    vec3_t          origin;
    vec3_t          velocity;

    vec3_t          forward, right, up;
    float           frametime;

    csurface_v3_t   *groundsurface;
    cplane_t        groundplane;
    int             groundcontents;

    int             previous_origin[3];
    bool            ladder;

    float           maxspeed;
    float           duckspeed;
    float           waterspeed;
    float           accelerate;
    float           wateraccelerate;
    float           airaccelerate;
    float           stopspeed;
    float           friction;
    float           waterfriction;
    float           fly_speed_mult;
} kmq2_pml_t;

static void kmq2_pm_clip_velocity(const vec3_t in, const vec3_t normal, vec3_t out, float overbounce)
{
    float backoff = DotProduct(in, normal) * overbounce;
    for (int i = 0; i < 3; i++) {
        float change = normal[i] * backoff;
        out[i] = in[i] - change;
        if (out[i] > -KMQ2_STOP_EPSILON && out[i] < KMQ2_STOP_EPSILON)
            out[i] = 0.0f;
    }
}

static void kmq2_pm_step_slide_move_inner(kmq2_pmove_t *pm, kmq2_pml_t *pml)
{
    vec3_t  planes[KMQ2_MAX_CLIP_PLANES];
    vec3_t  primal_velocity;
    vec3_t  dir;
    vec3_t  end;
    int     numplanes = 0;
    float   time_left = pml->frametime;

    VectorCopy(pml->velocity, primal_velocity);

    for (int bumpcount = 0; bumpcount < 4; bumpcount++) {
        for (int i = 0; i < 3; i++)
            end[i] = pml->origin[i] + time_left * pml->velocity[i];

        kmq2_trace_t trace = pm->trace(pml->origin, pm->mins, pm->maxs, end);

        if (trace.allsolid) {
            pml->velocity[2] = 0.0f;
            return;
        }

        if (trace.fraction > 0.0f) {
            VectorCopy(trace.endpos, pml->origin);
            numplanes = 0;
        }

        if (trace.fraction == 1.0f)
            break;

        if (pm->numtouch < KMQ2_MAXTOUCH && trace.ent) {
            pm->touchents[pm->numtouch] = trace.ent;
            pm->numtouch++;
        }

        time_left -= time_left * trace.fraction;

        if (numplanes >= KMQ2_MAX_CLIP_PLANES) {
            VectorClear(pml->velocity);
            break;
        }

        VectorCopy(trace.plane.normal, planes[numplanes]);
        numplanes++;

        int i, j;
        for (i = 0; i < numplanes; i++) {
            kmq2_pm_clip_velocity(pml->velocity, planes[i], pml->velocity, 1.01f);
            for (j = 0; j < numplanes; j++) {
                if (j != i && DotProduct(pml->velocity, planes[j]) < 0.0f)
                    break;
            }
            if (j == numplanes)
                break;
        }

        if (i == numplanes) {
            if (numplanes != 2) {
                VectorClear(pml->velocity);
                break;
            }
            CrossProduct(planes[0], planes[1], dir);
            float d = DotProduct(dir, pml->velocity);
            VectorScale(dir, d, pml->velocity);
        }

        if (DotProduct(pml->velocity, primal_velocity) <= 0.0f) {
            VectorClear(pml->velocity);
            break;
        }
    }

    if (pm->s.pm_time)
        VectorCopy(primal_velocity, pml->velocity);
}

static void kmq2_pm_step_slide_move(kmq2_pmove_t *pm, kmq2_pml_t *pml)
{
    vec3_t start_o, start_v;
    vec3_t down_o, down_v;
    vec3_t up, down;

    VectorCopy(pml->origin, start_o);
    VectorCopy(pml->velocity, start_v);

    kmq2_pm_step_slide_move_inner(pm, pml);

    VectorCopy(pml->origin, down_o);
    VectorCopy(pml->velocity, down_v);

    VectorCopy(start_o, up);
    up[2] += KMQ2_STEPSIZE;

    kmq2_trace_t trace = pm->trace(up, pm->mins, pm->maxs, up);
    if (trace.allsolid)
        return;

    VectorCopy(up, pml->origin);
    VectorCopy(start_v, pml->velocity);

    kmq2_pm_step_slide_move_inner(pm, pml);

    VectorCopy(pml->origin, down);
    down[2] -= KMQ2_STEPSIZE;
    trace = pm->trace(pml->origin, pm->mins, pm->maxs, down);
    if (!trace.allsolid)
        VectorCopy(trace.endpos, pml->origin);

    VectorCopy(pml->origin, up);

    float down_dist = (down_o[0] - start_o[0]) * (down_o[0] - start_o[0])
                    + (down_o[1] - start_o[1]) * (down_o[1] - start_o[1]);
    float up_dist   = (up[0] - start_o[0]) * (up[0] - start_o[0])
                    + (up[1] - start_o[1]) * (up[1] - start_o[1]);

    if (down_dist > up_dist || trace.plane.normal[2] < KMQ2_MIN_STEP_NORMAL) {
        VectorCopy(down_o, pml->origin);
        VectorCopy(down_v, pml->velocity);
        return;
    }

    pml->velocity[2] = down_v[2];
}

static void kmq2_pm_friction(kmq2_pmove_t *pm, kmq2_pml_t *pml)
{
    float *vel = pml->velocity;
    float speed = sqrtf(vel[0] * vel[0] + vel[1] * vel[1] + vel[2] * vel[2]);
    if (speed < 1.0f) {
        vel[0] = 0.0f;
        vel[1] = 0.0f;
        return;
    }

    float drop = 0.0f;

    if ((pm->groundentity && pml->groundsurface && !(pml->groundsurface->flags & SURF_SLICK)) || pml->ladder) {
        float control = speed < pml->stopspeed ? pml->stopspeed : speed;
        drop += control * pml->friction * pml->frametime;
    }

    if (pm->waterlevel && !pml->ladder)
        drop += speed * pml->waterfriction * (float)pm->waterlevel * pml->frametime;

    float newspeed = speed - drop;
    if (newspeed < 0.0f)
        newspeed = 0.0f;
    newspeed /= speed;

    vel[0] *= newspeed;
    vel[1] *= newspeed;
    vel[2] *= newspeed;
}

static void kmq2_pm_accelerate(kmq2_pml_t *pml, const vec3_t wishdir, float wishspeed, float accel)
{
    float currentspeed = DotProduct(pml->velocity, wishdir);
    float addspeed = wishspeed - currentspeed;
    if (addspeed <= 0.0f)
        return;
    float accelspeed = accel * pml->frametime * wishspeed;
    if (accelspeed > addspeed)
        accelspeed = addspeed;

    for (int i = 0; i < 3; i++)
        pml->velocity[i] += accelspeed * wishdir[i];
}

static void kmq2_pm_air_accelerate(kmq2_pml_t *pml, const vec3_t wishdir, float wishspeed, float accel)
{
    float wishspd = wishspeed;
    if (wishspd > 30.0f)
        wishspd = 30.0f;
    float currentspeed = DotProduct(pml->velocity, wishdir);
    float addspeed = wishspd - currentspeed;
    if (addspeed <= 0.0f)
        return;
    float accelspeed = accel * wishspeed * pml->frametime;
    if (accelspeed > addspeed)
        accelspeed = addspeed;

    for (int i = 0; i < 3; i++)
        pml->velocity[i] += accelspeed * wishdir[i];
}

static void kmq2_pm_add_currents(kmq2_pmove_t *pm, kmq2_pml_t *pml, vec3_t wishvel)
{
    vec3_t v;

    if (pml->ladder && fabsf(pml->velocity[2]) <= 200.0f) {
        if ((pm->viewangles[PITCH] <= -15.0f) && (pm->cmd.forwardmove > 0))
            wishvel[2] = 200.0f;
        else if ((pm->viewangles[PITCH] >= 15.0f) && (pm->cmd.forwardmove > 0))
            wishvel[2] = -200.0f;
        else if (pm->cmd.upmove > 0)
            wishvel[2] = 200.0f;
        else if (pm->cmd.upmove < 0)
            wishvel[2] = -200.0f;
        else
            wishvel[2] = 0.0f;

        if (wishvel[0] < -25.0f)
            wishvel[0] = -25.0f;
        else if (wishvel[0] > 25.0f)
            wishvel[0] = 25.0f;

        if (wishvel[1] < -25.0f)
            wishvel[1] = -25.0f;
        else if (wishvel[1] > 25.0f)
            wishvel[1] = 25.0f;
    }

    if (pm->watertype & MASK_CURRENT) {
        VectorClear(v);
        if (pm->watertype & CONTENTS_CURRENT_0)
            v[0] += 1.0f;
        if (pm->watertype & CONTENTS_CURRENT_90)
            v[1] += 1.0f;
        if (pm->watertype & CONTENTS_CURRENT_180)
            v[0] -= 1.0f;
        if (pm->watertype & CONTENTS_CURRENT_270)
            v[1] -= 1.0f;
        if (pm->watertype & CONTENTS_CURRENT_UP)
            v[2] += 1.0f;
        if (pm->watertype & CONTENTS_CURRENT_DOWN)
            v[2] -= 1.0f;

        float s = pml->waterspeed;
        if ((pm->waterlevel == 1) && pm->groundentity)
            s *= 0.5f;

        VectorMA(wishvel, s, v, wishvel);
    }

    if (pm->groundentity) {
        VectorClear(v);
        if (pml->groundcontents & CONTENTS_CURRENT_0)
            v[0] += 1.0f;
        if (pml->groundcontents & CONTENTS_CURRENT_90)
            v[1] += 1.0f;
        if (pml->groundcontents & CONTENTS_CURRENT_180)
            v[0] -= 1.0f;
        if (pml->groundcontents & CONTENTS_CURRENT_270)
            v[1] -= 1.0f;
        if (pml->groundcontents & CONTENTS_CURRENT_UP)
            v[2] += 1.0f;
        if (pml->groundcontents & CONTENTS_CURRENT_DOWN)
            v[2] -= 1.0f;

        VectorMA(wishvel, 100.0f, v, wishvel);
    }
}

static void kmq2_pm_water_move(kmq2_pmove_t *pm, kmq2_pml_t *pml)
{
    vec3_t wishvel, wishdir;

    for (int i = 0; i < 3; i++)
        wishvel[i] = pml->forward[i] * pm->cmd.forwardmove + pml->right[i] * pm->cmd.sidemove;

    if (!pm->cmd.forwardmove && !pm->cmd.sidemove && !pm->cmd.upmove)
        wishvel[2] -= 60.0f;
    else
        wishvel[2] += pm->cmd.upmove;

    kmq2_pm_add_currents(pm, pml, wishvel);

    VectorCopy(wishvel, wishdir);
    float wishspeed = VectorNormalize(wishdir);

    if (wishspeed > pml->maxspeed) {
        VectorScale(wishvel, pml->maxspeed / wishspeed, wishvel);
        wishspeed = pml->maxspeed;
    }
    wishspeed *= 0.5f;

    kmq2_pm_accelerate(pml, wishdir, wishspeed, pml->wateraccelerate);
    kmq2_pm_step_slide_move(pm, pml);
}

static void kmq2_pm_air_move(kmq2_pmove_t *pm, kmq2_pml_t *pml)
{
    vec3_t wishvel, wishdir;
    float fmove = (float)pm->cmd.forwardmove;
    float smove = (float)pm->cmd.sidemove;

    for (int i = 0; i < 2; i++)
        wishvel[i] = pml->forward[i] * fmove + pml->right[i] * smove;
    wishvel[2] = 0.0f;

    kmq2_pm_add_currents(pm, pml, wishvel);

    VectorCopy(wishvel, wishdir);
    float wishspeed = VectorNormalize(wishdir);

    float maxspeed = (pm->s.pm_flags & PMF_DUCKED) ? pml->duckspeed : pml->maxspeed;
    if (wishspeed > maxspeed) {
        VectorScale(wishvel, maxspeed / wishspeed, wishvel);
        wishspeed = maxspeed;
    }

    if (pml->ladder) {
        kmq2_pm_accelerate(pml, wishdir, wishspeed, pml->accelerate);
        if (!wishvel[2]) {
            if (pml->velocity[2] > 0.0f) {
                pml->velocity[2] -= pm->s.gravity * pml->frametime;
                if (pml->velocity[2] < 0.0f)
                    pml->velocity[2] = 0.0f;
            } else {
                pml->velocity[2] += pm->s.gravity * pml->frametime;
                if (pml->velocity[2] > 0.0f)
                    pml->velocity[2] = 0.0f;
            }
        }
        kmq2_pm_step_slide_move(pm, pml);
    } else if (pm->groundentity) {
        pml->velocity[2] = 0.0f;
        kmq2_pm_accelerate(pml, wishdir, wishspeed, pml->accelerate);

        if (pm->s.gravity > 0)
            pml->velocity[2] = 0.0f;
        else
            pml->velocity[2] -= pm->s.gravity * pml->frametime;

        if (!pml->velocity[0] && !pml->velocity[1])
            return;
        kmq2_pm_step_slide_move(pm, pml);
    } else {
        if (pml->airaccelerate != 0.0f)
            kmq2_pm_air_accelerate(pml, wishdir, wishspeed, pml->accelerate);
        else
            kmq2_pm_accelerate(pml, wishdir, wishspeed, 1.0f);
        pml->velocity[2] -= pm->s.gravity * pml->frametime;
        kmq2_pm_step_slide_move(pm, pml);
    }
}

static void kmq2_pm_categorize_position(kmq2_pmove_t *pm, kmq2_pml_t *pml)
{
    vec3_t point;

    point[0] = pml->origin[0];
    point[1] = pml->origin[1];
    point[2] = pml->origin[2] - 0.25f;

    if (pml->velocity[2] > 180.0f) {
        pm->s.pm_flags &= ~PMF_ON_GROUND;
        pm->groundentity = NULL;
    } else {
        kmq2_trace_t trace = pm->trace(pml->origin, pm->mins, pm->maxs, point);
        pml->groundplane = trace.plane;
        pml->groundsurface = trace.surface;
        pml->groundcontents = trace.contents;

        if (!trace.ent || (trace.plane.normal[2] < 0.7f && !trace.startsolid)) {
            vec3_t mins, maxs;
            mins[0] = pm->mins[0] ? pm->mins[0] + 1.0f : 0.0f;
            mins[1] = pm->mins[1] ? pm->mins[1] + 1.0f : 0.0f;
            mins[2] = pm->mins[2];
            maxs[0] = pm->maxs[0] ? pm->maxs[0] - 1.0f : 0.0f;
            maxs[1] = pm->maxs[1] ? pm->maxs[1] - 1.0f : 0.0f;
            maxs[2] = pm->maxs[2];
            kmq2_trace_t trace2 = pm->trace(pml->origin, mins, maxs, point);

            if (trace2.ent && !(trace2.plane.normal[2] < 0.7f && !trace2.startsolid)) {
                trace = trace2;
                pml->groundplane = trace.plane;
                pml->groundsurface = trace.surface;
                pml->groundcontents = trace.contents;
                pm->groundentity = trace.ent;
            } else {
                pm->groundentity = NULL;
                pm->s.pm_flags &= ~PMF_ON_GROUND;
            }
        } else {
            pm->groundentity = trace.ent;

            if (pm->s.pm_flags & PMF_TIME_WATERJUMP) {
                pm->s.pm_flags &= ~(PMF_TIME_WATERJUMP | PMF_TIME_LAND | PMF_TIME_TELEPORT);
                pm->s.pm_time = 0;
            }

            if (!(pm->s.pm_flags & PMF_ON_GROUND)) {
                pm->s.pm_flags |= PMF_ON_GROUND;
                if (pml->velocity[2] < -200.0f) {
                    pm->s.pm_flags |= PMF_TIME_LAND;
                    if (pml->velocity[2] < -400.0f)
                        pm->s.pm_time = 25;
                    else
                        pm->s.pm_time = 18;
                }
            }
        }

        if (pm->numtouch < KMQ2_MAXTOUCH && trace.ent) {
            pm->touchents[pm->numtouch] = trace.ent;
            pm->numtouch++;
        }
    }

    pm->waterlevel = 0;
    pm->watertype = 0;

    float sample2 = pm->viewheight - pm->mins[2];
    float sample1 = sample2 * 0.5f;

    point[2] = pml->origin[2] + pm->mins[2] + 1.0f;
    int cont = pm->pointcontents(point);
    if (cont & MASK_WATER) {
        pm->watertype = cont;
        pm->waterlevel = 1;
        point[2] = pml->origin[2] + pm->mins[2] + sample1;
        cont = pm->pointcontents(point);
        if (cont & MASK_WATER) {
            pm->waterlevel = 2;
            point[2] = pml->origin[2] + pm->mins[2] + sample2;
            cont = pm->pointcontents(point);
            if (cont & MASK_WATER)
                pm->waterlevel = 3;
        }
    }
}

static void kmq2_pm_check_jump(kmq2_pmove_t *pm, kmq2_pml_t *pml)
{
    if (pm->s.pm_flags & PMF_TIME_LAND)
        return;

    if (pm->cmd.upmove < 10) {
        pm->s.pm_flags &= ~PMF_JUMP_HELD;
        return;
    }

    if (pm->s.pm_flags & PMF_JUMP_HELD)
        return;

    if (pm->s.pm_type == G3PM_DEAD)
        return;

    if (pm->waterlevel >= 2) {
        pm->groundentity = NULL;
        if (pml->velocity[2] <= -300.0f)
            return;

        if (pm->watertype == CONTENTS_WATER)
            pml->velocity[2] = 100.0f;
        else if (pm->watertype == CONTENTS_SLIME)
            pml->velocity[2] = 80.0f;
        else
            pml->velocity[2] = 50.0f;
        return;
    }

    if (!pm->groundentity)
        return;

    pm->s.pm_flags |= PMF_JUMP_HELD;
    pm->groundentity = NULL;
    pml->velocity[2] += 270.0f;
    if (pml->velocity[2] < 270.0f)
        pml->velocity[2] = 270.0f;
}

static void kmq2_pm_check_special_movement(kmq2_pmove_t *pm, kmq2_pml_t *pml)
{
    vec3_t spot, flatforward;

    if (pm->s.pm_time)
        return;

    pml->ladder = false;

    flatforward[0] = pml->forward[0];
    flatforward[1] = pml->forward[1];
    flatforward[2] = 0.0f;
    VectorNormalize(flatforward);

    VectorMA(pml->origin, 1.0f, flatforward, spot);
    kmq2_trace_t trace = pm->trace(pml->origin, pm->mins, pm->maxs, spot);
    if ((trace.fraction < 1.0f) && (trace.contents & CONTENTS_LADDER))
        pml->ladder = true;

    if (pm->waterlevel != 2)
        return;

    VectorMA(pml->origin, 30.0f, flatforward, spot);
    spot[2] += 4.0f;
    if (!(pm->pointcontents(spot) & CONTENTS_SOLID))
        return;

    spot[2] += 16.0f;
    if (pm->pointcontents(spot))
        return;

    VectorScale(flatforward, 50.0f, pml->velocity);
    pml->velocity[2] = 350.0f;

    pm->s.pm_flags |= PMF_TIME_WATERJUMP;
    pm->s.pm_time = 255;
}

static void kmq2_pm_fly_move(kmq2_pmove_t *pm, kmq2_pml_t *pml, bool doclip)
{
    pm->viewheight = 22.0f;

    float speed = VectorLength(pml->velocity);
    if (speed < 1.0f) {
        VectorClear(pml->velocity);
    } else {
        float friction = pml->friction * 1.5f;
        float control = speed < pml->stopspeed ? pml->stopspeed : speed;
        float drop = control * friction * pml->frametime;

        float newspeed = speed - drop;
        if (newspeed < 0.0f)
            newspeed = 0.0f;
        newspeed /= speed;

        VectorScale(pml->velocity, newspeed, pml->velocity);
    }

    float fmove = (float)pm->cmd.forwardmove;
    float smove = (float)pm->cmd.sidemove;

    VectorNormalize(pml->forward);
    VectorNormalize(pml->right);

    vec3_t wishvel, wishdir;
    for (int i = 0; i < 3; i++)
        wishvel[i] = pml->forward[i] * fmove + pml->right[i] * smove;
    wishvel[2] += pm->cmd.upmove;

    VectorCopy(wishvel, wishdir);
    float wishspeed = VectorNormalize(wishdir);

    if (wishspeed > pml->maxspeed) {
        VectorScale(wishvel, pml->maxspeed / wishspeed, wishvel);
        wishspeed = pml->maxspeed;
    }

    wishspeed *= pml->fly_speed_mult;

    float currentspeed = DotProduct(pml->velocity, wishdir);
    float addspeed = wishspeed - currentspeed;
    if (addspeed > 0.0f) {
        float accelspeed = pml->accelerate * pml->frametime * wishspeed;
        if (accelspeed > addspeed)
            accelspeed = addspeed;
        for (int i = 0; i < 3; i++)
            pml->velocity[i] += accelspeed * wishdir[i];
    }

    if (doclip) {
        vec3_t end;
        for (int i = 0; i < 3; i++)
            end[i] = pml->origin[i] + pml->frametime * pml->velocity[i];
        kmq2_trace_t trace = pm->trace(pml->origin, pm->mins, pm->maxs, end);
        VectorCopy(trace.endpos, pml->origin);
    } else {
        VectorMA(pml->origin, pml->frametime, pml->velocity, pml->origin);
    }
}

static void kmq2_pm_check_duck(kmq2_pmove_t *pm, const kmq2_pml_t *pml)
{
    pm->mins[0] = -16.0f;
    pm->mins[1] = -16.0f;
    pm->maxs[0] = 16.0f;
    pm->maxs[1] = 16.0f;

    if (pm->s.pm_type == G3PM_GIB) {
        pm->mins[2] = 0.0f;
        pm->maxs[2] = 16.0f;
        pm->viewheight = 8.0f;
        return;
    }

    pm->mins[2] = -24.0f;

    if (pm->s.pm_type == G3PM_DEAD) {
        pm->s.pm_flags |= PMF_DUCKED;
    } else if (pm->cmd.upmove < 0 && (pm->s.pm_flags & PMF_ON_GROUND)) {
        pm->s.pm_flags |= PMF_DUCKED;
    } else if (pm->s.pm_flags & PMF_DUCKED) {
        pm->maxs[2] = 32.0f;
        kmq2_trace_t trace = pm->trace((float *)pml->origin, pm->mins, pm->maxs, (float *)pml->origin);
        if (!trace.allsolid)
            pm->s.pm_flags &= ~PMF_DUCKED;
    }

    if (pm->s.pm_flags & PMF_DUCKED) {
        pm->maxs[2] = 4.0f;
        pm->viewheight = -2.0f;
    } else {
        pm->maxs[2] = 32.0f;
        pm->viewheight = 22.0f;
    }
}

static void kmq2_pm_dead_move(kmq2_pmove_t *pm, kmq2_pml_t *pml)
{
    if (!pm->groundentity)
        return;

    float forward = VectorLength(pml->velocity) - 20.0f;
    if (forward <= 0.0f) {
        VectorClear(pml->velocity);
    } else {
        VectorNormalize(pml->velocity);
        VectorScale(pml->velocity, forward, pml->velocity);
    }
}

static bool kmq2_pm_good_position(kmq2_pmove_t *pm)
{
    if (pm->s.pm_type == G3PM_SPECTATOR)
        return true;

    vec3_t origin, end;
    for (int i = 0; i < 3; i++)
        origin[i] = end[i] = pm->s.origin[i] * 0.125f;

    kmq2_trace_t trace = pm->trace(origin, pm->mins, pm->maxs, end);
    return !trace.allsolid;
}

static void kmq2_pm_snap_position(kmq2_pmove_t *pm, const kmq2_pml_t *pml)
{
    static const int jitterbits[8] = {0, 4, 1, 2, 3, 5, 6, 7};
    int sign[3];
    int base[3];

    for (int i = 0; i < 3; i++)
        pm->s.velocity[i] = (short)Q_clip((int)(pml->velocity[i] * 8.0f), INT16_MIN, INT16_MAX);

    for (int i = 0; i < 3; i++) {
        sign[i] = (pml->origin[i] >= 0.0f) ? 1 : -1;
        pm->s.origin[i] = (int)(pml->origin[i] * 8.0f);
        if (pm->s.origin[i] * 0.125f == pml->origin[i])
            sign[i] = 0;
        base[i] = pm->s.origin[i];
    }

    for (int j = 0; j < 8; j++) {
        int bits = jitterbits[j];
        for (int i = 0; i < 3; i++) {
            pm->s.origin[i] = base[i];
            if (bits & (1 << i))
                pm->s.origin[i] += sign[i];
        }
        if (kmq2_pm_good_position(pm))
            return;
    }

    for (int i = 0; i < 3; i++)
        pm->s.origin[i] = pml->previous_origin[i];
}

static void kmq2_pm_initial_snap_position(kmq2_pmove_t *pm, kmq2_pml_t *pml)
{
    static const int offset[3] = {0, -1, 1};
    int base[3];

    for (int i = 0; i < 3; i++)
        base[i] = pm->s.origin[i];

    for (int z = 0; z < 3; z++) {
        pm->s.origin[2] = base[2] + offset[z];
        for (int y = 0; y < 3; y++) {
            pm->s.origin[1] = base[1] + offset[y];
            for (int x = 0; x < 3; x++) {
                pm->s.origin[0] = base[0] + offset[x];
                if (kmq2_pm_good_position(pm)) {
                    for (int i = 0; i < 3; i++) {
                        pml->origin[i] = pm->s.origin[i] * 0.125f;
                        pml->previous_origin[i] = pm->s.origin[i];
                    }
                    return;
                }
            }
        }
    }
}

static void kmq2_pm_clamp_angles(kmq2_pmove_t *pm, kmq2_pml_t *pml)
{
    if (pm->s.pm_flags & PMF_TIME_TELEPORT) {
        pm->viewangles[YAW] = SHORT2ANGLE(pm->cmd.angles[YAW] + pm->s.delta_angles[YAW]);
        pm->viewangles[PITCH] = 0.0f;
        pm->viewangles[ROLL] = 0.0f;
    } else {
        for (int i = 0; i < 3; i++) {
            short temp = (short)(pm->cmd.angles[i] + pm->s.delta_angles[i]);
            pm->viewangles[i] = SHORT2ANGLE(temp);
        }

        if (pm->viewangles[PITCH] > 89.0f && pm->viewangles[PITCH] < 180.0f)
            pm->viewangles[PITCH] = 89.0f;
        else if (pm->viewangles[PITCH] < 271.0f && pm->viewangles[PITCH] >= 180.0f)
            pm->viewangles[PITCH] = 271.0f;
    }

    AngleVectors(pm->viewangles, pml->forward, pml->right, pml->up);
}

void Kmq2_Pmove(kmq2_pmove_t *pm, const kmq2_pmove_params_t *params)
{
    kmq2_pml_t pml;
    memset(&pml, 0, sizeof(pml));

    pml.maxspeed       = (params && params->maxspeed > 0.0f)       ? params->maxspeed       : KMQ2_DEFAULT_MAXSPEED;
    pml.duckspeed      = (params && params->duckspeed > 0.0f)      ? params->duckspeed      : KMQ2_DEFAULT_DUCKSPEED;
    pml.waterspeed     = (params && params->waterspeed > 0.0f)     ? params->waterspeed     : KMQ2_DEFAULT_WATERSPEED;
    pml.accelerate     = (params && params->accelerate > 0.0f)     ? params->accelerate     : KMQ2_DEFAULT_ACCELERATE;
    pml.wateraccelerate = pml.accelerate;
    pml.stopspeed      = (params && params->stopspeed > 0.0f)      ? params->stopspeed      : KMQ2_DEFAULT_STOPSPEED;
    pml.airaccelerate  = params ? params->airaccelerate : 0.0f;
    pml.fly_speed_mult = (params && params->fly_speed_mult > 0.0f) ? params->fly_speed_mult : 1.0f;
    pml.friction       = 6.0f;
    pml.waterfriction  = 1.0f;

    pm->numtouch = 0;
    VectorClear(pm->viewangles);
    pm->viewheight = 0.0f;
    pm->groundentity = NULL;
    pm->watertype = 0;
    pm->waterlevel = 0;

    for (int i = 0; i < 3; i++) {
        pml.origin[i] = pm->s.origin[i] * 0.125f;
        pml.velocity[i] = pm->s.velocity[i] * 0.125f;
        pml.previous_origin[i] = pm->s.origin[i];
    }

    pml.frametime = pm->cmd.msec * 0.001f;

    kmq2_pm_clamp_angles(pm, &pml);

    if (pm->s.pm_type == G3PM_SPECTATOR) {
        kmq2_pm_fly_move(pm, &pml, false);
        kmq2_pm_snap_position(pm, &pml);
        return;
    }

    if (pm->s.pm_type >= G3PM_DEAD) {
        pm->cmd.forwardmove = 0;
        pm->cmd.sidemove = 0;
        pm->cmd.upmove = 0;
    }

    if (pm->s.pm_type == G3PM_FREEZE)
        return;

    kmq2_pm_check_duck(pm, &pml);

    if (pm->snapinitial)
        kmq2_pm_initial_snap_position(pm, &pml);

    kmq2_pm_categorize_position(pm, &pml);

    if (pm->s.pm_type == G3PM_DEAD)
        kmq2_pm_dead_move(pm, &pml);

    kmq2_pm_check_special_movement(pm, &pml);

    if (pm->s.pm_time) {
        int msec = pm->cmd.msec >> 3;
        if (!msec)
            msec = 1;
        if (msec >= pm->s.pm_time) {
            pm->s.pm_flags &= ~(PMF_TIME_WATERJUMP | PMF_TIME_LAND | PMF_TIME_TELEPORT);
            pm->s.pm_time = 0;
        } else {
            pm->s.pm_time = (byte)(pm->s.pm_time - msec);
        }
    }

    if (pm->s.pm_flags & PMF_TIME_TELEPORT) {
        /* hold position */
    } else if (pm->s.pm_flags & PMF_TIME_WATERJUMP) {
        pml.velocity[2] -= pm->s.gravity * pml.frametime;
        if (pml.velocity[2] < 0.0f) {
            pm->s.pm_flags &= ~(PMF_TIME_WATERJUMP | PMF_TIME_LAND | PMF_TIME_TELEPORT);
            pm->s.pm_time = 0;
        }
        kmq2_pm_step_slide_move(pm, &pml);
    } else {
        kmq2_pm_check_jump(pm, &pml);
        kmq2_pm_friction(pm, &pml);

        if (pm->waterlevel >= 2) {
            kmq2_pm_water_move(pm, &pml);
        } else {
            vec3_t angles;
            VectorCopy(pm->viewangles, angles);
            if (angles[PITCH] > 180.0f)
                angles[PITCH] -= 360.0f;
            angles[PITCH] /= 3.0f;
            AngleVectors(angles, pml.forward, pml.right, pml.up);
            kmq2_pm_air_move(pm, &pml);
        }
    }

    kmq2_pm_categorize_position(pm, &pml);
    kmq2_pm_snap_position(pm, &pml);
}

int Kmq2_RemapConfigstring(int kmq2_index, const cs_remap_t *csr)
{
    if (!csr || kmq2_index < 0)
        return -1;

    if (kmq2_index < KMQ2_CS_AIRACCEL)
        return kmq2_index;
    if (kmq2_index == KMQ2_CS_AIRACCEL)
        return csr->airaccel;
    if (kmq2_index == KMQ2_CS_MAXCLIENTS)
        return csr->maxclients;
    if (kmq2_index == KMQ2_CS_MAPCHECKSUM)
        return csr->mapchecksum;

    if (kmq2_index >= KMQ2_CS_MODELS && kmq2_index < KMQ2_CS_MODELS + KMQ2_MAX_MODELS) {
        int off = kmq2_index - KMQ2_CS_MODELS;
        return (off < csr->max_models) ? (csr->models + off) : -1;
    }
    if (kmq2_index >= KMQ2_CS_SOUNDS && kmq2_index < KMQ2_CS_SOUNDS + KMQ2_MAX_SOUNDS) {
        int off = kmq2_index - KMQ2_CS_SOUNDS;
        return (off < csr->max_sounds) ? (csr->sounds + off) : -1;
    }
    if (kmq2_index >= KMQ2_CS_IMAGES && kmq2_index < KMQ2_CS_IMAGES + KMQ2_MAX_IMAGES) {
        int off = kmq2_index - KMQ2_CS_IMAGES;
        return (off < csr->max_images) ? (csr->images + off) : -1;
    }
    if (kmq2_index >= KMQ2_CS_LIGHTS && kmq2_index < KMQ2_CS_LIGHTS + KMQ2_MAX_LIGHTSTYLES) {
        int off = kmq2_index - KMQ2_CS_LIGHTS;
        return csr->lights + off;
    }
    if (kmq2_index >= KMQ2_CS_ITEMS && kmq2_index < KMQ2_CS_ITEMS + KMQ2_MAX_ITEMS) {
        int off = kmq2_index - KMQ2_CS_ITEMS;
        return csr->items + off;
    }
    if (kmq2_index >= KMQ2_CS_PLAYERSKINS && kmq2_index < KMQ2_CS_PLAYERSKINS + KMQ2_MAX_CLIENTS) {
        int off = kmq2_index - KMQ2_CS_PLAYERSKINS;
        return csr->playerskins + off;
    }
    if (kmq2_index >= KMQ2_CS_GENERAL && kmq2_index < KMQ2_CS_GENERAL + KMQ2_MAX_GENERAL) {
        int off = kmq2_index - KMQ2_CS_GENERAL;
        return csr->general + off;
    }

    /* KMQ2_CS_HUDVARIANT / KMQ2_CS_PAKFILE are intentionally ignored */
    return -1;
}
