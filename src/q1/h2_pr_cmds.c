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

#include "q1/h2_defs.h"
#include "q1/q1_progs.h"
#include "q1/q1_server.h"
#include "q1/q1_world.h"
#include "q1/q1_net.h"
#include "common/cmd.h"
#include "common/common.h"
#include "common/cvar.h"
#include "common/files.h"
#include "common/math.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define H2_WF_NORMAL_ADVANCE    0
#define H2_WF_CYCLE_STARTED     1
#define H2_WF_CYCLE_WRAPPED     2
#define H2_WF_LAST_FRAME        3

static uint8_t h2_next_effect_handle = 1;

static void H2_PF_Ignore(void)
{
    Q1_G_FLOAT(Q1_OFS_RETURN) = 0.0f;
}

static void H2_PF_DelegateCore(int num)
{
    q1_builtin_t fn = Q1_PR_GetCoreBuiltin(num);
    if (fn) {
        fn();
    }
}

#define H2_WRAP_CORE(N) static void H2_PF_Core_##N(void) { H2_PF_DelegateCore(N); }
H2_WRAP_CORE(1)  H2_WRAP_CORE(2)  H2_WRAP_CORE(3)  H2_WRAP_CORE(4)
H2_WRAP_CORE(6)  H2_WRAP_CORE(7)  H2_WRAP_CORE(8)  H2_WRAP_CORE(9)
H2_WRAP_CORE(10) H2_WRAP_CORE(11) H2_WRAP_CORE(12) H2_WRAP_CORE(13)
H2_WRAP_CORE(14) H2_WRAP_CORE(15) H2_WRAP_CORE(16) H2_WRAP_CORE(17)
H2_WRAP_CORE(18) H2_WRAP_CORE(19) H2_WRAP_CORE(20) H2_WRAP_CORE(21)
H2_WRAP_CORE(22) H2_WRAP_CORE(23) H2_WRAP_CORE(24) H2_WRAP_CORE(25)
H2_WRAP_CORE(26) H2_WRAP_CORE(27) H2_WRAP_CORE(28) H2_WRAP_CORE(29)
H2_WRAP_CORE(30) H2_WRAP_CORE(31) H2_WRAP_CORE(32) H2_WRAP_CORE(34)
H2_WRAP_CORE(35) H2_WRAP_CORE(36) H2_WRAP_CORE(37) H2_WRAP_CORE(38)
H2_WRAP_CORE(40) H2_WRAP_CORE(41) H2_WRAP_CORE(43) H2_WRAP_CORE(44)
H2_WRAP_CORE(45) H2_WRAP_CORE(46) H2_WRAP_CORE(47) H2_WRAP_CORE(48)
H2_WRAP_CORE(49) H2_WRAP_CORE(51) H2_WRAP_CORE(52) H2_WRAP_CORE(53)
H2_WRAP_CORE(54) H2_WRAP_CORE(55) H2_WRAP_CORE(56) H2_WRAP_CORE(57)
H2_WRAP_CORE(58) H2_WRAP_CORE(59) H2_WRAP_CORE(67) H2_WRAP_CORE(68)
H2_WRAP_CORE(69) H2_WRAP_CORE(72) H2_WRAP_CORE(73) H2_WRAP_CORE(74)
H2_WRAP_CORE(75) H2_WRAP_CORE(76) H2_WRAP_CORE(77) H2_WRAP_CORE(78)
#undef H2_WRAP_CORE

/* #5: void(float style, float val) lightstylestatic */
static void H2_PF_lightstylestatic(void)
{
    int style = (int)Q1_G_FLOAT(Q1_OFS_PARM0);
    int val   = Q_clip((int)Q1_G_FLOAT(Q1_OFS_PARM1), 0, 25);
    if (style < 0 || style >= Q1_MAX_LIGHTSTYLES) {
        return;
    }
    q1_sv.lightstyles[style][0] = (char)('a' + val);
    q1_sv.lightstyles[style][1] = '\0';

    if (q1_sv.state != Q1_SS_LOADING) {
        for (int i = 0; i < q1_svs.maxclients; i++) {
            q1_client_t *cl = &q1_svs.clients[i];
            if (!cl->active && !cl->spawned) continue;
            SZ_WriteByte(&cl->message, Q1_SVC_LIGHTSTYLE);
            SZ_WriteByte(&cl->message, style);
            SZ_WriteString(&cl->message, q1_sv.lightstyles[style]);
        }
    }
}

/* #33: void(vector v1, vector v2, vector mins, vector maxs, float nomonsters, entity ent) tracearea */
static void H2_PF_tracearea(void)
{
    const float *v1   = Q1_G_VECTOR(Q1_OFS_PARM0);
    const float *v2   = Q1_G_VECTOR(Q1_OFS_PARM1);
    const float *mins = Q1_G_VECTOR(Q1_OFS_PARM2);
    const float *maxs = Q1_G_VECTOR(Q1_OFS_PARM3);
    int nomonsters    = (int)Q1_G_FLOAT(Q1_OFS_PARM4);
    q1_edict_t *ent   = Q1_G_EDICT(Q1_OFS_PARM5);

    q1_trace_t tr = Q1_SV_Move(v1, mins, maxs, v2, nomonsters, ent);
    Q1_PR_SetTraceGlobals(&tr);
}

/* #50: float(vector v) vhlen */
static void H2_PF_vhlen(void)
{
    const float *v = Q1_G_VECTOR(Q1_OFS_PARM0);
    Q1_G_FLOAT(Q1_OFS_RETURN) = sqrtf(v[0] * v[0] + v[1] * v[1]);
}

/* #60: void(string fmt, float val) dprintf */
static void H2_PF_dprintf(void)
{
    const char *s = Q1_G_STRING(Q1_OFS_PARM0);
    float val = Q1_G_FLOAT(Q1_OFS_PARM1);
    Com_DPrintf("%s%g", s ? s : "", val);
}

/* #61: float(float ang) cos (Hexen II / HexenWorld takes degrees) */
static void H2_PF_cos(void)
{
    Q1_G_FLOAT(Q1_OFS_RETURN) = cosf(Q1_G_FLOAT(Q1_OFS_PARM0) * (M_PIf / 180.0f));
}

/* #62: float(float ang) sin (Hexen II / HexenWorld takes degrees) */
static void H2_PF_sin(void)
{
    Q1_G_FLOAT(Q1_OFS_RETURN) = sinf(Q1_G_FLOAT(Q1_OFS_PARM0) * (M_PIf / 180.0f));
}

/* #63: float(float start, float end) AdvanceFrame */
static void H2_PF_AdvanceFrame(void)
{
    q1_edict_t *ent = Q1_PROG_TO_EDICT(q1_pr.global_struct->self);
    float start = Q1_G_FLOAT(Q1_OFS_PARM0);
    float end   = Q1_G_FLOAT(Q1_OFS_PARM1);
    float result = 0.0f;

    if ((start < end && (ent->v.frame < start || ent->v.frame > end)) ||
        (start > end && (ent->v.frame > start || ent->v.frame < end))) {
        ent->v.frame = start;
        result = 0.0f;
    } else if (ent->v.frame == end) {
        ent->v.frame = start;
        result = 1.0f;
    } else if (end > start) {
        ent->v.frame += 1.0f;
        result = (ent->v.frame == end) ? 2.0f : 0.0f;
    } else if (end < start) {
        ent->v.frame -= 1.0f;
        result = (ent->v.frame == end) ? 2.0f : 0.0f;
    } else {
        ent->v.frame = end;
        result = 1.0f;
    }
    Q1_G_FLOAT(Q1_OFS_RETURN) = result;
}

/* #64: void(string fmt, vector val) dprintv */
static void H2_PF_dprintv(void)
{
    const char *s = Q1_G_STRING(Q1_OFS_PARM0);
    const float *v = Q1_G_VECTOR(Q1_OFS_PARM1);
    Com_DPrintf("%s(%g %g %g)", s ? s : "", v[0], v[1], v[2]);
}

/* #65: float(float start, float end) RewindFrame */
static void H2_PF_RewindFrame(void)
{
    q1_edict_t *ent = Q1_PROG_TO_EDICT(q1_pr.global_struct->self);
    float start = Q1_G_FLOAT(Q1_OFS_PARM0);
    float end   = Q1_G_FLOAT(Q1_OFS_PARM1);
    float result = 0.0f;

    if (ent->v.frame > start || ent->v.frame < end) {
        ent->v.frame = start;
        result = 0.0f;
    } else if (ent->v.frame == end) {
        ent->v.frame = start;
        result = 1.0f;
    } else {
        ent->v.frame -= 1.0f;
        result = (ent->v.frame == end) ? 2.0f : 0.0f;
    }
    Q1_G_FLOAT(Q1_OFS_RETURN) = result;
}

/* #66: void(entity client, float classnum) setclass */
static void H2_PF_setclass(void)
{
    int entnum = Q1_G_EDICTNUM(Q1_OFS_PARM0);
    q1_edict_t *ent = Q1_G_EDICT(Q1_OFS_PARM0);
    int new_class = Q_clip((int)Q1_G_FLOAT(Q1_OFS_PARM1), H2_CLASS_PALADIN, H2_CLASS_DEMONESS);

    if (entnum < 1 || entnum > q1_svs.maxclients) {
        Com_DPrintf("H2_PF_setclass: non-client edict %d\n", entnum);
        return;
    }

    H2_E_SetFloat(ent, q1_pr.h2_f.playerclass, (float)new_class);
    q1_svs.clients[entnum - 1].h2_playerclass = new_class;

    SZ_WriteByte(&q1_sv.reliable_datagram, H2_SVC_UPDATECLASS);
    SZ_WriteByte(&q1_sv.reliable_datagram, entnum - 1);
    SZ_WriteByte(&q1_sv.reliable_datagram, new_class);
}

static bool H2_IsSafeToken(const char *s)
{
    if (!s || !s[0])
        return false;
    for (const char *p = s; *p; p++) {
        unsigned char c = (unsigned char)*p;
        if (!(isalnum(c) || c == '_' || c == '-' || c == '/'))
            return false;
        if (p[0] == '.' && p[1] == '.')
            return false;
    }
    return true;
}

/* #70: void(string mapname, optional string startspot) changelevel */
static void H2_PF_changelevel(void)
{
    if (q1_svs.changelevel_issued) {
        return;
    }

    const char *mapname = Q1_G_STRING(Q1_OFS_PARM0);
    const char *startspot = (q1_pr.argc >= 2) ? Q1_G_STRING(Q1_OFS_PARM1) : "";
    if (!H2_IsSafeToken(mapname)) {
        return;
    }
    q1_svs.changelevel_issued = true;

    if (startspot && startspot[0] && H2_IsSafeToken(startspot)) {
        Cbuf_AddText(&cmd_buffer, va("changelevel %s %s\n", mapname, startspot));
    } else {
        Cbuf_AddText(&cmd_buffer, va("changelevel %s\n", mapname));
    }
}

/* #71: float(float style) lightstylevalue */
static void H2_PF_lightstylevalue(void)
{
    int style = (int)Q1_G_FLOAT(Q1_OFS_PARM0);
    if (style < 0 || style >= Q1_MAX_LIGHTSTYLES || !q1_sv.lightstyles[style][0]) {
        Q1_G_FLOAT(Q1_OFS_RETURN) = 0.0f;
        return;
    }
    int val = (int)q1_sv.lightstyles[style][0] - 'a';
    Q1_G_FLOAT(Q1_OFS_RETURN) = (float)Q_clip(val, 0, 25);
}

/* #79: void(float dest, float stringno) plaque_draw */
static void H2_PF_plaque_draw(void)
{
    int dest = (int)Q1_G_FLOAT(Q1_OFS_PARM0);
    int str_idx = (int)Q1_G_FLOAT(Q1_OFS_PARM1);
    sizebuf_t *sb = Q1_PR_WriteDest(dest);

    SZ_WriteByte(sb, H2_SVC_PLAQUE);
    SZ_WriteShort(sb, str_idx);
}

/* #80: void(vector min, vector max, vector size, vector dir, float color, float count) rain_go */
static void H2_PF_rain_go(void)
{
    const float *mins = Q1_G_VECTOR(Q1_OFS_PARM0);
    const float *maxs = Q1_G_VECTOR(Q1_OFS_PARM1);
    const float *size = Q1_G_VECTOR(Q1_OFS_PARM2);
    const float *dir  = Q1_G_VECTOR(Q1_OFS_PARM3);
    int color = (int)Q1_G_FLOAT(Q1_OFS_PARM4);
    int count = Q_clip((int)Q1_G_FLOAT(Q1_OFS_PARM5), 1, 512);

    sizebuf_t *sb = &q1_sv.datagram;
    SZ_WriteByte(sb, H2_SVC_START_EFFECT);
    SZ_WriteByte(sb, 0);
    SZ_WriteByte(sb, H2_CE_RAIN);
    for (int i = 0; i < 3; i++) Q1_MSG_WriteCoord(sb, mins[i], q1_sv.protocol_flags);
    for (int i = 0; i < 3; i++) Q1_MSG_WriteCoord(sb, maxs[i], q1_sv.protocol_flags);
    for (int i = 0; i < 3; i++) Q1_MSG_WriteCoord(sb, size[i], q1_sv.protocol_flags);
    for (int i = 0; i < 3; i++) Q1_MSG_WriteCoord(sb, dir[i],  q1_sv.protocol_flags);
    SZ_WriteShort(sb, color);
    SZ_WriteShort(sb, count);
    Q1_MSG_WriteFloat(sb, 0.1f);
}

/* #81: void(vector org, float color, float radius, float count) particleexplosion */
static void H2_PF_particleexplosion(void)
{
    const float *org = Q1_G_VECTOR(Q1_OFS_PARM0);
    int color  = (int)Q1_G_FLOAT(Q1_OFS_PARM1);
    int radius = (int)Q1_G_FLOAT(Q1_OFS_PARM2);
    int count  = Q_clip((int)Q1_G_FLOAT(Q1_OFS_PARM3), 1, 255);

    sizebuf_t *sb = &q1_sv.datagram;
    SZ_WriteByte(sb, H2_SVC_PARTICLE_EXPLOSION);
    for (int i = 0; i < 3; i++) Q1_MSG_WriteCoord(sb, org[i], q1_sv.protocol_flags);
    SZ_WriteShort(sb, color);
    SZ_WriteShort(sb, radius);
    SZ_WriteShort(sb, count);
}

/* #82: float(float dx, float dy, float dz, float set_trace) movestep */
static void H2_PF_movestep(void)
{
    q1_edict_t *ent = Q1_PROG_TO_EDICT(q1_pr.global_struct->self);
    vec3_t move;
    move[0] = Q1_G_FLOAT(Q1_OFS_PARM0);
    move[1] = Q1_G_FLOAT(Q1_OFS_PARM1);
    move[2] = Q1_G_FLOAT(Q1_OFS_PARM2);
    (void)Q1_G_FLOAT(Q1_OFS_PARM3); /* set_trace handled inside Q1_SV_movestep */

    int32_t oldself = q1_pr.global_struct->self;
    bool ok = Q1_SV_movestep(ent, move, true);
    q1_pr.global_struct->self = oldself;
    Q1_G_FLOAT(Q1_OFS_RETURN) = ok ? 1.0f : 0.0f;
}

/* #83: float(float start, float end) advanceweaponframe */
static void H2_PF_advanceweaponframe(void)
{
    q1_edict_t *ent = Q1_PROG_TO_EDICT(q1_pr.global_struct->self);
    float start = Q1_G_FLOAT(Q1_OFS_PARM0);
    float end   = Q1_G_FLOAT(Q1_OFS_PARM1);
    float state = H2_WF_NORMAL_ADVANCE;

    if ((end > start && (ent->v.weaponframe > end || ent->v.weaponframe < start)) ||
        (end < start && (ent->v.weaponframe < end || ent->v.weaponframe > start))) {
        ent->v.weaponframe = start;
        state = H2_WF_CYCLE_STARTED;
    } else if (ent->v.weaponframe == end) {
        ent->v.weaponframe = start;
        state = H2_WF_CYCLE_WRAPPED;
    } else {
        if (start > end) {
            ent->v.weaponframe -= 1.0f;
        } else if (start < end) {
            ent->v.weaponframe += 1.0f;
        }
        state = (ent->v.weaponframe == end) ? H2_WF_LAST_FRAME : H2_WF_NORMAL_ADVANCE;
    }

    Q1_G_FLOAT(Q1_OFS_RETURN) = state;
}

/* #84: float(float v) sqrt */
static void H2_PF_sqrt(void)
{
    float v = Q1_G_FLOAT(Q1_OFS_PARM0);
    Q1_G_FLOAT(Q1_OFS_RETURN) = (v > 0.0f) ? sqrtf(v) : 0.0f;
}

/* #85: void(vector org, vector dmin, vector dmax, float color, float effect, float count) particle2 */
static void H2_PF_particle2(void)
{
    const float *org  = Q1_G_VECTOR(Q1_OFS_PARM0);
    const float *dmin = Q1_G_VECTOR(Q1_OFS_PARM1);
    const float *dmax = Q1_G_VECTOR(Q1_OFS_PARM2);
    int color  = (int)Q1_G_FLOAT(Q1_OFS_PARM3);
    int effect = (int)Q1_G_FLOAT(Q1_OFS_PARM4);
    int count  = Q_clip((int)Q1_G_FLOAT(Q1_OFS_PARM5), 1, 255);

    sizebuf_t *sb = &q1_sv.datagram;
    SZ_WriteByte(sb, H2_SVC_PARTICLE2);
    for (int i = 0; i < 3; i++) Q1_MSG_WriteCoord(sb, org[i], q1_sv.protocol_flags);
    for (int i = 0; i < 3; i++) Q1_MSG_WriteFloat(sb, dmin[i]);
    for (int i = 0; i < 3; i++) Q1_MSG_WriteFloat(sb, dmax[i]);
    SZ_WriteShort(sb, color);
    SZ_WriteByte(sb, count);
    SZ_WriteByte(sb, effect);
}

/* #86: void(vector org, vector box, float color, float effect, float count) particle3 */
static void H2_PF_particle3(void)
{
    const float *org = Q1_G_VECTOR(Q1_OFS_PARM0);
    const float *box = Q1_G_VECTOR(Q1_OFS_PARM1);
    int color  = (int)Q1_G_FLOAT(Q1_OFS_PARM2);
    int effect = (int)Q1_G_FLOAT(Q1_OFS_PARM3);
    int count  = Q_clip((int)Q1_G_FLOAT(Q1_OFS_PARM4), 1, 255);

    sizebuf_t *sb = &q1_sv.datagram;
    SZ_WriteByte(sb, H2_SVC_PARTICLE3);
    for (int i = 0; i < 3; i++) Q1_MSG_WriteCoord(sb, org[i], q1_sv.protocol_flags);
    for (int i = 0; i < 3; i++) SZ_WriteByte(sb, Q_clip((int)box[i], 0, 255));
    SZ_WriteShort(sb, color);
    SZ_WriteByte(sb, count);
    SZ_WriteByte(sb, effect & 0xff);
}

/* #87: void(entity e, string puzzle_name) setpuzzlemodel */
static void H2_PF_setpuzzlemodel(void)
{
    q1_edict_t *e = Q1_G_EDICT(Q1_OFS_PARM0);
    const char *name = Q1_G_STRING(Q1_OFS_PARM1);
    char full[MAX_QPATH];
    Q_snprintf(full, sizeof(full), "models/puzzle/%s.mdl", name ? name : "");

    q1_string_t s = Q1_PR_SetEngineString(full);
    int idx = Q1_SV_ModelIndex(full);
    e->v.model = s;
    e->v.modelindex = (float)idx;
    if (idx > 0) {
        vec3_t lo = { -10.0f, -10.0f, -10.0f };
        vec3_t hi = {  10.0f,  10.0f,  10.0f };
        VectorCopy(lo, e->v.mins);
        VectorCopy(hi, e->v.maxs);
        VectorSubtract(hi, lo, e->v.size);
        Q1_SV_LinkEdict(e, false);
    }
}

/* #88: float(float type, ...) starteffect */
static void H2_PF_starteffect(void)
{
    int type = (int)Q1_G_FLOAT(Q1_OFS_PARM0);
    uint8_t handle = h2_next_effect_handle++;
    if (handle == 0) handle = h2_next_effect_handle++;

    sizebuf_t *sb = (type == H2_CE_RAIN || type == H2_CE_SNOW || type == H2_CE_FOUNTAIN)
                        ? Q1_SV_SignonWriteBuf(64)
                        : &q1_sv.datagram;

    SZ_WriteByte(sb, H2_SVC_START_EFFECT);
    SZ_WriteByte(sb, handle);
    SZ_WriteByte(sb, type & 0xff);

    switch (type) {
    case H2_CE_RAIN: {
        const float *mins = Q1_G_VECTOR(Q1_OFS_PARM1);
        const float *maxs = Q1_G_VECTOR(Q1_OFS_PARM2);
        const float *size = Q1_G_VECTOR(Q1_OFS_PARM3);
        const float *dir  = Q1_G_VECTOR(Q1_OFS_PARM4);
        int color = (int)Q1_G_FLOAT(Q1_OFS_PARM5);
        int count = (int)Q1_G_FLOAT(Q1_OFS_PARM6);
        float wait = Q1_G_FLOAT(Q1_OFS_PARM7);
        for (int i = 0; i < 3; i++) Q1_MSG_WriteCoord(sb, mins[i], q1_sv.protocol_flags);
        for (int i = 0; i < 3; i++) Q1_MSG_WriteCoord(sb, maxs[i], q1_sv.protocol_flags);
        for (int i = 0; i < 3; i++) Q1_MSG_WriteCoord(sb, size[i], q1_sv.protocol_flags);
        for (int i = 0; i < 3; i++) Q1_MSG_WriteCoord(sb, dir[i],  q1_sv.protocol_flags);
        SZ_WriteShort(sb, color);
        SZ_WriteShort(sb, count);
        Q1_MSG_WriteFloat(sb, wait);
        break;
    }
    case H2_CE_SNOW: {
        const float *mins = Q1_G_VECTOR(Q1_OFS_PARM1);
        const float *maxs = Q1_G_VECTOR(Q1_OFS_PARM2);
        int flags = (int)Q1_G_FLOAT(Q1_OFS_PARM3);
        const float *dir  = Q1_G_VECTOR(Q1_OFS_PARM4);
        int count = (int)Q1_G_FLOAT(Q1_OFS_PARM5);
        for (int i = 0; i < 3; i++) Q1_MSG_WriteCoord(sb, mins[i], q1_sv.protocol_flags);
        for (int i = 0; i < 3; i++) Q1_MSG_WriteCoord(sb, maxs[i], q1_sv.protocol_flags);
        SZ_WriteByte(sb, flags & 0xff);
        for (int i = 0; i < 3; i++) Q1_MSG_WriteCoord(sb, dir[i], q1_sv.protocol_flags);
        SZ_WriteByte(sb, Q_clip(count, 1, 255));
        break;
    }
    case H2_CE_FOUNTAIN: {
        const float *org = Q1_G_VECTOR(Q1_OFS_PARM1);
        const float *ang = Q1_G_VECTOR(Q1_OFS_PARM2);
        const float *dir = Q1_G_VECTOR(Q1_OFS_PARM3);
        int color = (int)Q1_G_FLOAT(Q1_OFS_PARM4);
        int count = (int)Q1_G_FLOAT(Q1_OFS_PARM5);
        for (int i = 0; i < 3; i++) Q1_MSG_WriteCoord(sb, org[i], q1_sv.protocol_flags);
        for (int i = 0; i < 3; i++) Q1_MSG_WriteCoord(sb, ang[i], q1_sv.protocol_flags);
        for (int i = 0; i < 3; i++) Q1_MSG_WriteCoord(sb, dir[i], q1_sv.protocol_flags);
        SZ_WriteShort(sb, color);
        SZ_WriteByte(sb, Q_clip(count, 1, 255));
        break;
    }
    case H2_CE_QUAKE: {
        const float *org = Q1_G_VECTOR(Q1_OFS_PARM1);
        float radius = Q1_G_FLOAT(Q1_OFS_PARM2);
        for (int i = 0; i < 3; i++) Q1_MSG_WriteCoord(sb, org[i], q1_sv.protocol_flags);
        Q1_MSG_WriteFloat(sb, radius);
        break;
    }
    case H2_CE_WHITE_SMOKE:
    case H2_CE_GREEN_SMOKE:
    case H2_CE_GREY_SMOKE:
    case H2_CE_RED_SMOKE:
    case H2_CE_SLOW_WHITE_SMOKE:
    case H2_CE_TELESMK1:
    case H2_CE_TELESMK2:
    case H2_CE_GHOST:
    case H2_CE_REDCLOUD:
    case H2_CE_ACID_MUZZFL:
    case H2_CE_FLAMESTREAM:
    case H2_CE_FLAMEWALL:
    case H2_CE_FLAMEWALL2:
    case H2_CE_ONFIRE: {
        const float *org = Q1_G_VECTOR(Q1_OFS_PARM1);
        const float *dir = Q1_G_VECTOR(Q1_OFS_PARM2);
        float flen = Q1_G_FLOAT(Q1_OFS_PARM3);
        for (int i = 0; i < 3; i++) Q1_MSG_WriteCoord(sb, org[i], q1_sv.protocol_flags);
        for (int i = 0; i < 3; i++) Q1_MSG_WriteFloat(sb, dir[i]);
        Q1_MSG_WriteFloat(sb, flen);
        Q1_MSG_WriteFloat(sb, 0.0f); /* Smoke.frame */
        break;
    }
    case H2_CE_TELEPORTERBODY: {
        const float *org = Q1_G_VECTOR(Q1_OFS_PARM1);
        const float *dir = Q1_G_VECTOR(Q1_OFS_PARM2);
        float alt = Q1_G_FLOAT(Q1_OFS_PARM3);
        for (int i = 0; i < 3; i++) Q1_MSG_WriteCoord(sb, org[i], q1_sv.protocol_flags);
        for (int i = 0; i < 3; i++) Q1_MSG_WriteFloat(sb, dir[i]);
        Q1_MSG_WriteFloat(sb, alt);
        break;
    }
    case H2_CE_BONESHARD:
    case H2_CE_BONESHRAPNEL: {
        const float *org = Q1_G_VECTOR(Q1_OFS_PARM1);
        const float *vel = Q1_G_VECTOR(Q1_OFS_PARM2);
        const float *ang = Q1_G_VECTOR(Q1_OFS_PARM3);
        const float *avl = Q1_G_VECTOR(Q1_OFS_PARM4);
        for (int i = 0; i < 3; i++) Q1_MSG_WriteCoord(sb, org[i], q1_sv.protocol_flags);
        for (int i = 0; i < 3; i++) Q1_MSG_WriteFloat(sb, vel[i]);
        for (int i = 0; i < 3; i++) Q1_MSG_WriteFloat(sb, ang[i]);
        for (int i = 0; i < 3; i++) Q1_MSG_WriteFloat(sb, avl[i]);
        break;
    }
    case H2_CE_CHUNK: {
        const float *org = Q1_G_VECTOR(Q1_OFS_PARM1);
        int chunk_type = (int)Q1_G_FLOAT(Q1_OFS_PARM2);
        const float *dir = Q1_G_VECTOR(Q1_OFS_PARM3);
        int count = (int)Q1_G_FLOAT(Q1_OFS_PARM4);
        for (int i = 0; i < 3; i++) Q1_MSG_WriteCoord(sb, org[i], q1_sv.protocol_flags);
        SZ_WriteByte(sb, chunk_type & 0xff);
        for (int i = 0; i < 3; i++) Q1_MSG_WriteCoord(sb, dir[i], q1_sv.protocol_flags);
        SZ_WriteByte(sb, Q_clip(count, 1, 255));
        break;
    }
    case H2_CE_GRAVITYWELL: {
        const float *org = Q1_G_VECTOR(Q1_OFS_PARM1);
        int color = (int)Q1_G_FLOAT(Q1_OFS_PARM2);
        float dur = Q1_G_FLOAT(Q1_OFS_PARM3);
        for (int i = 0; i < 3; i++) Q1_MSG_WriteCoord(sb, org[i], q1_sv.protocol_flags);
        SZ_WriteShort(sb, color);
        Q1_MSG_WriteFloat(sb, dur);
        break;
    }
    default: {
        /* Standard point-origin effects (sparks, flashes, explosions, puffs, etc.) */
        const float *org = Q1_G_VECTOR(Q1_OFS_PARM1);
        for (int i = 0; i < 3; i++) Q1_MSG_WriteCoord(sb, org[i], q1_sv.protocol_flags);
        break;
    }
    }

    Q1_G_FLOAT(Q1_OFS_RETURN) = (float)handle;
}

/* #89: void(float dest, float handle) endeffect */
static void H2_PF_endeffect(void)
{
    int dest   = (int)Q1_G_FLOAT(Q1_OFS_PARM0);
    int handle = (int)Q1_G_FLOAT(Q1_OFS_PARM1);
    sizebuf_t *sb = Q1_PR_WriteDest(dest);
    SZ_WriteByte(sb, H2_SVC_END_EFFECT);
    SZ_WriteByte(sb, handle & 0xff);
}

/* #90: string(string puzzle_name) precache_puzzle_model */
static void H2_PF_precache_puzzle_model(void)
{
    const char *name = Q1_G_STRING(Q1_OFS_PARM0);
    char full[MAX_QPATH];
    Q_snprintf(full, sizeof(full), "models/puzzle/%s.mdl", name ? name : "");
    Q1_SV_ModelIndex(full);
    Q1_G_INT(Q1_OFS_RETURN) = Q1_PR_SetEngineString(full);
}

/* #91: vector(vector in, vector range) concatv */
static void H2_PF_concatv(void)
{
    const float *in    = Q1_G_VECTOR(Q1_OFS_PARM0);
    const float *range = Q1_G_VECTOR(Q1_OFS_PARM1);
    float *out = Q1_G_VECTOR(Q1_OFS_RETURN);
    for (int i = 0; i < 3; i++) {
        out[i] = Q_clipf(in[i], -range[i], range[i]);
    }
}

/* #92: string(float index) getstring (1-based index into strings.txt) */
static void H2_PF_getstring(void)
{
    int idx = (int)Q1_G_FLOAT(Q1_OFS_PARM0);
    const char *s = (idx > 0) ? H2_Strings_Get(idx - 1) : "";
    Q1_G_INT(Q1_OFS_RETURN) = Q1_PR_TempString(s);
}

/* #93: entity() spawntemp */
static void H2_PF_spawntemp(void)
{
    q1_edict_t *ed = Q1_ED_Alloc();
    Q1_RETURN_EDICT(ed);
}

/* #94: vector(vector range) v_factor */
static void H2_PF_v_factor(void)
{
    const float *r = Q1_G_VECTOR(Q1_OFS_PARM0);
    const float *vr = q1_pr.global_struct->v_right;
    const float *vf = q1_pr.global_struct->v_forward;
    const float *vu = q1_pr.global_struct->v_up;
    float *out = Q1_G_VECTOR(Q1_OFS_RETURN);
    for (int i = 0; i < 3; i++) {
        out[i] = vr[i] * r[0] + vf[i] * r[1] + vu[i] * r[2];
    }
}

/* #95: vector(vector minv, vector maxv) v_factorrange */
static void H2_PF_v_factorrange(void)
{
    const float *minv = Q1_G_VECTOR(Q1_OFS_PARM0);
    const float *maxv = Q1_G_VECTOR(Q1_OFS_PARM1);
    vec3_t r;
    for (int i = 0; i < 3; i++) {
        float t = (float)(rand() & 0x7fff) / 32767.0f;
        r[i] = minv[i] + (maxv[i] - minv[i]) * t;
    }
    const float *vr = q1_pr.global_struct->v_right;
    const float *vf = q1_pr.global_struct->v_forward;
    const float *vu = q1_pr.global_struct->v_up;
    float *out = Q1_G_VECTOR(Q1_OFS_RETURN);
    for (int i = 0; i < 3; i++) {
        out[i] = vr[i] * r[0] + vf[i] * r[1] + vu[i] * r[2];
    }
}

/* #99: void(vector normal, entity actor) matchangletoslope */
static void H2_PF_matchangletoslope(void)
{
    const float *norm = Q1_G_VECTOR(Q1_OFS_PARM0);
    q1_edict_t *actor = Q1_G_EDICT(Q1_OFS_PARM1);

    vec3_t old_fwd, old_right, old_up;
    AngleVectors(actor->v.angles, old_fwd, old_right, old_up);

    vec3_t norm_ang = { 0.0f, 0.0f, 0.0f };
    if (norm[0] == 0.0f && norm[1] == 0.0f) {
        norm_ang[0] = (norm[2] > 0.0f) ? 90.0f : 270.0f;
    } else {
        float yaw = atan2f(norm[1], norm[0]) * (180.0f / (float)M_PI);
        if (yaw < 0.0f) yaw += 360.0f;
        float fwd = sqrtf(norm[0] * norm[0] + norm[1] * norm[1]);
        float p = atan2f(norm[2], fwd) * (180.0f / (float)M_PI);
        if (p < 0.0f) p += 360.0f;
        norm_ang[0] = p;
        norm_ang[1] = yaw;
    }
    float pitch = norm_ang[0] - 90.0f;

    vec3_t yaw_only = { 0.0f, norm_ang[1], 0.0f };
    vec3_t nfwd, nright, nup;
    AngleVectors(yaw_only, nfwd, nright, nup);

    float mod = (DotProduct(nfwd, old_right) < 0.0f) ? 1.0f : -1.0f;
    float dot = DotProduct(nfwd, old_fwd);

    actor->v.angles[0] = dot * pitch;
    actor->v.angles[2] = (1.0f - fabsf(dot)) * pitch * mod;
}

/* #100: void(float idx, float mode) updateinfoplaque */
static void H2_PF_updateinfoplaque(void)
{
    float raw_idx = Q1_G_FLOAT(Q1_OFS_PARM0);
    int mode = (int)Q1_G_FLOAT(Q1_OFS_PARM1);
    if (!isfinite(raw_idx) || raw_idx < 0.0f || raw_idx >= 64.0f) {
        return;
    }
    unsigned idx = (unsigned)raw_idx;
    uint32_t bit = 1u << (idx & 31u);
    if ((mode & 3) == 3) {
        return;
    } else if (mode & 1) {
        q1_pr.h2_info_plaque[idx >> 5] |= bit;
    } else if (mode & 2) {
        q1_pr.h2_info_plaque[idx >> 5] &= ~bit;
    } else {
        q1_pr.h2_info_plaque[idx >> 5] ^= bit;
    }
}

/* #104: void() dowhiteflash */
static void H2_PF_whiteflash(void)
{
    SZ_WriteByte(&q1_sv.reliable_datagram, Q1_SVC_STUFFTEXT);
    SZ_WriteString(&q1_sv.reliable_datagram, "wf\n");
}

/* #105: void(entity e, float chan) updatesoundpos */
static void H2_PF_updatesoundpos(void)
{
    q1_edict_t *ent = Q1_G_EDICT(Q1_OFS_PARM0);
    int entnum = Q1_NUM_FOR_EDICT(ent);
    int chan = (int)Q1_G_FLOAT(Q1_OFS_PARM1);
    int packed = (entnum << 3) | (chan & 7);

    SZ_WriteByte(&q1_sv.datagram, H2_SVC_SOUND_UPDATE_POS);
    SZ_WriteShort(&q1_sv.datagram, packed);
    for (int i = 0; i < 3; i++) {
        Q1_MSG_WriteCoord(&q1_sv.datagram, ent->v.origin[i], q1_sv.protocol_flags);
    }
}

/* #106: void(entity e, float chan) stopsound */
static void H2_PF_stopsound(void)
{
    int entnum = Q1_G_EDICTNUM(Q1_OFS_PARM0);
    int chan = (int)Q1_G_FLOAT(Q1_OFS_PARM1);
    int packed = (entnum << 3) | (chan & 7);
    SZ_WriteByte(&q1_sv.reliable_datagram, Q1_SVC_STOPSOUND);
    SZ_WriteShort(&q1_sv.reliable_datagram, packed);
}

/* #109: float(string s) strhash */
static void H2_PF_strhash(void)
{
    const char *s = Q1_G_STRING(Q1_OFS_PARM0);
    uint32_t h = 5381u;
    if (s) {
        for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
            h = ((h << 5) + h) ^ *p;
        }
    }
    Q1_G_FLOAT(Q1_OFS_RETURN) = (float)(h & 0xffffffu);
}

/* #110 (optional): void(vector org, float radius, float color, float effect, float count) particle4 */
static void H2_PF_particle4(void)
{
    const float *org = Q1_G_VECTOR(Q1_OFS_PARM0);
    float radius = Q1_G_FLOAT(Q1_OFS_PARM1);
    int color  = (int)Q1_G_FLOAT(Q1_OFS_PARM2);
    int effect = (int)Q1_G_FLOAT(Q1_OFS_PARM3);
    int count  = Q_clip((int)Q1_G_FLOAT(Q1_OFS_PARM4), 1, 255);

    sizebuf_t *sb = &q1_sv.datagram;
    SZ_WriteByte(sb, H2_SVC_PARTICLE4);
    for (int i = 0; i < 3; i++) Q1_MSG_WriteCoord(sb, org[i], q1_sv.protocol_flags);
    SZ_WriteByte(sb, Q_clip((int)radius, 0, 255));
    SZ_WriteShort(sb, color);
    SZ_WriteByte(sb, count);
    SZ_WriteByte(sb, effect & 0xff);
}

q1_builtin_t h2_pr_builtins[] = {
    [0]   = H2_PF_Ignore,
    [1]   = H2_PF_Core_1,              /* makevectors */
    [2]   = H2_PF_Core_2,              /* setorigin */
    [3]   = H2_PF_Core_3,              /* setmodel */
    [4]   = H2_PF_Core_4,              /* setsize */
    [5]   = H2_PF_lightstylestatic,    /* lightstylestatic */
    [6]   = H2_PF_Core_6,              /* break */
    [7]   = H2_PF_Core_7,              /* random */
    [8]   = H2_PF_Core_8,              /* sound */
    [9]   = H2_PF_Core_9,              /* normalize */
    [10]  = H2_PF_Core_10,             /* error */
    [11]  = H2_PF_Core_11,             /* objerror */
    [12]  = H2_PF_Core_12,             /* vlen */
    [13]  = H2_PF_Core_13,             /* vectoyaw */
    [14]  = H2_PF_Core_14,             /* spawn */
    [15]  = H2_PF_Core_15,             /* remove */
    [16]  = H2_PF_Core_16,             /* traceline */
    [17]  = H2_PF_Core_17,             /* checkclient */
    [18]  = H2_PF_Core_18,             /* find */
    [19]  = H2_PF_Core_19,             /* precache_sound */
    [20]  = H2_PF_Core_20,             /* precache_model */
    [21]  = H2_PF_Core_21,             /* stuffcmd */
    [22]  = H2_PF_Core_22,             /* findradius */
    [23]  = H2_PF_Core_23,             /* bprint */
    [24]  = H2_PF_Core_24,             /* sprint */
    [25]  = H2_PF_Core_25,             /* dprint */
    [26]  = H2_PF_Core_26,             /* ftos */
    [27]  = H2_PF_Core_27,             /* vtos */
    [28]  = H2_PF_Core_28,             /* coredump */
    [29]  = H2_PF_Core_29,             /* traceon */
    [30]  = H2_PF_Core_30,             /* traceoff */
    [31]  = H2_PF_Core_31,             /* eprint */
    [32]  = H2_PF_Core_32,             /* walkmove */
    [33]  = H2_PF_tracearea,           /* tracearea */
    [34]  = H2_PF_Core_34,             /* droptofloor */
    [35]  = H2_PF_Core_35,             /* lightstyle */
    [36]  = H2_PF_Core_36,             /* rint */
    [37]  = H2_PF_Core_37,             /* floor */
    [38]  = H2_PF_Core_38,             /* ceil */
    [39]  = H2_PF_Ignore,
    [40]  = H2_PF_Core_40,             /* checkbottom */
    [41]  = H2_PF_Core_41,             /* pointcontents */
    [42]  = H2_PF_particle2,           /* particle2 (alias) */
    [43]  = H2_PF_Core_43,             /* fabs */
    [44]  = H2_PF_Core_44,             /* aim */
    [45]  = H2_PF_Core_45,             /* cvar */
    [46]  = H2_PF_Core_46,             /* localcmd */
    [47]  = H2_PF_Core_47,             /* nextent */
    [48]  = H2_PF_Core_48,             /* particle */
    [49]  = H2_PF_Core_49,             /* ChangeYaw */
    [50]  = H2_PF_vhlen,               /* vhlen */
    [51]  = H2_PF_Core_51,             /* vectoangles */
    [52]  = H2_PF_Core_52,             /* WriteByte */
    [53]  = H2_PF_Core_53,             /* WriteChar */
    [54]  = H2_PF_Core_54,             /* WriteShort */
    [55]  = H2_PF_Core_55,             /* WriteLong */
    [56]  = H2_PF_Core_56,             /* WriteCoord */
    [57]  = H2_PF_Core_57,             /* WriteAngle */
    [58]  = H2_PF_Core_58,             /* WriteString */
    [59]  = H2_PF_Core_59,             /* WriteEntity */
    [60]  = H2_PF_dprintf,             /* dprintf */
    [61]  = H2_PF_cos,                 /* cos */
    [62]  = H2_PF_sin,                 /* sin */
    [63]  = H2_PF_AdvanceFrame,        /* AdvanceFrame */
    [64]  = H2_PF_dprintv,             /* dprintv */
    [65]  = H2_PF_RewindFrame,         /* RewindFrame */
    [66]  = H2_PF_setclass,            /* setclass */
    [67]  = H2_PF_Core_67,             /* movetogoal */
    [68]  = H2_PF_Core_68,             /* precache_file */
    [69]  = H2_PF_Core_69,             /* makestatic */
    [70]  = H2_PF_changelevel,         /* changelevel (hub-aware) */
    [71]  = H2_PF_lightstylevalue,     /* lightstylevalue */
    [72]  = H2_PF_Core_72,             /* cvar_set */
    [73]  = H2_PF_Core_73,             /* centerprint */
    [74]  = H2_PF_Core_74,             /* ambientsound */
    [75]  = H2_PF_Core_75,             /* precache_model2 */
    [76]  = H2_PF_Core_76,             /* precache_sound2 */
    [77]  = H2_PF_Core_77,             /* precache_file2 */
    [78]  = H2_PF_Core_78,             /* setspawnparms */
    [79]  = H2_PF_plaque_draw,         /* plaque_draw */
    [80]  = H2_PF_rain_go,             /* rain_go */
    [81]  = H2_PF_particleexplosion,   /* particleexplosion */
    [82]  = H2_PF_movestep,            /* movestep */
    [83]  = H2_PF_advanceweaponframe,  /* advanceweaponframe */
    [84]  = H2_PF_sqrt,                /* sqrt */
    [85]  = H2_PF_particle2,           /* particle2 */
    [86]  = H2_PF_particle3,           /* particle3 */
    [87]  = H2_PF_setpuzzlemodel,      /* setpuzzlemodel */
    [88]  = H2_PF_starteffect,         /* starteffect */
    [89]  = H2_PF_endeffect,           /* endeffect */
    [90]  = H2_PF_precache_puzzle_model, /* precache_puzzle_model */
    [91]  = H2_PF_concatv,             /* concatv */
    [92]  = H2_PF_getstring,           /* getstring */
    [93]  = H2_PF_spawntemp,           /* spawntemp */
    [94]  = H2_PF_v_factor,            /* v_factor */
    [95]  = H2_PF_v_factorrange,       /* v_factorrange */
    [96]  = H2_PF_Core_19,             /* precache_sound3 */
    [97]  = H2_PF_Core_20,             /* precache_model3 */
    [98]  = H2_PF_Core_68,             /* precache_file3 */
    [99]  = H2_PF_matchangletoslope,   /* matchangletoslope */
    [100] = H2_PF_updateinfoplaque,    /* updateinfoplaque */
    [101] = H2_PF_Core_19,             /* precache_sound4 */
    [102] = H2_PF_Core_20,             /* precache_model4 */
    [103] = H2_PF_Core_68,             /* precache_file4 */
    [104] = H2_PF_whiteflash,          /* dowhiteflash */
    [105] = H2_PF_updatesoundpos,      /* updatesoundpos */
    [106] = H2_PF_stopsound,           /* stopsound */
    [107] = H2_PF_Ignore,              /* set_extra_flags */
    [108] = H2_PF_Ignore,              /* set_fx_color */
    [109] = H2_PF_strhash,             /* strhash */
    [110] = H2_PF_particle4,           /* particle4 */
    [111] = H2_PF_Ignore,
    [112] = H2_PF_Ignore,
    [113] = H2_PF_Ignore,
    [114] = H2_PF_Ignore,
    [115] = H2_PF_Ignore,
    [116] = H2_PF_Core_20,             /* precache_model5 */
    [117] = H2_PF_Core_19,             /* precache_sound5 */
};

const int h2_pr_numbuiltins = (int)q_countof(h2_pr_builtins);
