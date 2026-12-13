/*
===========================================================================
Copyright (C) 1997-2001 Id Software, Inc.
Copyright (C) 2026 fnTech2 contributors

Clean-room Kingpin: Life of Crime player movement (Pmove) implementation,
derived from the GPL-2.0-or-later Quake II pmove baseline with Kingpin's
documented standing/crouching heights, surface footstep classification,
runscale speed multiplier, wall_collision detection, jetpack, and vehicle
movement modes.

This file is part of fnTech2.

fnTech2 is free software; you can redistribute it and/or modify it under the
terms of the GNU General Public License as published by the Free Software
Foundation; either version 2 of the License, or (at your option) any later
version.
===========================================================================
*/

#include "shared/shared.h"
#include "shared/kingpin_game.h"
#include "common/math.h"

#include <math.h>
#include <string.h>

#define KP_STEPSIZE         18.0f
#define KP_MIN_STEP_NORMAL  0.7f
#define KP_MAX_CLIP_PLANES  5
#define KP_STOP_EPSILON     0.1f

static const float kp_pm_stopspeed      = 100.0f;
static const float kp_pm_maxspeed       = 300.0f;
static const float kp_pm_duckspeed      = 100.0f;
static const float kp_pm_accelerate     = 10.0f;
static const float kp_pm_wateraccelerate = 10.0f;
static const float kp_pm_friction       = 6.0f;
static const float kp_pm_waterfriction  = 1.0f;
static const float kp_pm_waterspeed     = 400.0f;

typedef struct {
    kp_pmove_t      *pm;
    vec3_t          origin;
    vec3_t          velocity;
    vec3_t          forward, right, up;
    float           frametime;
    kp_csurface_t   *groundsurface;
    kp_cplane_t     groundplane;
    int32_t         groundcontents;
    vec3_t          previous_origin;
    bool            ladder;
    float           airaccelerate;
} kp_pml_t;

static float kp_runscale_factor(uint8_t runscale)
{
    if (runscale == 0u || runscale == 128u) {
        return 1.0f;
    }
    float f = 1.0f + ((float)runscale - 128.0f) / 127.0f;
    return Q_clipf(f, 0.1f, 2.0f);
}

static bool kp_is_vehicle(int32_t pm_type)
{
    return pm_type == KP_PM_HOVERCAR ||
           pm_type == KP_PM_HOVERCAR_GROUND ||
           pm_type == KP_PM_BIKE;
}

static void kp_clip_velocity(const vec3_t in, const vec3_t normal, vec3_t out, float overbounce)
{
    float backoff = DotProduct(in, normal) * overbounce;
    for (int i = 0; i < 3; i++) {
        float change = normal[i] * backoff;
        out[i] = in[i] - change;
        if (out[i] > -KP_STOP_EPSILON && out[i] < KP_STOP_EPSILON) {
            out[i] = 0.0f;
        }
    }
}

static void kp_step_slide_move_(kp_pml_t *pml)
{
    kp_pmove_t *pm = pml->pm;
    int numbumps = 4;
    vec3_t primal_velocity;
    VectorCopy(pml->velocity, primal_velocity);

    int numplanes = 0;
    vec3_t planes[KP_MAX_CLIP_PLANES];
    float time_left = pml->frametime;

    for (int bumpcount = 0; bumpcount < numbumps; bumpcount++) {
        vec3_t end;
        for (int i = 0; i < 3; i++) {
            end[i] = pml->origin[i] + time_left * pml->velocity[i];
        }

        kp_trace_t trace = pm->trace(pml->origin, pm->mins, pm->maxs, end);
        if (trace.allsolid) {
            pml->velocity[2] = 0.0f;
            return;
        }

        if (trace.fraction > 0.0f) {
            VectorCopy(trace.endpos, pml->origin);
            numplanes = 0;
        }

        if (trace.fraction == 1.0f) {
            break;
        }

        if (pm->numtouch < KP_MAXTOUCH && trace.ent) {
            pm->touchents[pm->numtouch++] = trace.ent;
        }

        if (fabsf(trace.plane.normal[2]) < 0.7f) {
            pm->wall_collision = 1;
        }

        time_left -= time_left * trace.fraction;

        if (numplanes >= KP_MAX_CLIP_PLANES) {
            VectorClear(pml->velocity);
            break;
        }

        VectorCopy(trace.plane.normal, planes[numplanes]);
        numplanes++;

        int i, j;
        for (i = 0; i < numplanes; i++) {
            kp_clip_velocity(pml->velocity, planes[i], pml->velocity, 1.01f);
            for (j = 0; j < numplanes; j++) {
                if (j != i && DotProduct(pml->velocity, planes[j]) < 0.0f) {
                    break;
                }
            }
            if (j == numplanes) {
                break;
            }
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

    if (pm->s.pm_time) {
        VectorCopy(primal_velocity, pml->velocity);
    }
}

static void kp_step_slide_move(kp_pml_t *pml)
{
    kp_pmove_t *pm = pml->pm;
    vec3_t start_o, start_v, down_o, down_v;
    VectorCopy(pml->origin, start_o);
    VectorCopy(pml->velocity, start_v);

    kp_step_slide_move_(pml);

    VectorCopy(pml->origin, down_o);
    VectorCopy(pml->velocity, down_v);

    vec3_t up;
    VectorCopy(start_o, up);
    up[2] += KP_STEPSIZE;

    kp_trace_t trace = pm->trace(up, pm->mins, pm->maxs, up);
    if (trace.allsolid) {
        return;
    }

    VectorCopy(up, pml->origin);
    VectorCopy(start_v, pml->velocity);

    kp_step_slide_move_(pml);

    vec3_t down;
    VectorCopy(pml->origin, down);
    down[2] -= KP_STEPSIZE;
    trace = pm->trace(pml->origin, pm->mins, pm->maxs, down);
    if (!trace.allsolid) {
        VectorCopy(trace.endpos, pml->origin);
    }

    VectorCopy(pml->origin, up);
    float down_dist = (down_o[0] - start_o[0]) * (down_o[0] - start_o[0]) +
                      (down_o[1] - start_o[1]) * (down_o[1] - start_o[1]);
    float up_dist = (up[0] - start_o[0]) * (up[0] - start_o[0]) +
                    (up[1] - start_o[1]) * (up[1] - start_o[1]);

    if (down_dist > up_dist || trace.plane.normal[2] < KP_MIN_STEP_NORMAL) {
        VectorCopy(down_o, pml->origin);
        VectorCopy(down_v, pml->velocity);
        return;
    }
    pml->velocity[2] = down_v[2];
}

static void kp_friction(kp_pml_t *pml)
{
    kp_pmove_t *pm = pml->pm;
    float *vel = pml->velocity;
    float speed = sqrtf(vel[0] * vel[0] + vel[1] * vel[1] + vel[2] * vel[2]);
    if (speed < 1.0f) {
        vel[0] = 0.0f;
        vel[1] = 0.0f;
        return;
    }

    float drop = 0.0f;
    if ((pm->groundentity && pml->groundsurface && !(pml->groundsurface->flags & SURF_SLICK)) || pml->ladder) {
        float friction = kp_pm_friction;
        if (kp_is_vehicle(pm->s.pm_type)) {
            friction *= 0.1f;
            if (pm->s.pm_type != KP_PM_BIKE && speed > 1000.0f) {
                friction *= 0.3f;
            }
        }
        float control = speed < kp_pm_stopspeed ? kp_pm_stopspeed : speed;
        drop += control * friction * pml->frametime;
    }

    if (pm->waterlevel >= 2 && !pml->ladder) {
        drop += speed * kp_pm_waterfriction * (float)pm->waterlevel * pml->frametime;
    } else if (pm->s.pm_type == KP_PM_NORMAL_WITH_JETPACK) {
        drop += 2.0f * speed * kp_pm_waterfriction * pml->frametime;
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

static void kp_accelerate(kp_pml_t *pml, vec3_t wishdir, float wishspeed, float accel)
{
    kp_pmove_t *pm = pml->pm;
    if (pm->s.pm_type == KP_PM_CAR) {
        return;
    }

    if (pm->s.pm_type == KP_PM_HOVERCAR ||
        pm->s.pm_type == KP_PM_HOVERCAR_GROUND ||
        (pm->s.pm_type == KP_PM_BIKE && pm->cmd.forwardmove >= 0)) {
        wishspeed *= 2.0f;
        accel *= (VectorLength(pml->velocity) / (2.0f * kp_pm_maxspeed) * 0.08f + 0.02f);
        if (pm->s.pm_type == KP_PM_BIKE) {
            accel *= 0.75f;
        }
    }

    if ((pm->s.pm_type != KP_PM_HOVERCAR_GROUND && pm->s.pm_type != KP_PM_BIKE) || pm->groundentity) {
        float currentspeed = DotProduct(pml->velocity, wishdir);
        float addspeed = wishspeed - currentspeed;
        if (addspeed > 0.0f) {
            float accelspeed = accel * pml->frametime * wishspeed;
            if (accelspeed > addspeed) {
                accelspeed = addspeed;
            }
            for (int i = 0; i < 3; i++) {
                pml->velocity[i] += accelspeed * wishdir[i];
            }
        }
    }

    if ((((pm->s.pm_type == KP_PM_HOVERCAR || pm->s.pm_type == KP_PM_HOVERCAR_GROUND) && pm->cmd.forwardmove > 0) ||
         pm->s.pm_type == KP_PM_BIKE) && VectorLength(pml->velocity) > 0.0f) {
        vec3_t v, v2;
        VectorCopy(pml->velocity, v);
        float len = VectorNormalize(v);
        float t = (pm->s.pm_type == KP_PM_BIKE && pm->groundentity) ? 1.0f : 2.0f * pml->frametime;
        float dp = DotProduct(pml->forward, v);
        if (wishdir[0] == 0.0f && wishdir[1] == 0.0f) {
            VectorScale(pml->forward, dp > 0.0f ? t : -t, v2);
        } else if (dp > 0.0f) {
            VectorScale((pm->cmd.forwardmove < 0 ? pml->forward : wishdir), t, v2);
        } else {
            return;
        }
        VectorMA(v2, 1.0f - t, v, v2);
        VectorNormalize(v2);
        VectorScale(v2, len, pml->velocity);
    }
}

static void kp_air_accelerate(kp_pml_t *pml, const vec3_t wishdir, float wishspeed, float accel)
{
    float wishspd = wishspeed;
    if (wishspd > 30.0f) {
        wishspd = 30.0f;
    }
    float currentspeed = DotProduct(pml->velocity, wishdir);
    float addspeed = wishspd - currentspeed;
    if (addspeed <= 0.0f) {
        return;
    }
    float accelspeed = accel * wishspeed * pml->frametime;
    if (accelspeed > addspeed) {
        accelspeed = addspeed;
    }
    for (int i = 0; i < 3; i++) {
        pml->velocity[i] += accelspeed * wishdir[i];
    }
}

static void kp_add_current(kp_pml_t *pml, vec3_t wishvel)
{
    kp_pmove_t *pm = pml->pm;
    if (pml->ladder && fabsf(pml->velocity[2]) <= 200.0f) {
        if ((pm->viewangles[PITCH] <= -15.0f) && (pm->cmd.forwardmove > 0)) {
            wishvel[2] = 200.0f;
        } else if ((pm->viewangles[PITCH] >= 15.0f) && (pm->cmd.forwardmove > 0)) {
            wishvel[2] = -200.0f;
        } else if (pm->cmd.upmove > 0) {
            wishvel[2] = 200.0f;
        } else if (pm->cmd.upmove < 0) {
            wishvel[2] = -200.0f;
        } else {
            wishvel[2] = 0.0f;
        }

        if (wishvel[0] < -25.0f) wishvel[0] = -25.0f;
        else if (wishvel[0] > 25.0f) wishvel[0] = 25.0f;
        if (wishvel[1] < -25.0f) wishvel[1] = -25.0f;
        else if (wishvel[1] > 25.0f) wishvel[1] = 25.0f;
    }

    if (pm->watertype & MASK_CURRENT) {
        vec3_t v;
        VectorClear(v);
        if (pm->watertype & CONTENTS_CURRENT_0)    v[0] += 1.0f;
        if (pm->watertype & CONTENTS_CURRENT_90)   v[1] += 1.0f;
        if (pm->watertype & CONTENTS_CURRENT_180)  v[0] -= 1.0f;
        if (pm->watertype & CONTENTS_CURRENT_270)  v[1] -= 1.0f;
        if (pm->watertype & CONTENTS_CURRENT_UP)   v[2] += 1.0f;
        if (pm->watertype & CONTENTS_CURRENT_DOWN) v[2] -= 1.0f;

        float s = kp_pm_waterspeed;
        if (pm->waterlevel == 1 && pm->groundentity) {
            s *= 0.5f;
        }
        VectorMA(wishvel, s, v, wishvel);
    }

    if (pm->groundentity) {
        vec3_t v;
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

static void kp_water_move(kp_pml_t *pml)
{
    kp_pmove_t *pm = pml->pm;
    vec3_t wishvel;
    for (int i = 0; i < 3; i++) {
        wishvel[i] = pml->forward[i] * pm->cmd.forwardmove + pml->right[i] * pm->cmd.sidemove;
    }

    if (!pm->cmd.forwardmove && !pm->cmd.sidemove && !pm->cmd.upmove) {
        wishvel[2] -= 60.0f;
    } else {
        wishvel[2] += pm->cmd.upmove;
    }

    kp_add_current(pml, wishvel);

    vec3_t wishdir;
    VectorCopy(wishvel, wishdir);
    float wishspeed = VectorNormalize(wishdir);
    float maxspeed = kp_pm_maxspeed * kp_runscale_factor(pm->s.runscale);
    if (wishspeed > maxspeed) {
        VectorScale(wishvel, maxspeed / wishspeed, wishvel);
        wishspeed = maxspeed;
    }
    wishspeed *= 0.5f;

    kp_accelerate(pml, wishdir, wishspeed, kp_pm_wateraccelerate);
    kp_step_slide_move(pml);
}

static void kp_air_move(kp_pml_t *pml)
{
    kp_pmove_t *pm = pml->pm;
    float fmove = (float)pm->cmd.forwardmove;
    float smove = (float)pm->cmd.sidemove;

    vec3_t wishvel;
    for (int i = 0; i < 2; i++) {
        wishvel[i] = pml->forward[i] * fmove + pml->right[i] * smove;
    }
    wishvel[2] = 0.0f;

    if (pm->s.pm_type == KP_PM_HOVERCAR) {
        wishvel[2] = (float)pm->cmd.upmove;
    }

    kp_add_current(pml, wishvel);

    vec3_t wishdir;
    VectorCopy(wishvel, wishdir);
    float wishspeed = VectorNormalize(wishdir);

    float base_max = (pm->s.pm_flags & PMF_DUCKED) ? kp_pm_duckspeed : kp_pm_maxspeed;
    float maxspeed = base_max * kp_runscale_factor(pm->s.runscale);
    if (pm->s.pm_type == KP_PM_BIKE || pm->s.pm_type == KP_PM_HOVERCAR || pm->s.pm_type == KP_PM_HOVERCAR_GROUND) {
        maxspeed *= 2.0f;
    }
    if (wishspeed > maxspeed) {
        VectorScale(wishvel, maxspeed / wishspeed, wishvel);
        wishspeed = maxspeed;
    }

    if (pml->ladder) {
        kp_accelerate(pml, wishdir, wishspeed, kp_pm_accelerate);
        if (!wishvel[2]) {
            if (pml->velocity[2] > 0.0f) {
                pml->velocity[2] -= pm->s.gravity * pml->frametime;
                if (pml->velocity[2] < 0.0f) pml->velocity[2] = 0.0f;
            } else {
                pml->velocity[2] += pm->s.gravity * pml->frametime;
                if (pml->velocity[2] > 0.0f) pml->velocity[2] = 0.0f;
            }
        }
        kp_step_slide_move(pml);
    } else if (pm->groundentity) {
        pml->velocity[2] = 0.0f;
        kp_accelerate(pml, wishdir, wishspeed, kp_pm_accelerate);
        if (pm->s.gravity > 0) {
            pml->velocity[2] = 0.0f;
        } else {
            pml->velocity[2] -= pm->s.gravity * pml->frametime;
        }
        if (!pml->velocity[0] && !pml->velocity[1]) {
            return;
        }
        kp_step_slide_move(pml);
    } else {
        if (pm->s.pm_type == KP_PM_NORMAL_WITH_JETPACK) {
            kp_accelerate(pml, wishdir, wishspeed, kp_pm_accelerate * 0.5f);
            if (pm->cmd.upmove > 0) {
                pml->velocity[2] += (float)pm->s.gravity * 1.5f * pml->frametime;
                if (pml->velocity[2] > 300.0f) pml->velocity[2] = 300.0f;
            }
        } else if (pml->airaccelerate > 0.0f) {
            kp_air_accelerate(pml, wishdir, wishspeed, pml->airaccelerate);
        } else {
            kp_accelerate(pml, wishdir, wishspeed, 1.0f);
        }
        if (pm->s.pm_type != KP_PM_HOVERCAR) {
            pml->velocity[2] -= pm->s.gravity * pml->frametime;
        }
        kp_step_slide_move(pml);
    }
}

static void kp_classify_footstep(kp_pmove_t *pm, const kp_csurface_t *surf)
{
    pm->footsteptype = 0;
    if (!surf) {
        return;
    }
    uint32_t f = (uint32_t)surf->flags;
    if (!(f & KP_SURF_CONCRETE)) {
        if (f & KP_SURF_FABRIC)       pm->footsteptype = 1;
        else if (f & KP_SURF_GRAVEL)  pm->footsteptype = 2;
        else if (f & KP_SURF_METAL)   pm->footsteptype = 3;
        else if (f & KP_SURF_METAL_L) pm->footsteptype = 4;
        else if (f & KP_SURF_SNOW)    pm->footsteptype = 5;
        else if (f & KP_SURF_TILE)    pm->footsteptype = 6;
        else if (f & KP_SURF_WOOD)    pm->footsteptype = 7;
        else if (f & KP_SURF_WATER)   pm->footsteptype = 8;
    }
}

static void kp_categorize_position(kp_pml_t *pml)
{
    kp_pmove_t *pm = pml->pm;
    vec3_t point;
    point[0] = pml->origin[0];
    point[1] = pml->origin[1];
    point[2] = pml->origin[2] - 0.25f;

    float ground_vel_limit = (pm->s.pm_type == KP_PM_HOVERCAR_GROUND || pm->s.pm_type == KP_PM_BIKE) ? 360.0f : 180.0f;
    if (pml->velocity[2] > ground_vel_limit) {
        pm->s.pm_flags &= ~PMF_ON_GROUND;
        pm->groundentity = NULL;
        pm->footsteptype = 0;
    } else {
        kp_trace_t trace = pm->trace(pml->origin, pm->mins, pm->maxs, point);
        pml->groundplane = trace.plane;
        pml->groundsurface = trace.surface;
        pml->groundcontents = trace.contents;
        kp_classify_footstep(pm, trace.surface);

        if (!trace.ent || (trace.plane.normal[2] < KP_MIN_STEP_NORMAL && !trace.startsolid)) {
            pm->groundentity = NULL;
            pm->s.pm_flags &= ~PMF_ON_GROUND;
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
                    if (pml->velocity[2] < -400.0f) {
                        pm->s.pm_time = 25;
                    } else {
                        pm->s.pm_time = 18;
                    }
                }
            }
        }

        if (pm->numtouch < KP_MAXTOUCH && trace.ent) {
            pm->touchents[pm->numtouch++] = trace.ent;
        }
    }

    // Waterlevel
    pm->waterlevel = 0;
    pm->watertype = 0;

    float sample2 = pm->viewheight - pm->mins[2];
    float sample1 = sample2 * 0.5f;

    point[2] = pml->origin[2] + pm->mins[2] + 1.0f;
    int32_t cont = pm->pointcontents(point);
    if (cont & MASK_WATER) {
        pm->watertype = cont;
        pm->waterlevel = 1;
        pm->footsteptype = 8;
        point[2] = pml->origin[2] + pm->mins[2] + sample1;
        cont = pm->pointcontents(point);
        if (cont & MASK_WATER) {
            pm->waterlevel = 2;
            point[2] = pml->origin[2] + pm->mins[2] + sample2;
            cont = pm->pointcontents(point);
            if (cont & MASK_WATER) {
                pm->waterlevel = 3;
            }
        }
    }
}

static void kp_check_jump(kp_pml_t *pml)
{
    kp_pmove_t *pm = pml->pm;
    if (pm->s.pm_flags & PMF_TIME_LAND) {
        return;
    }
    if (pm->cmd.upmove < 10) {
        pm->s.pm_flags &= ~PMF_JUMP_HELD;
        return;
    }
    if (pm->s.pm_flags & PMF_JUMP_HELD) {
        return;
    }
    if (pm->s.pm_type == KP_PM_DEAD) {
        return;
    }
    if (pm->waterlevel >= 2) {
        pm->groundentity = NULL;
        if (pml->velocity[2] <= -300.0f) {
            return;
        }
        if (pm->watertype == CONTENTS_WATER)      pml->velocity[2] = 100.0f;
        else if (pm->watertype == CONTENTS_SLIME) pml->velocity[2] = 80.0f;
        else                                      pml->velocity[2] = 50.0f;
        return;
    }
    if (!pm->groundentity) {
        return;
    }

    pm->s.pm_flags |= PMF_JUMP_HELD;
    pm->groundentity = NULL;
    pml->velocity[2] += 270.0f;
    if (pml->velocity[2] < 270.0f) {
        pml->velocity[2] = 270.0f;
    }
}

static void kp_check_special_movement(kp_pml_t *pml)
{
    kp_pmove_t *pm = pml->pm;
    if (pm->s.pm_time) {
        return;
    }

    pml->ladder = false;

    vec3_t flatforward = { pml->forward[0], pml->forward[1], 0.0f };
    VectorNormalize(flatforward);

    vec3_t spot;
    VectorMA(pml->origin, 1.0f, flatforward, spot);
    kp_trace_t trace = pm->trace(pml->origin, pm->mins, pm->maxs, spot);
    if (trace.fraction < 1.0f && (trace.contents & CONTENTS_LADDER)) {
        pml->ladder = true;
    }

    if (pm->waterlevel != 2) {
        return;
    }

    VectorMA(pml->origin, 30.0f, flatforward, spot);
    spot[2] += 4.0f;
    int32_t cont = pm->pointcontents(spot);
    if (!(cont & CONTENTS_SOLID)) {
        return;
    }
    spot[2] += 16.0f;
    cont = pm->pointcontents(spot);
    if (cont) {
        return;
    }

    VectorScale(flatforward, 50.0f, pml->velocity);
    pml->velocity[2] = 350.0f;
    pm->s.pm_flags |= PMF_TIME_WATERJUMP;
    pm->s.pm_time = 255;
}

static void kp_fly_move(kp_pml_t *pml, bool doclip)
{
    kp_pmove_t *pm = pml->pm;
    pm->viewheight = 36.0f;

    float speed = VectorLength(pml->velocity);
    if (speed < 1.0f) {
        VectorClear(pml->velocity);
    } else {
        float friction = kp_pm_friction * 1.5f;
        float control = speed < kp_pm_stopspeed ? kp_pm_stopspeed : speed;
        float drop = control * friction * pml->frametime;
        float newspeed = speed - drop;
        if (newspeed < 0.0f) newspeed = 0.0f;
        newspeed /= speed;
        VectorScale(pml->velocity, newspeed, pml->velocity);
    }

    float fmove = (float)pm->cmd.forwardmove;
    float smove = (float)pm->cmd.sidemove;
    VectorNormalize(pml->forward);
    VectorNormalize(pml->right);

    vec3_t wishvel;
    for (int i = 0; i < 3; i++) {
        wishvel[i] = pml->forward[i] * fmove + pml->right[i] * smove;
    }
    wishvel[2] += (float)pm->cmd.upmove;

    vec3_t wishdir;
    VectorCopy(wishvel, wishdir);
    float wishspeed = VectorNormalize(wishdir);
    float maxspeed = kp_pm_maxspeed * kp_runscale_factor(pm->s.runscale);
    if (wishspeed > maxspeed) {
        VectorScale(wishvel, maxspeed / wishspeed, wishvel);
        wishspeed = maxspeed;
    }

    float currentspeed = DotProduct(pml->velocity, wishdir);
    float addspeed = wishspeed - currentspeed;
    if (addspeed > 0.0f) {
        float accelspeed = kp_pm_accelerate * pml->frametime * wishspeed;
        if (accelspeed > addspeed) {
            accelspeed = addspeed;
        }
        for (int i = 0; i < 3; i++) {
            pml->velocity[i] += accelspeed * wishdir[i];
        }
    }

    if (doclip) {
        vec3_t end;
        for (int i = 0; i < 3; i++) {
            end[i] = pml->origin[i] + pml->frametime * pml->velocity[i];
        }
        kp_trace_t trace = pm->trace(pml->origin, pm->mins, pm->maxs, end);
        VectorCopy(trace.endpos, pml->origin);
    } else {
        VectorMA(pml->origin, pml->frametime, pml->velocity, pml->origin);
    }
}

static void kp_check_duck(kp_pml_t *pml)
{
    kp_pmove_t *pm = pml->pm;
    pm->mins[0] = -16.0f;
    pm->mins[1] = -16.0f;
    pm->maxs[0] = 16.0f;
    pm->maxs[1] = 16.0f;

    if (pm->s.pm_type == KP_PM_GIB) {
        pm->mins[2] = 0.0f;
        pm->maxs[2] = 16.0f;
        pm->viewheight = 8.0f;
        return;
    }

    pm->mins[2] = -24.0f;

    if (kp_is_vehicle(pm->s.pm_type)) {
        pm->mins[0] = -32.0f;
        pm->mins[1] = -32.0f;
        pm->mins[2] = -2.0f;
        pm->maxs[0] = 32.0f;
        pm->maxs[1] = 32.0f;
        pm->maxs[2] = 48.0f;
        pm->viewheight = 36.0f;
        return;
    }

    if (pm->s.pm_type == KP_PM_DEAD) {
        pm->s.pm_flags |= PMF_DUCKED;
    } else if (pm->cmd.upmove < 0 && (pm->s.pm_flags & PMF_ON_GROUND)) {
        pm->s.pm_flags |= PMF_DUCKED;
    } else if (pm->s.pm_flags & PMF_DUCKED) {
        pm->maxs[2] = 48.0f;
        kp_trace_t trace = pm->trace(pml->origin, pm->mins, pm->maxs, pml->origin);
        if (!trace.allsolid) {
            pm->s.pm_flags &= ~PMF_DUCKED;
        }
    }

    if (pm->s.pm_flags & PMF_DUCKED) {
        pm->maxs[2] = 24.0f;
        pm->viewheight = 18.0f;
    } else {
        pm->maxs[2] = 48.0f;
        pm->viewheight = 36.0f;
    }
}

static bool kp_good_position(kp_pml_t *pml)
{
    kp_pmove_t *pm = pml->pm;
    if (pm->s.pm_type == KP_PM_SPECTATOR) {
        return true;
    }
    vec3_t origin, end;
    for (int i = 0; i < 3; i++) {
        origin[i] = end[i] = (float)pm->s.origin[i] * 0.125f;
    }
    kp_trace_t trace = pm->trace(origin, pm->mins, pm->maxs, end);
    return !trace.allsolid;
}

static void kp_snap_position(kp_pml_t *pml)
{
    kp_pmove_t *pm = pml->pm;
    int sign[3];
    for (int i = 0; i < 3; i++) {
        pm->s.velocity[i] = (int16_t)(pml->velocity[i] * 8.0f);
        pm->s.origin[i] = (int16_t)(pml->origin[i] * 8.0f);
        if ((float)pm->s.origin[i] * 0.125f == pml->origin[i]) {
            sign[i] = 0;
        } else if (pml->origin[i] > 0.0f) {
            sign[i] = 1;
        } else {
            sign[i] = -1;
        }
    }

    int16_t base[3] = { pm->s.origin[0], pm->s.origin[1], pm->s.origin[2] };
    static const int jitterbits[8] = { 0, 4, 1, 2, 3, 5, 6, 7 };
    for (int j = 0; j < 8; j++) {
        int bits = jitterbits[j];
        for (int i = 0; i < 3; i++) {
            pm->s.origin[i] = base[i] + ((bits & (1 << i)) ? sign[i] : 0);
        }
        if (kp_good_position(pml)) {
            return;
        }
    }

    for (int i = 0; i < 3; i++) {
        pm->s.origin[i] = (int16_t)(pml->previous_origin[i] * 8.0f);
    }
}

static void kp_initial_snap_position(kp_pml_t *pml)
{
    kp_pmove_t *pm = pml->pm;
    static const int offset[3] = { 0, -1, 1 };
    int16_t base[3] = { pm->s.origin[0], pm->s.origin[1], pm->s.origin[2] };

    for (int z = 0; z < 3; z++) {
        pm->s.origin[2] = (int16_t)(base[2] + offset[z]);
        for (int y = 0; y < 3; y++) {
            pm->s.origin[1] = (int16_t)(base[1] + offset[y]);
            for (int x = 0; x < 3; x++) {
                pm->s.origin[0] = (int16_t)(base[0] + offset[x]);
                if (kp_good_position(pml)) {
                    pml->origin[0] = (float)pm->s.origin[0] * 0.125f;
                    pml->origin[1] = (float)pm->s.origin[1] * 0.125f;
                    pml->origin[2] = (float)pm->s.origin[2] * 0.125f;
                    VectorCopy(pml->origin, pml->previous_origin);
                    return;
                }
            }
        }
    }
}

static void kp_clamp_angles(kp_pml_t *pml)
{
    kp_pmove_t *pm = pml->pm;
    if (pm->s.pm_flags & PMF_TIME_TELEPORT) {
        pm->viewangles[YAW] = SHORT2ANGLE(pm->cmd.angles[YAW] + pm->s.delta_angles[YAW]);
        pm->viewangles[PITCH] = 0.0f;
        pm->viewangles[ROLL] = 0.0f;
    } else {
        for (int i = 0; i < 3; i++) {
            int16_t temp = (int16_t)(pm->cmd.angles[i] + pm->s.delta_angles[i]);
            pm->viewangles[i] = SHORT2ANGLE(temp);
        }
        if (pm->viewangles[PITCH] > 89.0f && pm->viewangles[PITCH] < 180.0f) {
            pm->viewangles[PITCH] = 89.0f;
        } else if (pm->viewangles[PITCH] < 271.0f && pm->viewangles[PITCH] >= 180.0f) {
            pm->viewangles[PITCH] = 271.0f;
        }
    }
    AngleVectors(pm->viewangles, pml->forward, pml->right, pml->up);
}

void Kingpin_Pmove(kp_pmove_t *pmove, float airaccelerate)
{
    if (!pmove || !pmove->trace || !pmove->pointcontents) {
        return;
    }

    kp_pml_t pml;
    memset(&pml, 0, sizeof(pml));
    pml.pm = pmove;
    pml.airaccelerate = airaccelerate;

    pmove->numtouch = 0;
    pmove->wall_collision = 0;
    pmove->footsteptype = 0;
    VectorClear(pmove->viewangles);
    pmove->viewheight = 0.0f;
    pmove->groundentity = NULL;
    pmove->watertype = 0;
    pmove->waterlevel = 0;

    for (int i = 0; i < 3; i++) {
        pml.origin[i] = (float)pmove->s.origin[i] * 0.125f;
        pml.velocity[i] = (float)pmove->s.velocity[i] * 0.125f;
    }
    VectorCopy(pml.origin, pml.previous_origin);

    pml.frametime = (float)pmove->cmd.msec * 0.001f;

    kp_clamp_angles(&pml);

    if (pmove->s.pm_type == KP_PM_SPECTATOR) {
        kp_fly_move(&pml, false);
        kp_snap_position(&pml);
        return;
    }

    if (pmove->s.pm_type >= KP_PM_DEAD) {
        pmove->cmd.forwardmove = 0;
        pmove->cmd.sidemove = 0;
        pmove->cmd.upmove = 0;
    }

    if (pmove->s.pm_type == KP_PM_FREEZE) {
        return;
    }

    kp_check_duck(&pml);

    if (pmove->snapinitial) {
        kp_initial_snap_position(&pml);
    }

    kp_categorize_position(&pml);

    if (pmove->s.pm_type == KP_PM_DEAD) {
        if (pmove->groundentity) {
            float speed = VectorLength(pml.velocity) - 20.0f;
            if (speed <= 0.0f) {
                VectorClear(pml.velocity);
            } else {
                VectorNormalize(pml.velocity);
                VectorScale(pml.velocity, speed, pml.velocity);
            }
        }
    }

    kp_check_special_movement(&pml);

    if (pmove->s.pm_time) {
        int msec = pmove->cmd.msec >> 3;
        if (!msec) {
            msec = 1;
        }
        if (msec >= pmove->s.pm_time) {
            pmove->s.pm_flags &= ~(PMF_TIME_WATERJUMP | PMF_TIME_LAND | PMF_TIME_TELEPORT);
            pmove->s.pm_time = 0;
        } else {
            pmove->s.pm_time = (uint8_t)(pmove->s.pm_time - msec);
        }
    }

    if (pmove->s.pm_flags & PMF_TIME_TELEPORT) {
        // stay still during teleport pause
    } else if (pmove->s.pm_flags & PMF_TIME_WATERJUMP) {
        pml.velocity[2] -= pmove->s.gravity * pml.frametime;
        if (pml.velocity[2] < 0.0f) {
            pmove->s.pm_flags &= ~(PMF_TIME_WATERJUMP | PMF_TIME_LAND | PMF_TIME_TELEPORT);
            pmove->s.pm_time = 0;
        }
        kp_step_slide_move(&pml);
    } else {
        kp_check_jump(&pml);
        kp_friction(&pml);
        if (pmove->waterlevel >= 2) {
            kp_water_move(&pml);
        } else {
            vec3_t angles;
            VectorCopy(pmove->viewangles, angles);
            if (angles[PITCH] > 180.0f) {
                angles[PITCH] -= 360.0f;
            }
            angles[PITCH] /= 3.0f;
            AngleVectors(angles, pml.forward, pml.right, pml.up);
            kp_air_move(&pml);
        }
    }

    kp_categorize_position(&pml);
    kp_snap_position(&pml);
}
