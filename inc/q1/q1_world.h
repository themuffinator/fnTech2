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

#pragma once

#include "q1/q1_defs.h"
#include "q1/q1_bsp.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    bool        allsolid;
    bool        startsolid;
    bool        inopen;
    bool        inwater;
    float       fraction;
    vec3_t      endpos;
    cplane_t    plane;
    q1_edict_t  *ent;
} q1_trace_t;

#define Q1_MOVE_NORMAL      0
#define Q1_MOVE_NOMONSTERS  1
#define Q1_MOVE_MISSILE     2

void Q1_SV_ClearWorld(void);
void Q1_SV_ResetPhysicsState(void);
void Q1_SV_UnlinkEdict(q1_edict_t *ent);
void Q1_SV_LinkEdict(q1_edict_t *ent, bool touch_triggers);
int  Q1_SV_AreaSolidEdicts(const vec3_t mins, const vec3_t maxs,
                           q1_edict_t **list, int maxcount);

int Q1_SV_HullPointContents(const q1_hull_t *hull, int num, const vec3_t p);
int Q1_SV_PointContents(const vec3_t p);
q1_edict_t *Q1_SV_TestEntityPosition(q1_edict_t *ent);

bool Q1_SV_RecursiveHullCheck(const q1_hull_t *hull, int num, float p1f, float p2f,
                              const vec3_t p1, const vec3_t p2, q1_trace_t *trace);
q1_trace_t Q1_SV_Move(const vec3_t start, const vec3_t mins, const vec3_t maxs,
                      const vec3_t end, int type, q1_edict_t *passedict);
void       Q1_PR_SetTraceGlobals(const q1_trace_t *tr);

#ifdef __cplusplus
}
#endif
