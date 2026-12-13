/*
===========================================================================
Copyright (C) 1997-2001 Id Software, Inc.
Copyright (C) 2026 fnTech2 contributors

This file is part of fnTech2.

fnTech2 is free software; you can redistribute it and/or modify it under the
terms of the GNU General Public License as published by the Free Software
Foundation; either version 2 of the License, or (at your option) any later
version.
===========================================================================
*/

/*
 * Isolated SiN player movement implementation operating directly on the frozen
 * sin_pmove_t ABI: feet-at-origin bounding boxes (36 crouched / 72 standing /
 * 32 hoverbike), ladders, water, mutant/adrenaline modifiers, and 6-axis gravity.
 */

#include "sin_proxy.h"

#include <math.h>
#include <string.h>

#define SIN_PM_STEPSIZE         18.0f
#define SIN_PM_STOP_EPSILON     0.1f
#define SIN_PM_MIN_STEP_NORMAL  0.7f
#define SIN_PM_MAX_CLIP_PLANES  5

#define SIN_PM_MAXSPEED         320.0f
#define SIN_PM_DUCKSPEED        120.0f
#define SIN_PM_WATERSPEED       380.0f
#define SIN_PM_ACCELERATE       10.0f
#define SIN_PM_WATERACCELERATE  10.0f
#define SIN_PM_STOPSPEED        100.0f
#define SIN_PM_FRICTION         6.0f
#define SIN_PM_WATERFRICTION    1.0f
#define SIN_PM_JUMPSPEED        270.0f

typedef struct {
    vec3_t          origin;
    vec3_t          velocity;

    vec3_t          forward, right, up;
    float           frametime;

    sin_csurface_t  *groundsurface;
    sin_cplane_t    groundplane;
    int             groundcontents;

    int16_t         previous_origin[3];
    bool            ladder;
    vec3_t          gravity_dir;
    float           gravity_mag;
} sin_pml_t;

static void sin_pm_gravity_vector(const sin_pmove_state_t *s, vec3_t dir, float *mag)
{
    int g = s->gravity;
    if (g == 0)
        g = 800;
    *mag = (float)g;

    switch (s->gravity_axis) {
    case 1: VectorSet(dir,  0.0f,  0.0f,  1.0f); break;
    case 2: VectorSet(dir, -1.0f,  0.0f,  0.0f); break;
    case 3: VectorSet(dir,  1.0f,  0.0f,  0.0f); break;
    case 4: VectorSet(dir,  0.0f, -1.0f,  0.0f); break;
    case 5: VectorSet(dir,  0.0f,  1.0f,  0.0f); break;
    default: VectorSet(dir, 0.0f,  0.0f, -1.0f); break;
    }
}

static void sin_pm_clip_velocity(const vec3_t in, const vec3_t normal, vec3_t out, float overbounce)
{
    float backoff = DotProduct(in, normal) * overbounce;
    for (int i = 0; i < 3; i++) {
        float change = normal[i] * backoff;
        out[i] = in[i] - change;
        if (out[i] > -SIN_PM_STOP_EPSILON && out[i] < SIN_PM_STOP_EPSILON)
            out[i] = 0.0f;
    }
}

static void sin_pm_step_slide_move_inner(sin_pmove_t *pm, sin_pml_t *pml)
{
    vec3_t  planes[SIN_PM_MAX_CLIP_PLANES];
    vec3_t  primal_velocity;
    vec3_t  dir;
    vec3_t  end;
    int     numplanes = 0;
    float   time_left = pml->frametime;

    VectorCopy(pml->velocity, primal_velocity);

    for (int bumpcount = 0; bumpcount < 4; bumpcount++) {
        for (int i = 0; i < 3; i++)
            end[i] = pml->origin[i] + time_left * pml->velocity[i];

        sin_trace_t trace = pm->trace(pml->origin, pm->mins, pm->maxs, end);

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

        if (pm->numtouch < SIN_MAX_TOUCH && trace.ent) {
            pm->touchents[pm->numtouch++] = trace.ent;
        }

        time_left -= time_left * trace.fraction;

        if (numplanes >= SIN_PM_MAX_CLIP_PLANES) {
            VectorClear(pml->velocity);
            break;
        }

        VectorCopy(trace.plane.normal, planes[numplanes]);
        numplanes++;

        int i, j;
        for (i = 0; i < numplanes; i++) {
            sin_pm_clip_velocity(pml->velocity, planes[i], pml->velocity, 1.01f);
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

static void sin_pm_step_slide_move(sin_pmove_t *pm, sin_pml_t *pml)
{
    vec3_t start_o, start_v;
    vec3_t down_o, down_v;
    vec3_t up, down;

    VectorCopy(pml->origin, start_o);
    VectorCopy(pml->velocity, start_v);

    sin_pm_step_slide_move_inner(pm, pml);

    VectorCopy(pml->origin, down_o);
    VectorCopy(pml->velocity, down_v);

    VectorCopy(start_o, up);
    up[2] += SIN_PM_STEPSIZE;

    sin_trace_t trace = pm->trace(up, pm->mins, pm->maxs, up);
    if (trace.allsolid)
        return;

    VectorCopy(up, pml->origin);
    VectorCopy(start_v, pml->velocity);

    sin_pm_step_slide_move_inner(pm, pml);

    VectorCopy(pml->origin, down);
    down[2] -= SIN_PM_STEPSIZE;
    trace = pm->trace(pml->origin, pm->mins, pm->maxs, down);
    if (!trace.allsolid)
        VectorCopy(trace.endpos, pml->origin);

    VectorCopy(pml->origin, up);

    float down_dist = (down_o[0] - start_o[0]) * (down_o[0] - start_o[0])
                    + (down_o[1] - start_o[1]) * (down_o[1] - start_o[1]);
    float up_dist   = (up[0] - start_o[0]) * (up[0] - start_o[0])
                    + (up[1] - start_o[1]) * (up[1] - start_o[1]);

    if (down_dist > up_dist || trace.plane.normal[2] < SIN_PM_MIN_STEP_NORMAL) {
        VectorCopy(down_o, pml->origin);
        VectorCopy(down_v, pml->velocity);
        return;
    }

    pml->velocity[2] = down_v[2];
}

static void sin_pm_friction(sin_pmove_t *pm, sin_pml_t *pml)
{
    float *vel = pml->velocity;
    float speed = sqrtf(vel[0] * vel[0] + vel[1] * vel[1] + vel[2] * vel[2]);
    if (speed < 1.0f) {
        vel[0] = 0.0f;
        vel[1] = 0.0f;
        return;
    }

    float drop = 0.0f;
    if ((pm->groundentity && (!pml->groundsurface || !(pml->groundsurface->flags & SURF_SLICK))) || pml->ladder) {
        float control = speed < SIN_PM_STOPSPEED ? SIN_PM_STOPSPEED : speed;
        drop += control * SIN_PM_FRICTION * pml->frametime;
    }

    if (pm->waterlevel && !pml->ladder)
        drop += speed * SIN_PM_WATERFRICTION * (float)pm->waterlevel * pml->frametime;

    float newspeed = speed - drop;
    if (newspeed < 0.0f)
        newspeed = 0.0f;
    newspeed /= speed;

    vel[0] *= newspeed;
    vel[1] *= newspeed;
    vel[2] *= newspeed;
}

static void sin_pm_accelerate(sin_pml_t *pml, const vec3_t wishdir, float wishspeed, float accel)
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

static void sin_pm_add_currents(sin_pmove_t *pm, sin_pml_t *pml, vec3_t wishvel)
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

        wishvel[0] = Q_clipf(wishvel[0], -25.0f, 25.0f);
        wishvel[1] = Q_clipf(wishvel[1], -25.0f, 25.0f);
    }

    if (pm->watertype & MASK_CURRENT) {
        VectorClear(v);
        if (pm->watertype & CONTENTS_CURRENT_0)    v[0] += 1.0f;
        if (pm->watertype & CONTENTS_CURRENT_90)   v[1] += 1.0f;
        if (pm->watertype & CONTENTS_CURRENT_180)  v[0] -= 1.0f;
        if (pm->watertype & CONTENTS_CURRENT_270)  v[1] -= 1.0f;
        if (pm->watertype & CONTENTS_CURRENT_UP)   v[2] += 1.0f;
        if (pm->watertype & CONTENTS_CURRENT_DOWN) v[2] -= 1.0f;

        float s = SIN_PM_WATERSPEED;
        if ((pm->waterlevel == 1) && pm->groundentity)
            s *= 0.5f;

        VectorMA(wishvel, s, v, wishvel);
    }

    if (pm->groundentity && (pml->groundcontents & MASK_CURRENT)) {
        VectorClear(v);
        if (pml->groundcontents & CONTENTS_CURRENT_0)    v[0] += 1.0f;
        if (pml->groundcontents & CONTENTS_CURRENT_90)   v[1] += 1.0f;
        if (pml->groundcontents & CONTENTS_CURRENT_180)  v[0] -= 1.0f;
        if (pml->groundcontents & CONTENTS_CURRENT_270)  v[1] -= 1.0f;
        if (pml->groundcontents & CONTENTS_CURRENT_UP)   v[2] += 1.0f;
        if (pml->groundcontents & CONTENTS_CURRENT_DOWN) v[2] -= 1.0f;

        VectorMA(wishvel, 100.0f, v, wishvel);
    }
}

static float sin_pm_effective_maxspeed(const sin_pmove_t *pm)
{
    float spd = (pm->s.pm_flags & SIN_PMF_DUCKED) ? SIN_PM_DUCKSPEED : SIN_PM_MAXSPEED;
    if (pm->s.pm_type == SIN_PM_ONBIKE)
        spd = 520.0f;
    if (pm->s.pm_flags & SIN_PMF_ADRENALINE)
        spd *= 1.35f;
    if (pm->s.pm_flags & SIN_PMF_MUTANT)
        spd *= 1.25f;
    return spd;
}

static void sin_pm_water_move(sin_pmove_t *pm, sin_pml_t *pml)
{
    vec3_t wishvel, wishdir;
    float maxspeed = sin_pm_effective_maxspeed(pm);

    for (int i = 0; i < 3; i++)
        wishvel[i] = pml->forward[i] * pm->cmd.forwardmove + pml->right[i] * pm->cmd.sidemove;

    if (!pm->cmd.forwardmove && !pm->cmd.sidemove && !pm->cmd.upmove)
        wishvel[2] -= 60.0f;
    else
        wishvel[2] += pm->cmd.upmove;

    sin_pm_add_currents(pm, pml, wishvel);

    VectorCopy(wishvel, wishdir);
    float wishspeed = VectorNormalize(wishdir);

    if (wishspeed > maxspeed) {
        VectorScale(wishvel, maxspeed / wishspeed, wishvel);
        wishspeed = maxspeed;
    }
    wishspeed *= 0.5f;

    sin_pm_accelerate(pml, wishdir, wishspeed, SIN_PM_WATERACCELERATE);
    sin_pm_step_slide_move(pm, pml);
}

static void sin_pm_air_move(sin_pmove_t *pm, sin_pml_t *pml)
{
    vec3_t wishvel, wishdir;
    float fmove = (float)pm->cmd.forwardmove;
    float smove = (float)pm->cmd.sidemove;

    for (int i = 0; i < 2; i++)
        wishvel[i] = pml->forward[i] * fmove + pml->right[i] * smove;
    wishvel[2] = 0.0f;

    sin_pm_add_currents(pm, pml, wishvel);

    VectorCopy(wishvel, wishdir);
    float wishspeed = VectorNormalize(wishdir);

    float maxspeed = sin_pm_effective_maxspeed(pm);
    if (wishspeed > maxspeed) {
        VectorScale(wishvel, maxspeed / wishspeed, wishvel);
        wishspeed = maxspeed;
    }

    if (pml->ladder) {
        sin_pm_accelerate(pml, wishdir, wishspeed, SIN_PM_ACCELERATE);
        if (!wishvel[2]) {
            if (pml->velocity[2] > 0.0f) {
                pml->velocity[2] -= pml->gravity_mag * pml->frametime;
                if (pml->velocity[2] < 0.0f)
                    pml->velocity[2] = 0.0f;
            } else {
                pml->velocity[2] += pml->gravity_mag * pml->frametime;
                if (pml->velocity[2] > 0.0f)
                    pml->velocity[2] = 0.0f;
            }
        }
        sin_pm_step_slide_move(pm, pml);
    } else if (pm->groundentity) {
        pml->velocity[2] = 0.0f;
        sin_pm_accelerate(pml, wishdir, wishspeed, SIN_PM_ACCELERATE);
        if (pml->gravity_mag <= 0.0f)
            VectorMA(pml->velocity, pml->gravity_mag * pml->frametime, pml->gravity_dir, pml->velocity);

        if (!pml->velocity[0] && !pml->velocity[1])
            return;
        sin_pm_step_slide_move(pm, pml);
    } else {
        sin_pm_accelerate(pml, wishdir, wishspeed, 1.0f);
        VectorMA(pml->velocity, pml->gravity_mag * pml->frametime, pml->gravity_dir, pml->velocity);
        sin_pm_step_slide_move(pm, pml);
    }
}

static void sin_pm_categorize_position(sin_pmove_t *pm, sin_pml_t *pml)
{
    vec3_t point;

    VectorMA(pml->origin, 0.25f, pml->gravity_dir, point);

    if (pml->velocity[2] > 180.0f && pml->gravity_dir[2] < 0.0f) {
        pm->s.pm_flags &= ~SIN_PMF_ON_GROUND;
        pm->groundentity = NULL;
    } else {
        sin_trace_t trace = pm->trace(pml->origin, pm->mins, pm->maxs, point);
        pml->groundplane = trace.plane;
        pml->groundsurface = trace.surface;
        pml->groundcontents = trace.contents;

        float support = -DotProduct(trace.plane.normal, pml->gravity_dir);
        if (!trace.ent || (support < SIN_PM_MIN_STEP_NORMAL && !trace.startsolid)) {
            pm->groundentity = NULL;
            pm->s.pm_flags &= ~SIN_PMF_ON_GROUND;
        } else {
            pm->groundentity = trace.ent;

            if (pm->s.pm_flags & SIN_PMF_TIME_WATERJUMP) {
                pm->s.pm_flags &= ~(SIN_PMF_TIME_WATERJUMP | SIN_PMF_TIME_LAND | SIN_PMF_TIME_TELEPORT);
                pm->s.pm_time = 0;
            }

            if (!(pm->s.pm_flags & SIN_PMF_ON_GROUND)) {
                pm->s.pm_flags |= SIN_PMF_ON_GROUND;
                if (pml->velocity[2] < -200.0f) {
                    pm->s.pm_flags |= SIN_PMF_TIME_LAND;
                    pm->s.pm_time = (pml->velocity[2] < -400.0f) ? 25 : 18;
                }
            }
        }

        if (pm->numtouch < SIN_MAX_TOUCH && trace.ent)
            pm->touchents[pm->numtouch++] = trace.ent;
    }

    pm->waterlevel = 0;
    pm->watertype = 0;

    float sample2 = pm->viewheight - pm->mins[2];
    float sample1 = sample2 * 0.5f;

    VectorCopy(pml->origin, point);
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

static void sin_pm_check_jump(sin_pmove_t *pm, sin_pml_t *pml)
{
    if (pm->s.pm_flags & SIN_PMF_TIME_LAND)
        return;

    if (pm->cmd.upmove < 10) {
        pm->s.pm_flags &= ~SIN_PMF_JUMP_HELD;
        return;
    }

    if (pm->s.pm_flags & SIN_PMF_JUMP_HELD)
        return;

    if (pm->s.pm_type == SIN_PM_DEAD || pm->s.pm_type == SIN_PM_GIB)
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

    pm->s.pm_flags |= SIN_PMF_JUMP_HELD;
    pm->groundentity = NULL;

    float jump = SIN_PM_JUMPSPEED;
    if (pm->s.pm_flags & SIN_PMF_MUTANT)
        jump *= 1.3f;

    pml->velocity[2] += jump;
    if (pml->velocity[2] < jump)
        pml->velocity[2] = jump;
}

static void sin_pm_check_special_movement(sin_pmove_t *pm, sin_pml_t *pml)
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
    sin_trace_t trace = pm->trace(pml->origin, pm->mins, pm->maxs, spot);
    if ((trace.fraction < 1.0f) && (trace.contents & CONTENTS_LADDER))
        pml->ladder = true;

    if (pm->waterlevel != 2)
        return;

    VectorMA(pml->origin, 30.0f, flatforward, spot);
    spot[2] += 28.0f;
    if (!(pm->pointcontents(spot) & CONTENTS_SOLID))
        return;

    spot[2] += 16.0f;
    if (pm->pointcontents(spot))
        return;

    VectorScale(flatforward, 50.0f, pml->velocity);
    pml->velocity[2] = 350.0f;

    pm->s.pm_flags |= SIN_PMF_TIME_WATERJUMP;
    pm->s.pm_time = 255;
}

static void sin_pm_fly_move(sin_pmove_t *pm, sin_pml_t *pml, bool doclip)
{
    pm->viewheight = SIN_STAND_EYE_HEIGHT;

    float speed = VectorLength(pml->velocity);
    if (speed < 1.0f) {
        VectorClear(pml->velocity);
    } else {
        float friction = SIN_PM_FRICTION * 1.5f;
        float control = speed < SIN_PM_STOPSPEED ? SIN_PM_STOPSPEED : speed;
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

    float maxspeed = sin_pm_effective_maxspeed(pm);
    if (wishspeed > maxspeed) {
        VectorScale(wishvel, maxspeed / wishspeed, wishvel);
        wishspeed = maxspeed;
    }

    sin_pm_accelerate(pml, wishdir, wishspeed, SIN_PM_ACCELERATE);

    if (doclip) {
        vec3_t end;
        VectorMA(pml->origin, pml->frametime, pml->velocity, end);
        sin_trace_t trace = pm->trace(pml->origin, pm->mins, pm->maxs, end);
        VectorCopy(trace.endpos, pml->origin);
    } else {
        VectorMA(pml->origin, pml->frametime, pml->velocity, pml->origin);
    }
}

static void sin_pm_check_duck(sin_pmove_t *pm, sin_pml_t *pml)
{
    pm->mins[0] = -16.0f;
    pm->mins[1] = -16.0f;
    pm->mins[2] = 0.0f;

    pm->maxs[0] = 16.0f;
    pm->maxs[1] = 16.0f;

    if (pm->s.pm_type == SIN_PM_GIB) {
        pm->maxs[2] = 16.0f;
        pm->viewheight = 8.0f;
        return;
    }

    if (pm->s.pm_type == SIN_PM_DEAD) {
        pm->s.pm_flags |= SIN_PMF_DUCKED;
        pm->maxs[2] = 16.0f;
        pm->viewheight = 8.0f;
        return;
    }

    if (pm->s.pm_type == SIN_PM_ONBIKE) {
        pm->maxs[2] = SIN_HOVERBIKE_HEIGHT;
        pm->viewheight = SIN_HOVERBIKE_EYE_HEIGHT;
        return;
    }

    if (pm->cmd.upmove < 0 && (pm->s.pm_flags & SIN_PMF_ON_GROUND)) {
        pm->s.pm_flags |= SIN_PMF_DUCKED;
    } else if (pm->s.pm_flags & SIN_PMF_DUCKED) {
        pm->maxs[2] = SIN_STAND_HEIGHT;
        sin_trace_t trace = pm->trace(pml->origin, pm->mins, pm->maxs, pml->origin);
        if (!trace.allsolid)
            pm->s.pm_flags &= ~SIN_PMF_DUCKED;
    }

    if (pm->s.pm_flags & SIN_PMF_DUCKED) {
        pm->maxs[2] = SIN_CROUCH_HEIGHT;
        pm->viewheight = SIN_CROUCH_EYE_HEIGHT;
    } else {
        pm->maxs[2] = SIN_STAND_HEIGHT;
        pm->viewheight = SIN_STAND_EYE_HEIGHT;
    }
}

static void sin_pm_clamp_angles(sin_pmove_t *pm, sin_pml_t *pml)
{
    if (pm->s.pm_flags & SIN_PMF_TIME_TELEPORT) {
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

static bool sin_pm_good_position(sin_pmove_t *pm, const sin_pml_t *pml)
{
    if (pm->s.pm_type == SIN_PM_SPECTATOR || (pm->s.pm_flags & SIN_PMF_OLDNOCLIP))
        return true;

    vec3_t origin;
    for (int i = 0; i < 3; i++)
        origin[i] = pm->s.origin[i] * 0.125f;

    sin_trace_t trace = pm->trace(origin, pm->mins, pm->maxs, origin);
    (void)pml;
    return !trace.allsolid;
}

static void sin_pm_snap_position(sin_pmove_t *pm, sin_pml_t *pml)
{
    static const int jitterbits[8] = { 0, 4, 1, 2, 3, 5, 6, 7 };
    int sign[3];
    int16_t base[3];

    for (int i = 0; i < 3; i++)
        pm->s.velocity[i] = (int16_t)(pml->velocity[i] * 8.0f);

    for (int i = 0; i < 3; i++) {
        if (pml->origin[i] >= 0.0f)
            sign[i] = 1;
        else
            sign[i] = -1;
        pm->s.origin[i] = (int16_t)(pml->origin[i] * 8.0f);
        if (pm->s.origin[i] * 0.125f == pml->origin[i])
            sign[i] = 0;
    }

    VectorCopy(pm->s.origin, base);

    for (int j = 0; j < 8; j++) {
        int bits = jitterbits[j];
        VectorCopy(base, pm->s.origin);
        for (int i = 0; i < 3; i++) {
            if (bits & (1 << i))
                pm->s.origin[i] += (int16_t)sign[i];
        }
        if (sin_pm_good_position(pm, pml))
            return;
    }

    VectorCopy(pml->previous_origin, pm->s.origin);
}

void Sin_Pmove(sin_pmove_t *pm)
{
    if (!pm || !pm->trace || !pm->pointcontents)
        return;

    sin_pml_t pml;
    memset(&pml, 0, sizeof(pml));

    pm->numtouch = 0;
    pm->onladder = 0;
    VectorClear(pm->viewangles);
    pm->viewheight = SIN_STAND_EYE_HEIGHT;
    pm->groundentity = NULL;
    pm->watertype = 0;
    pm->waterlevel = 0;

    for (int i = 0; i < 3; i++) {
        pml.origin[i] = pm->s.origin[i] * 0.125f;
        pml.velocity[i] = pm->s.velocity[i] * 0.125f;
        pml.previous_origin[i] = pm->s.origin[i];
    }

    sin_pm_gravity_vector(&pm->s, pml.gravity_dir, &pml.gravity_mag);

    pml.frametime = pm->cmd.msec * 0.001f;
    if (pml.frametime > 0.25f)
        pml.frametime = 0.25f;

    sin_pm_clamp_angles(pm, &pml);

    if (pm->s.pm_type == SIN_PM_SPECTATOR || (pm->s.pm_flags & SIN_PMF_OLDNOCLIP)) {
        pm->mins[0] = -16.0f; pm->mins[1] = -16.0f; pm->mins[2] = 0.0f;
        pm->maxs[0] =  16.0f; pm->maxs[1] =  16.0f; pm->maxs[2] = SIN_STAND_HEIGHT;
        sin_pm_fly_move(pm, &pml, false);
        sin_pm_snap_position(pm, &pml);
        return;
    }

    if (pm->s.pm_type == SIN_PM_FREEZE ||
        pm->s.pm_type == SIN_PM_LOCKVIEW ||
        pm->s.pm_type == SIN_PM_MOVECAPTURED ||
        pm->s.pm_type == SIN_PM_ATTACHVIEW ||
        pm->s.pm_type == SIN_PM_INVEHICLE ||
        pm->s.pm_type == SIN_PM_INVEHICLE_ZOOM) {
        sin_pm_check_duck(pm, &pml);
        return;
    }

    if (pm->s.pm_type >= SIN_PM_DEAD && pm->s.pm_type <= SIN_PM_GIB) {
        pm->cmd.forwardmove = 0;
        pm->cmd.sidemove = 0;
        pm->cmd.upmove = 0;
    }

    sin_pm_check_duck(pm, &pml);

    if (pm->snapinitial) {
        for (int i = 0; i < 3; i++)
            pml.origin[i] = pm->s.origin[i] * 0.125f;
    }

    sin_pm_categorize_position(pm, &pml);

    if (pm->s.pm_time) {
        int msec = pm->cmd.msec >> 3;
        if (!msec)
            msec = 1;
        if (msec >= pm->s.pm_time) {
            pm->s.pm_flags &= ~(SIN_PMF_TIME_WATERJUMP | SIN_PMF_TIME_LAND | SIN_PMF_TIME_TELEPORT);
            pm->s.pm_time = 0;
        } else {
            pm->s.pm_time = (byte)(pm->s.pm_time - msec);
        }
    }

    if (pm->s.pm_flags & SIN_PMF_TIME_TELEPORT) {
        /* hold position during teleport pause */
    } else if (pm->s.pm_flags & SIN_PMF_TIME_WATERJUMP) {
        pml.velocity[2] -= pml.gravity_mag * pml.frametime;
        if (pml.velocity[2] < 0.0f) {
            pm->s.pm_flags &= ~(SIN_PMF_TIME_WATERJUMP | SIN_PMF_TIME_LAND | SIN_PMF_TIME_TELEPORT);
            pm->s.pm_time = 0;
        }
        sin_pm_step_slide_move(pm, &pml);
    } else {
        sin_pm_check_jump(pm, &pml);
        sin_pm_friction(pm, &pml);

        if (pm->waterlevel >= 2)
            sin_pm_water_move(pm, &pml);
        else {
            vec3_t angles;
            VectorCopy(pm->viewangles, angles);
            if (angles[PITCH] > 180.0f)
                angles[PITCH] -= 360.0f;
            angles[PITCH] /= 3.0f;
            AngleVectors(angles, pml.forward, pml.right, pml.up);
            sin_pm_air_move(pm, &pml);
        }
    }

    sin_pm_check_special_movement(pm, &pml);
    pm->onladder = pml.ladder ? 1 : 0;

    sin_pm_categorize_position(pm, &pml);
    sin_pm_snap_position(pm, &pml);
}
