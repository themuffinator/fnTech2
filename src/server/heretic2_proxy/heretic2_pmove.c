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
 * Clean-room Heretic II server-side player movement (gi.Pmove, slot 34).
 * Operates on the verified 344-byte h2_pmove_t layout using Heretic II's
 * 675 gravity, 18-unit step height, swimming/water checks, and pm->trace /
 * pm->pointcontents callbacks supplied by base/gamex86.dll.
 */

#include "shared/shared.h"
#include "shared/game3_shared.h"
#include "heretic2_proxy.h"
#include "common/math.h"

#include <math.h>
#include <string.h>

#define H2_PM_STOPSPEED     100.0f
#define H2_PM_MAXSPEED      300.0f
#define H2_PM_ACCELERATE    10.0f
#define H2_PM_AIRACCELERATE 1.0f
#define H2_PM_WATERACCEL    10.0f
#define H2_PM_FRICTION      6.0f
#define H2_PM_WATERFRICTION 1.0f
#define H2_PM_WATERSPEED    400.0f
#define H2_PM_STEPSIZE      18.0f
#define H2_PM_MIN_STEP_NORM 0.7f
#define H2_PM_OVERCLIP      1.01f

typedef struct {
    h2_pmove_t  *pm;
    vec3_t      origin;
    vec3_t      velocity;
    vec3_t      forward, right, up;
    float       frametime;
    h2_csurface_t *groundsurface;
    int         groundcontents;
} h2_pml_t;

static void h2_pm_trace(h2_pmove_t *pm, vec3_t start, vec3_t mins, vec3_t maxs,
                        vec3_t end, h2_trace_t *tr)
{
    memset(tr, 0, sizeof(*tr));
    tr->fraction = 1.0f;
    VectorCopy(end, tr->endpos);
    if (pm && pm->trace)
        pm->trace(start, mins, maxs, end, tr);
}

static void h2_pm_add_touch(h2_pmove_t *pm, h2_edict_t *ent)
{
    if (!pm || !ent)
        return;
    for (int i = 0; i < pm->numtouch; i++) {
        if (pm->touchents[i] == ent)
            return;
    }
    if (pm->numtouch < 32)
        pm->touchents[pm->numtouch++] = ent;
}

static void h2_pm_clip_velocity(const vec3_t in, const vec3_t normal, vec3_t out, float overbounce)
{
    float backoff = DotProduct(in, normal) * overbounce;
    for (int i = 0; i < 3; i++) {
        float change = normal[i] * backoff;
        out[i] = in[i] - change;
        if (out[i] > -0.1f && out[i] < 0.1f)
            out[i] = 0.0f;
    }
}

static void h2_pm_step_slide_move_(h2_pml_t *pml)
{
    h2_pmove_t *pm = pml->pm;
    vec3_t planes[5];
    vec3_t primal_velocity;
    int numplanes = 0;
    float time_left = pml->frametime;

    VectorCopy(pml->velocity, primal_velocity);

    for (int bump = 0; bump < 4; bump++) {
        vec3_t end;
        VectorMA(pml->origin, time_left, pml->velocity, end);

        h2_trace_t trace;
        h2_pm_trace(pm, pml->origin, pm->mins, pm->maxs, end, &trace);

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

        h2_pm_add_touch(pm, trace.ent);
        time_left -= time_left * trace.fraction;

        if (numplanes >= 5) {
            VectorClear(pml->velocity);
            break;
        }

        VectorCopy(trace.plane.normal, planes[numplanes]);
        numplanes++;

        int i, j;
        for (i = 0; i < numplanes; i++) {
            h2_pm_clip_velocity(pml->velocity, planes[i], pml->velocity, H2_PM_OVERCLIP);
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
            vec3_t dir;
            CrossProduct(planes[0], planes[1], dir);
            float d = DotProduct(dir, pml->velocity);
            VectorScale(dir, d, pml->velocity);
        }

        if (DotProduct(pml->velocity, primal_velocity) <= 0.0f) {
            VectorClear(pml->velocity);
            break;
        }
    }
}

static void h2_pm_step_slide_move(h2_pml_t *pml)
{
    h2_pmove_t *pm = pml->pm;
    vec3_t start_o, start_v;
    vec3_t down_o, down_v;

    VectorCopy(pml->origin, start_o);
    VectorCopy(pml->velocity, start_v);

    h2_pm_step_slide_move_(pml);

    VectorCopy(pml->origin, down_o);
    VectorCopy(pml->velocity, down_v);

    vec3_t up;
    VectorCopy(start_o, up);
    up[2] += H2_PM_STEPSIZE;

    h2_trace_t trace;
    h2_pm_trace(pm, up, pm->mins, pm->maxs, up, &trace);
    if (trace.allsolid)
        return;

    VectorCopy(up, pml->origin);
    VectorCopy(start_v, pml->velocity);
    h2_pm_step_slide_move_(pml);

    vec3_t down;
    VectorCopy(pml->origin, down);
    down[2] -= H2_PM_STEPSIZE;
    h2_pm_trace(pm, pml->origin, pm->mins, pm->maxs, down, &trace);
    if (!trace.allsolid)
        VectorCopy(trace.endpos, pml->origin);

    VectorCopy(pml->origin, up);
    float down_dist = (down_o[0] - start_o[0]) * (down_o[0] - start_o[0]) +
                      (down_o[1] - start_o[1]) * (down_o[1] - start_o[1]);
    float up_dist = (up[0] - start_o[0]) * (up[0] - start_o[0]) +
                    (up[1] - start_o[1]) * (up[1] - start_o[1]);

    if (down_dist > up_dist || trace.plane.normal[2] < H2_PM_MIN_STEP_NORM) {
        VectorCopy(down_o, pml->origin);
        VectorCopy(down_v, pml->velocity);
        return;
    }

    pml->velocity[2] = down_v[2];
}

static void h2_pm_friction(h2_pml_t *pml)
{
    float *vel = pml->velocity;
    float speed = sqrtf(vel[0] * vel[0] + vel[1] * vel[1] + vel[2] * vel[2]);
    if (speed < 1.0f) {
        vel[0] = 0.0f;
        vel[1] = 0.0f;
        return;
    }

    float drop = 0.0f;
    if (pml->pm->groundentity && !(pml->groundsurface && (pml->groundsurface->flags & SURF_SLICK))) {
        float control = speed < H2_PM_STOPSPEED ? H2_PM_STOPSPEED : speed;
        drop += control * H2_PM_FRICTION * pml->frametime;
    }

    if (pml->pm->waterlevel)
        drop += speed * H2_PM_WATERFRICTION * (float)pml->pm->waterlevel * pml->frametime;

    float newspeed = speed - drop;
    if (newspeed < 0.0f)
        newspeed = 0.0f;
    newspeed /= speed;

    vel[0] *= newspeed;
    vel[1] *= newspeed;
    vel[2] *= newspeed;
}

static void h2_pm_accelerate(h2_pml_t *pml, const vec3_t wishdir, float wishspeed, float accel)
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

static void h2_pm_categorize_position(h2_pml_t *pml)
{
    h2_pmove_t *pm = pml->pm;
    vec3_t point;

    point[0] = pml->origin[0];
    point[1] = pml->origin[1];
    point[2] = pml->origin[2] - 0.25f;

    if (pml->velocity[2] > 180.0f) {
        pm->s.pm_flags &= (uint8_t)~PMF_ON_GROUND;
        pm->groundentity = NULL;
    } else {
        h2_trace_t trace;
        h2_pm_trace(pm, pml->origin, pm->mins, pm->maxs, point, &trace);
        pml->groundsurface = trace.surface;
        pml->groundcontents = trace.contents;
        pm->groundsurface = trace.surface;
        pm->groundcontents = trace.contents;

        if (!trace.ent || (trace.plane.normal[2] < H2_PM_MIN_STEP_NORM && !trace.startsolid)) {
            pm->groundentity = NULL;
            pm->s.pm_flags &= (uint8_t)~PMF_ON_GROUND;
        } else {
            pm->groundentity = trace.ent;
            pm->s.pm_flags |= PMF_ON_GROUND;
            h2_pm_add_touch(pm, trace.ent);
        }
    }

    pm->waterlevel = 0;
    pm->watertype = 0;

    if (!pm->pointcontents)
        return;

    point[0] = pml->origin[0];
    point[1] = pml->origin[1];
    point[2] = pml->origin[2] + pm->mins[2] + 1.0f;
    int cont = pm->pointcontents(point);
    if (cont & MASK_WATER) {
        pm->watertype = cont;
        pm->waterlevel = 1;
        point[2] = pml->origin[2];
        if (pm->pointcontents(point) & MASK_WATER) {
            pm->waterlevel = 2;
            point[2] = pml->origin[2] + pm->viewheight;
            if (pm->pointcontents(point) & MASK_WATER)
                pm->waterlevel = 3;
        }
    }
}

void Heretic2_Pmove(void *pmove_raw, int server)
{
    (void)server;
    h2_pmove_t *pm = (h2_pmove_t *)pmove_raw;
    if (!pm)
        return;

    h2_pml_t pml;
    memset(&pml, 0, sizeof(pml));
    pml.pm = pm;

    pm->numtouch = 0;
    pm->groundentity = NULL;
    pm->watertype = 0;
    pm->waterlevel = 0;

    for (int i = 0; i < 3; i++) {
        pml.origin[i] = pm->s.origin[i] * 0.125f;
        pml.velocity[i] = pm->s.velocity[i] * 0.125f;
    }

    if (pm->s.pm_type == G3PM_FREEZE)
        return;

    pml.frametime = (float)pm->cmd.msec * 0.001f;
    if (pml.frametime <= 0.0f)
        pml.frametime = 0.001f;
    if (pml.frametime > 0.25f)
        pml.frametime = 0.25f;

    /* Clamp viewangles from usercmd + delta_angles */
    for (int i = 0; i < 3; i++) {
        int16_t cmd_ang = pm->cmd.angles[i];
        int16_t delta_ang = pm->s.delta_angles[i];
        pm->viewangles[i] = SHORT2ANGLE((int)cmd_ang + (int)delta_ang);
    }
    if (pm->viewangles[PITCH] > 89.0f && pm->viewangles[PITCH] < 180.0f)
        pm->viewangles[PITCH] = 89.0f;
    else if (pm->viewangles[PITCH] < 271.0f && pm->viewangles[PITCH] >= 180.0f)
        pm->viewangles[PITCH] = 271.0f;

    AngleVectors(pm->viewangles, pml.forward, pml.right, pml.up);

    if (pm->s.pm_type == G3PM_SPECTATOR) {
        /* Noclip / spectator fly move */
        float fmove = (float)pm->cmd.forwardmove;
        float smove = (float)pm->cmd.sidemove;
        float umove = (float)pm->cmd.upmove;
        vec3_t wishvel;
        for (int i = 0; i < 3; i++)
            wishvel[i] = pml.forward[i] * fmove + pml.right[i] * smove;
        wishvel[2] += umove;
        VectorMA(pml.origin, pml.frametime, wishvel, pml.origin);
        VectorCopy(wishvel, pml.velocity);
        goto finish;
    }

    h2_pm_categorize_position(&pml);

    /* Apply friction and acceleration */
    h2_pm_friction(&pml);

    float fmove = (float)pm->cmd.forwardmove;
    float smove = (float)pm->cmd.sidemove;
    float umove = (float)pm->cmd.upmove;

    if (pm->waterlevel >= 2) {
        vec3_t wishvel;
        for (int i = 0; i < 3; i++)
            wishvel[i] = pml.forward[i] * fmove + pml.right[i] * smove;
        if (!fmove && !smove && !umove)
            wishvel[2] -= 60.0f;
        else
            wishvel[2] += umove;

        vec3_t wishdir;
        VectorCopy(wishvel, wishdir);
        float wishspeed = VectorNormalize(wishdir);
        if (wishspeed > H2_PM_WATERSPEED)
            wishspeed = H2_PM_WATERSPEED;
        wishspeed *= 0.5f;

        h2_pm_accelerate(&pml, wishdir, wishspeed, H2_PM_WATERACCEL);
        h2_pm_step_slide_move(&pml);
    } else {
        vec3_t flat_fwd, flat_right;
        VectorCopy(pml.forward, flat_fwd);
        VectorCopy(pml.right, flat_right);
        flat_fwd[2] = 0.0f;
        flat_right[2] = 0.0f;
        VectorNormalize(flat_fwd);
        VectorNormalize(flat_right);

        vec3_t wishvel;
        for (int i = 0; i < 2; i++)
            wishvel[i] = flat_fwd[i] * fmove + flat_right[i] * smove;
        wishvel[2] = 0.0f;

        vec3_t wishdir;
        VectorCopy(wishvel, wishdir);
        float wishspeed = VectorNormalize(wishdir);
        float maxspeed = H2_PM_MAXSPEED;
        if (pm->cmd.buttons & H2_BUTTON_CREEP)
            maxspeed *= 0.45f;
        if (wishspeed > maxspeed)
            wishspeed = maxspeed;

        if (pm->groundentity) {
            pml.velocity[2] = 0.0f;
            h2_pm_accelerate(&pml, wishdir, wishspeed, H2_PM_ACCELERATE);
            if (umove >= 10.0f && !(pm->s.pm_flags & PMF_JUMP_HELD)) {
                pm->groundentity = NULL;
                pm->s.pm_flags &= (uint8_t)~PMF_ON_GROUND;
                pm->s.pm_flags |= PMF_JUMP_HELD;
                pml.velocity[2] = 270.0f;
            } else if (umove < 10.0f) {
                pm->s.pm_flags &= (uint8_t)~PMF_JUMP_HELD;
            }
            if (pml.velocity[0] != 0.0f || pml.velocity[1] != 0.0f || pml.velocity[2] != 0.0f)
                h2_pm_step_slide_move(&pml);
        } else {
            if (umove < 10.0f)
                pm->s.pm_flags &= (uint8_t)~PMF_JUMP_HELD;
            h2_pm_accelerate(&pml, wishdir, wishspeed, H2_PM_AIRACCELERATE);
            float grav = pm->s.gravity ? (float)pm->s.gravity : (float)H2_DEFAULT_GRAVITY;
            pml.velocity[2] -= grav * pml.frametime;
            h2_pm_step_slide_move(&pml);
        }
    }

    h2_pm_categorize_position(&pml);

finish:
    for (int i = 0; i < 3; i++) {
        pm->s.origin[i] = (int16_t)Q_clip((int)lroundf(pml.origin[i] * 8.0f), -32768, 32767);
        pm->s.velocity[i] = (int16_t)Q_clip((int)lroundf(pml.velocity[i] * 8.0f), -32768, 32767);
    }
}
