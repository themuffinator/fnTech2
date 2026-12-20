/*
===========================================================================
Copyright (C) 1996-1997 Id Software, Inc.
Copyright (C) 1997-1998 Raven Software Corp.
Copyright (C) 2005-2012 O.Sezer <sezero@users.sourceforge.net>
Copyright (C) 2026 fnTech2 contributors

This file is part of fnTech2.

fnTech2 is free software; you can redistribute it and/or modify it under the
terms of the GNU General Public License as published by the Free Software
Foundation; either version 2 of the License, or (at your option) any later
version.
===========================================================================
*/

#include "q1/hw_defs.h"
#include "q1/h2_defs.h"
#include "q1/q1_progs.h"
#include "q1/q1_server.h"
#include "q1/q1_world.h"
#include "q1/q1_net.h"
#include "common/common.h"
#include "common/cvar.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static char *HW_PF_VarString(int first)
{
    static char out[4096];
    out[0] = '\0';
    for (int i = first; i < q1_pr.argc; i++) {
        const char *s = Q1_G_STRING(Q1_OFS_PARM0 + i * 3);
        if (s) {
            Q_strlcat(out, s, sizeof(out));
        }
    }
    return out;
}

static void HW_PF_Ignore(void)
{
    Q1_G_FLOAT(Q1_OFS_RETURN) = 0.0f;
}

static void HW_PF_DelegateH2(int num)
{
    if (num >= 0 && num < h2_pr_numbuiltins && h2_pr_builtins[num]) {
        h2_pr_builtins[num]();
    } else {
        q1_builtin_t fn = Q1_PR_GetCoreBuiltin(num);
        if (fn) {
            fn();
        }
    }
}

#define HW_WRAP_H2(N) static void HW_PF_H2_##N(void) { HW_PF_DelegateH2(N); }
HW_WRAP_H2(1)  HW_WRAP_H2(2)  HW_WRAP_H2(3)  HW_WRAP_H2(4)
HW_WRAP_H2(6)  HW_WRAP_H2(7)  HW_WRAP_H2(9)  HW_WRAP_H2(10) HW_WRAP_H2(11)
HW_WRAP_H2(12) HW_WRAP_H2(13) HW_WRAP_H2(14) HW_WRAP_H2(15) HW_WRAP_H2(16)
HW_WRAP_H2(17) HW_WRAP_H2(18) HW_WRAP_H2(19) HW_WRAP_H2(20) HW_WRAP_H2(22)
HW_WRAP_H2(25) HW_WRAP_H2(26) HW_WRAP_H2(27) HW_WRAP_H2(28) HW_WRAP_H2(29)
HW_WRAP_H2(30) HW_WRAP_H2(31) HW_WRAP_H2(32) HW_WRAP_H2(33) HW_WRAP_H2(34)
HW_WRAP_H2(36) HW_WRAP_H2(37) HW_WRAP_H2(38) HW_WRAP_H2(40) HW_WRAP_H2(41)
HW_WRAP_H2(43) HW_WRAP_H2(44) HW_WRAP_H2(45) HW_WRAP_H2(46) HW_WRAP_H2(47)
HW_WRAP_H2(49) HW_WRAP_H2(50) HW_WRAP_H2(51) HW_WRAP_H2(60)
HW_WRAP_H2(61) HW_WRAP_H2(62) HW_WRAP_H2(63) HW_WRAP_H2(64) HW_WRAP_H2(65)
HW_WRAP_H2(67) HW_WRAP_H2(68) HW_WRAP_H2(71) HW_WRAP_H2(72) HW_WRAP_H2(75)
HW_WRAP_H2(76) HW_WRAP_H2(77) HW_WRAP_H2(82) HW_WRAP_H2(83) HW_WRAP_H2(84)
HW_WRAP_H2(87) HW_WRAP_H2(90) HW_WRAP_H2(91) HW_WRAP_H2(92) HW_WRAP_H2(93)
HW_WRAP_H2(94) HW_WRAP_H2(95) HW_WRAP_H2(96) HW_WRAP_H2(97) HW_WRAP_H2(98)
#undef HW_WRAP_H2

/* #5: void(float style, float val) lightstylestatic */
static void HW_PF_lightstylestatic(void)
{
    int style = (int)Q1_G_FLOAT(Q1_OFS_PARM0);
    int val   = Q_clip((int)Q1_G_FLOAT(Q1_OFS_PARM1), 0, 25);
    if (style < 0 || style >= Q1_MAX_LIGHTSTYLES) {
        return;
    }
    q1_sv.lightstyles[style][0] = (char)('a' + val);
    q1_sv.lightstyles[style][1] = '\0';

    if (q1_sv.state != Q1_SS_LOADING) {
        sizebuf_t *sb = HW_SV_WriteDest(Q1_MSG_ALL);
        if (sb && sb->data) {
            SZ_WriteByte(sb, HW_SVC_LIGHTSTYLE);
            SZ_WriteByte(sb, style);
            SZ_WriteString(sb, q1_sv.lightstyles[style]);
        }
    }
}

/* #8: void(entity e, float chan, string samp, float vol, float atten) sound */
static void HW_PF_sound(void)
{
    q1_edict_t *entity = Q1_G_EDICT(Q1_OFS_PARM0);
    int channel        = (int)Q1_G_FLOAT(Q1_OFS_PARM1);
    const char *sample = Q1_G_STRING(Q1_OFS_PARM2);
    int volume         = (int)(Q1_G_FLOAT(Q1_OFS_PARM3) * 255.0f);
    float attenuation  = Q1_G_FLOAT(Q1_OFS_PARM4);

    HW_SV_StartSound(entity, channel, sample, volume, attenuation);
}

/* #21: void(entity client, string s) stuffcmd */
static void HW_PF_stuffcmd(void)
{
    int entnum = Q1_G_EDICTNUM(Q1_OFS_PARM0);
    if (entnum < 1 || entnum > HW_MAX_CLIENTS) {
        return;
    }
    const char *str = Q1_G_STRING(Q1_OFS_PARM1);
    HW_SV_StuffCmd(entnum - 1, str ? str : "");
}

/* #23: void(float level, string s, ...) bprint */
static void HW_PF_bprint(void)
{
    int level = (int)Q1_G_FLOAT(Q1_OFS_PARM0);
    const char *s = HW_PF_VarString(1);
    HW_SV_BroadcastPrint(level, s);
}

/* #24: void(entity client, float level, string s, ...) sprint */
static void HW_PF_sprint(void)
{
    int entnum = Q1_G_EDICTNUM(Q1_OFS_PARM0);
    if (entnum < 1 || entnum > HW_MAX_CLIENTS) {
        return;
    }
    int level = (int)Q1_G_FLOAT(Q1_OFS_PARM1);
    const char *s = HW_PF_VarString(2);
    HW_SV_ClientPrint(entnum - 1, level, s);
}

/* #35: void(float style, string value) lightstyle */
static void HW_PF_lightstyle(void)
{
    int style = (int)Q1_G_FLOAT(Q1_OFS_PARM0);
    const char *val = Q1_G_STRING(Q1_OFS_PARM1);
    if (style < 0 || style >= Q1_MAX_LIGHTSTYLES) {
        return;
    }
    Q_strlcpy(q1_sv.lightstyles[style], val ? val : "", sizeof(q1_sv.lightstyles[style]));

    if (q1_sv.state != Q1_SS_LOADING) {
        sizebuf_t *sb = HW_SV_WriteDest(Q1_MSG_ALL);
        if (sb) {
            SZ_WriteByte(sb, HW_SVC_LIGHTSTYLE);
            SZ_WriteByte(sb, style);
            SZ_WriteString(sb, q1_sv.lightstyles[style]);
        }
    }
}

/* #42: void(vector org, vector dmin, vector dmax, float color, float type, float count) particle2 */
static void HW_PF_particle2(void)
{
    const float *org  = Q1_G_VECTOR(Q1_OFS_PARM0);
    const float *dmin = Q1_G_VECTOR(Q1_OFS_PARM1);
    const float *dmax = Q1_G_VECTOR(Q1_OFS_PARM2);
    int color = (int)Q1_G_FLOAT(Q1_OFS_PARM3);
    int type  = (int)Q1_G_FLOAT(Q1_OFS_PARM4);
    int count = (int)Q1_G_FLOAT(Q1_OFS_PARM5);
    HW_SV_SendParticle2(org, dmin, dmax, color, type, count);
}

/* #48: void(vector org, vector dir, float color, float count) particle */
static void HW_PF_particle(void)
{
    const float *org = Q1_G_VECTOR(Q1_OFS_PARM0);
    const float *dir = Q1_G_VECTOR(Q1_OFS_PARM1);
    int color        = (int)Q1_G_FLOAT(Q1_OFS_PARM2);
    int count        = (int)Q1_G_FLOAT(Q1_OFS_PARM3);

    sizebuf_t *sb = HW_SV_WriteDest(QW_MSG_MULTICAST);
    if (!sb || !sb->data) {
        return;
    }
    SZ_WriteByte(sb, HW_SVC_PARTICLE);
    for (int i = 0; i < 3; i++) {
        Q1_MSG_WriteCoord(sb, org[i], 0);
    }
    for (int i = 0; i < 3; i++) {
        int v = Q_clip((int)(dir[i] * 16.0f), -128, 127);
        SZ_WriteByte(sb, v & 0xff);
    }
    SZ_WriteByte(sb, Q_clip(count, 0, 255));
    SZ_WriteByte(sb, color & 0xff);
    HW_SV_Multicast(org, QW_MULTICAST_PVS);
}

/* #52..#59: Write* into HexenWorld multicast / reliable / datagram / client buffer */
static sizebuf_t *HW_PF_WriteDest(void)
{
    return HW_SV_WriteDest((int)Q1_G_FLOAT(Q1_OFS_PARM0));
}

static void HW_PF_WriteByte(void)
{
    sizebuf_t *sb = HW_PF_WriteDest();
    if (sb) SZ_WriteByte(sb, (int)Q1_G_FLOAT(Q1_OFS_PARM1));
}

static void HW_PF_WriteChar(void)
{
    sizebuf_t *sb = HW_PF_WriteDest();
    if (sb) SZ_WriteByte(sb, (int)(int8_t)Q1_G_FLOAT(Q1_OFS_PARM1) & 0xff);
}

static void HW_PF_WriteShort(void)
{
    sizebuf_t *sb = HW_PF_WriteDest();
    if (sb) SZ_WriteShort(sb, (int)Q1_G_FLOAT(Q1_OFS_PARM1));
}

static void HW_PF_WriteLong(void)
{
    sizebuf_t *sb = HW_PF_WriteDest();
    if (sb) SZ_WriteLong(sb, (int)Q1_G_FLOAT(Q1_OFS_PARM1));
}

static void HW_PF_WriteCoord(void)
{
    sizebuf_t *sb = HW_PF_WriteDest();
    if (sb) Q1_MSG_WriteCoord(sb, Q1_G_FLOAT(Q1_OFS_PARM1), 0);
}

static void HW_PF_WriteAngle(void)
{
    sizebuf_t *sb = HW_PF_WriteDest();
    if (sb) Q1_MSG_WriteAngle(sb, Q1_G_FLOAT(Q1_OFS_PARM1), 0);
}

static void HW_PF_WriteString(void)
{
    sizebuf_t *sb = HW_PF_WriteDest();
    if (sb) SZ_WriteString(sb, Q1_G_STRING(Q1_OFS_PARM1));
}

static void HW_PF_WriteEntity(void)
{
    sizebuf_t *sb = HW_PF_WriteDest();
    if (sb) SZ_WriteShort(sb, Q1_G_EDICTNUM(Q1_OFS_PARM1));
}

/* #66: void(entity e, float class) setclass */
static void HW_PF_setclass(void)
{
    q1_edict_t *ent = Q1_G_EDICT(Q1_OFS_PARM0);
    int pclass = (int)Q1_G_FLOAT(Q1_OFS_PARM1);
    HW_SV_SetPlayerClass(ent, pclass);
}

/* #69: void(entity e) makestatic */
static void HW_PF_makestatic(void)
{
    q1_edict_t *ent = Q1_G_EDICT(Q1_OFS_PARM0);
    HW_SV_MakeStatic(ent);
    Q1_ED_Free(ent);
}

/* #70: void(string map) changelevel */
static void HW_PF_changelevel(void)
{
    const char *map = Q1_G_STRING(Q1_OFS_PARM0);
    HW_SV_ChangeLevel(map);
}

/* #73: void(entity client, string s, ...) centerprint */
static void HW_PF_centerprint(void)
{
    int entnum = Q1_G_EDICTNUM(Q1_OFS_PARM0);
    if (entnum < 1 || entnum > HW_MAX_CLIENTS) {
        return;
    }
    HW_SV_CenterPrint(entnum - 1, HW_PF_VarString(1));
}

/* #74: void(vector pos, string samp, float vol, float atten) ambientsound */
static void HW_PF_ambientsound(void)
{
    const float *pos = Q1_G_VECTOR(Q1_OFS_PARM0);
    const char *samp = Q1_G_STRING(Q1_OFS_PARM1);
    float vol        = Q1_G_FLOAT(Q1_OFS_PARM2);
    float atten      = Q1_G_FLOAT(Q1_OFS_PARM3);
    HW_SV_AmbientSound(pos, samp, vol, atten);
}

/* #78: void(entity e) setspawnparms */
static void HW_PF_setspawnparms(void)
{
    HW_SV_SetSpawnParms(Q1_G_EDICT(Q1_OFS_PARM0));
}

/* #79: void(entity client, float index) plaque_draw */
static void HW_PF_plaque_draw(void)
{
    int entnum = Q1_G_EDICTNUM(Q1_OFS_PARM0);
    int idx    = (int)Q1_G_FLOAT(Q1_OFS_PARM1);
    if (entnum >= 1 && entnum <= HW_MAX_CLIENTS) {
        HW_SV_PlaqueDraw(entnum - 1, idx);
    }
}

/* #80: void(vector org, vector e_size, float x_dir, float y_dir, float color, float count) rain_go */
static void HW_PF_rain_go(void)
{
    const float *org    = Q1_G_VECTOR(Q1_OFS_PARM0);
    const float *e_size = Q1_G_VECTOR(Q1_OFS_PARM1);
    float x_dir         = Q1_G_FLOAT(Q1_OFS_PARM2);
    float y_dir         = Q1_G_FLOAT(Q1_OFS_PARM3);
    int color           = (int)Q1_G_FLOAT(Q1_OFS_PARM4);
    int count           = (int)Q1_G_FLOAT(Q1_OFS_PARM5);
    HW_SV_SendRainEffect(org, e_size, x_dir, y_dir, color, count);
}

/* #81: void(vector org, float color, float radius, float counter) particleexplosion */
static void HW_PF_particleexplosion(void)
{
    const float *org = Q1_G_VECTOR(Q1_OFS_PARM0);
    int color   = (int)Q1_G_FLOAT(Q1_OFS_PARM1);
    int radius  = (int)Q1_G_FLOAT(Q1_OFS_PARM2);
    int counter = (int)Q1_G_FLOAT(Q1_OFS_PARM3);
    HW_SV_SendParticleExplosion(org, color, radius, counter);
}

/* #85: void(vector org, vector box, float color, float type, float count) particle3 */
static void HW_PF_particle3(void)
{
    const float *org = Q1_G_VECTOR(Q1_OFS_PARM0);
    const float *box = Q1_G_VECTOR(Q1_OFS_PARM1);
    int color = (int)Q1_G_FLOAT(Q1_OFS_PARM2);
    int type  = (int)Q1_G_FLOAT(Q1_OFS_PARM3);
    int count = (int)Q1_G_FLOAT(Q1_OFS_PARM4);
    HW_SV_SendParticle3(org, box, color, type, count);
}

/* #86: void(vector org, float radius, float color, float type, float count) particle4 */
static void HW_PF_particle4(void)
{
    const float *org = Q1_G_VECTOR(Q1_OFS_PARM0);
    float radius     = Q1_G_FLOAT(Q1_OFS_PARM1);
    int color        = (int)Q1_G_FLOAT(Q1_OFS_PARM2);
    int type         = (int)Q1_G_FLOAT(Q1_OFS_PARM3);
    int count        = (int)Q1_G_FLOAT(Q1_OFS_PARM4);
    HW_SV_SendParticle4(org, radius, color, type, count);
}

/* #88: void() starteffect (reads effect args previously written via Write*(MSG_MULTICAST)) */
static void HW_PF_starteffect(void)
{
    HW_SV_StartEffectFromMulticast();
}

/* #89: void(float idx) endeffect */
static void HW_PF_endeffect(void)
{
    int idx = (int)Q1_G_FLOAT(Q1_OFS_PARM0);
    HW_SV_EndEffect(idx);
}

/* #99: void(entity killer, entity killee) logfrag */
static void HW_PF_logfrag(void)
{
    q1_edict_t *ent1 = Q1_G_EDICT(Q1_OFS_PARM0);
    q1_edict_t *ent2 = Q1_G_EDICT(Q1_OFS_PARM1);
    HW_SV_LogFrag(ent1, ent2);
}

/* #100: string(entity e, string key) infokey */
static void HW_PF_infokey(void)
{
    q1_edict_t *ent = Q1_G_EDICT(Q1_OFS_PARM0);
    const char *key = Q1_G_STRING(Q1_OFS_PARM1);
    const char *val = HW_SV_InfoKey(ent, key);
    Q1_G_INT(Q1_OFS_RETURN) = Q1_PR_TempString(val ? val : "");
}

/* #101: float(string s) stof */
static void HW_PF_stof(void)
{
    const char *s = Q1_G_STRING(Q1_OFS_PARM0);
    Q1_G_FLOAT(Q1_OFS_RETURN) = (s && *s) ? (float)atof(s) : 0.0f;
}

/* #102: void(vector where, float set) multicast */
static void HW_PF_multicast(void)
{
    const float *org = Q1_G_VECTOR(Q1_OFS_PARM0);
    int to = (int)Q1_G_FLOAT(Q1_OFS_PARM1);
    HW_SV_Multicast(org, to);
}

/* #103: void(float idx, vector pos, vector vel) turneffect */
static void HW_PF_turneffect(void)
{
    int idx = (int)Q1_G_FLOAT(Q1_OFS_PARM0);
    const float *pos = Q1_G_VECTOR(Q1_OFS_PARM1);
    const float *vel = Q1_G_VECTOR(Q1_OFS_PARM2);
    HW_SV_TurnEffect(idx, pos, vel);
}

/* #104: void(float idx, float type, float flags, vector pos, vector vel) updateeffect */
static void HW_PF_updateeffect(void)
{
    int idx   = (int)Q1_G_FLOAT(Q1_OFS_PARM0);
    int type  = (int)Q1_G_FLOAT(Q1_OFS_PARM1);
    int flags = (int)Q1_G_FLOAT(Q1_OFS_PARM2);
    const float *pos = Q1_G_VECTOR(Q1_OFS_PARM3);
    const float *vel = Q1_G_VECTOR(Q1_OFS_PARM4);
    HW_SV_UpdateEffect(idx, type, flags, pos, vel);
}

/* #105: void(float seed) setseed */
static void HW_PF_setseed(void)
{
    HW_SV_SetSeed((int)Q1_G_FLOAT(Q1_OFS_PARM0));
}

/* #106: float() seedrand */
static void HW_PF_seedrand(void)
{
    Q1_G_FLOAT(Q1_OFS_RETURN) = HW_SV_SeedRand();
}

/* #107: void() multieffect */
static void HW_PF_multieffect(void)
{
    HW_SV_MultiEffect();
}

/* #108: float() getmeid */
static void HW_PF_getmeid(void)
{
    Q1_G_FLOAT(Q1_OFS_RETURN) = (float)HW_SV_GetMultiEffectId();
}

/* #109: void(entity e, string sample) weapon_sound */
static void HW_PF_weapon_sound(void)
{
    q1_edict_t *ent = Q1_G_EDICT(Q1_OFS_PARM0);
    const char *sample = Q1_G_STRING(Q1_OFS_PARM1);
    if (!ent || !sample || !sample[0]) {
        return;
    }
    int idx = Q1_SV_SoundIndex(sample);
    if (idx > 0 && q1_pr.h2_f.wpn_sound >= 0) {
        H2_E_SetFloat(ent, q1_pr.h2_f.wpn_sound, (float)idx);
    }
}

/* #110: void(string s1, string s2) bcenterprint2 */
static void HW_PF_bcenterprint2(void)
{
    const char *s1 = Q1_G_STRING(Q1_OFS_PARM0);
    const char *s2 = Q1_G_STRING(Q1_OFS_PARM1);
    char buf[1024];
    Q_snprintf(buf, sizeof(buf), "%s%s", s1 ? s1 : "", s2 ? s2 : "");
    HW_SV_BroadcastCenterPrint(buf);
}

/* #111: void(entity client, float level, float str_index) print_indexed */
static void HW_PF_print_indexed(void)
{
    int entnum = Q1_G_EDICTNUM(Q1_OFS_PARM0);
    int level  = (int)Q1_G_FLOAT(Q1_OFS_PARM1);
    int idx    = (int)Q1_G_FLOAT(Q1_OFS_PARM2);
    if (entnum >= 1 && entnum <= HW_MAX_CLIENTS) {
        HW_SV_IndexedPrint(entnum - 1, level, idx, false);
    } else {
        HW_SV_IndexedPrint(-1, level, idx, true);
    }
}

/* #112: void(entity client, string s1, string s2) centerprint2 */
static void HW_PF_centerprint2(void)
{
    int entnum = Q1_G_EDICTNUM(Q1_OFS_PARM0);
    if (entnum < 1 || entnum > HW_MAX_CLIENTS) {
        return;
    }
    const char *s1 = Q1_G_STRING(Q1_OFS_PARM1);
    const char *s2 = Q1_G_STRING(Q1_OFS_PARM2);
    char buf[1024];
    Q_snprintf(buf, sizeof(buf), "%s%s", s1 ? s1 : "", s2 ? s2 : "");
    HW_SV_CenterPrint(entnum - 1, buf);
}

/* #113: void(entity target, float level, entity who) name_print */
static void HW_PF_name_print(void)
{
    int target = Q1_G_EDICTNUM(Q1_OFS_PARM0);
    int level  = (int)Q1_G_FLOAT(Q1_OFS_PARM1);
    int who    = Q1_G_EDICTNUM(Q1_OFS_PARM2);
    if (who < 1 || who > HW_MAX_CLIENTS) {
        return;
    }
    if (target >= 1 && target <= HW_MAX_CLIENTS) {
        HW_SV_NamePrint(target - 1, level, who - 1, false);
    } else {
        HW_SV_NamePrint(-1, level, who - 1, true);
    }
}

/* #114: void(entity e, float channel) StopSound */
static void HW_PF_StopSound(void)
{
    q1_edict_t *ent = Q1_G_EDICT(Q1_OFS_PARM0);
    int channel = (int)Q1_G_FLOAT(Q1_OFS_PARM1);
    HW_SV_StopSound(ent, channel);
}

/* #115: void(entity e, float channel) UpdateSoundPos */
static void HW_PF_UpdateSoundPos(void)
{
    q1_edict_t *ent = Q1_G_EDICT(Q1_OFS_PARM0);
    int channel = (int)Q1_G_FLOAT(Q1_OFS_PARM1);
    HW_SV_UpdateSoundPos(ent, channel);
}

/* #119: void(entity e, float team) setsiegeteam */
static void HW_PF_setsiegeteam(void)
{
    q1_edict_t *ent = Q1_G_EDICT(Q1_OFS_PARM0);
    int team = (int)Q1_G_FLOAT(Q1_OFS_PARM1);
    HW_SV_SetSiegeTeam(ent, team);
}

/* #120: void() updateSiegeInfo */
static void HW_PF_updateSiegeInfo(void)
{
    HW_SV_UpdateSiegeInfo();
}

/* Exact 121-entry HexenWorld pr_builtin[] table (indices 0..120 per Raven/uhexen2 H2W) */
q1_builtin_t hw_pr_builtins[] = {
    [0]   = HW_PF_Ignore,
    [1]   = HW_PF_H2_1,                /* makevectors */
    [2]   = HW_PF_H2_2,                /* setorigin */
    [3]   = HW_PF_H2_3,                /* setmodel */
    [4]   = HW_PF_H2_4,                /* setsize */
    [5]   = HW_PF_lightstylestatic,    /* lightstylestatic */
    [6]   = HW_PF_H2_6,                /* break */
    [7]   = HW_PF_H2_7,                /* random */
    [8]   = HW_PF_sound,               /* sound */
    [9]   = HW_PF_H2_9,                /* normalize */
    [10]  = HW_PF_H2_10,               /* error */
    [11]  = HW_PF_H2_11,               /* objerror */
    [12]  = HW_PF_H2_12,               /* vlen */
    [13]  = HW_PF_H2_13,               /* vectoyaw */
    [14]  = HW_PF_H2_14,               /* spawn */
    [15]  = HW_PF_H2_15,               /* remove */
    [16]  = HW_PF_H2_16,               /* traceline */
    [17]  = HW_PF_H2_17,               /* checkclient */
    [18]  = HW_PF_H2_18,               /* find */
    [19]  = HW_PF_H2_19,               /* precache_sound */
    [20]  = HW_PF_H2_20,               /* precache_model */
    [21]  = HW_PF_stuffcmd,            /* stuffcmd */
    [22]  = HW_PF_H2_22,               /* findradius */
    [23]  = HW_PF_bprint,              /* bprint (level, ...) */
    [24]  = HW_PF_sprint,              /* sprint (client, level, ...) */
    [25]  = HW_PF_H2_25,               /* dprint */
    [26]  = HW_PF_H2_26,               /* ftos */
    [27]  = HW_PF_H2_27,               /* vtos */
    [28]  = HW_PF_H2_28,               /* coredump */
    [29]  = HW_PF_H2_29,               /* traceon */
    [30]  = HW_PF_H2_30,               /* traceoff */
    [31]  = HW_PF_H2_31,               /* eprint */
    [32]  = HW_PF_H2_32,               /* walkmove */
    [33]  = HW_PF_H2_33,               /* tracearea */
    [34]  = HW_PF_H2_34,               /* droptofloor */
    [35]  = HW_PF_lightstyle,          /* lightstyle */
    [36]  = HW_PF_H2_36,               /* rint */
    [37]  = HW_PF_H2_37,               /* floor */
    [38]  = HW_PF_H2_38,               /* ceil */
    [39]  = HW_PF_Ignore,
    [40]  = HW_PF_H2_40,               /* checkbottom */
    [41]  = HW_PF_H2_41,               /* pointcontents */
    [42]  = HW_PF_particle2,           /* particle2 */
    [43]  = HW_PF_H2_43,               /* fabs */
    [44]  = HW_PF_H2_44,               /* aim */
    [45]  = HW_PF_H2_45,               /* cvar */
    [46]  = HW_PF_H2_46,               /* localcmd */
    [47]  = HW_PF_H2_47,               /* nextent */
    [48]  = HW_PF_particle,            /* particle */
    [49]  = HW_PF_H2_49,               /* changeyaw */
    [50]  = HW_PF_H2_50,               /* vhlen */
    [51]  = HW_PF_H2_51,               /* vectoangles */
    [52]  = HW_PF_WriteByte,           /* WriteByte */
    [53]  = HW_PF_WriteChar,           /* WriteChar */
    [54]  = HW_PF_WriteShort,          /* WriteShort */
    [55]  = HW_PF_WriteLong,           /* WriteLong */
    [56]  = HW_PF_WriteCoord,          /* WriteCoord */
    [57]  = HW_PF_WriteAngle,          /* WriteAngle */
    [58]  = HW_PF_WriteString,         /* WriteString */
    [59]  = HW_PF_WriteEntity,         /* WriteEntity */
    [60]  = HW_PF_H2_60,               /* dprintf */
    [61]  = HW_PF_H2_61,               /* cos */
    [62]  = HW_PF_H2_62,               /* sin */
    [63]  = HW_PF_H2_63,               /* AdvanceFrame */
    [64]  = HW_PF_H2_64,               /* dprintv */
    [65]  = HW_PF_H2_65,               /* RewindFrame */
    [66]  = HW_PF_setclass,            /* setclass */
    [67]  = HW_PF_H2_67,               /* movetogoal */
    [68]  = HW_PF_H2_68,               /* precache_file */
    [69]  = HW_PF_makestatic,          /* makestatic */
    [70]  = HW_PF_changelevel,         /* changelevel */
    [71]  = HW_PF_H2_71,               /* lightstylevalue */
    [72]  = HW_PF_H2_72,               /* cvar_set */
    [73]  = HW_PF_centerprint,         /* centerprint */
    [74]  = HW_PF_ambientsound,        /* ambientsound */
    [75]  = HW_PF_H2_75,               /* precache_model2 */
    [76]  = HW_PF_H2_76,               /* precache_sound2 */
    [77]  = HW_PF_H2_77,               /* precache_file2 */
    [78]  = HW_PF_setspawnparms,       /* setspawnparms */
    [79]  = HW_PF_plaque_draw,         /* plaque_draw */
    [80]  = HW_PF_rain_go,             /* rain_go */
    [81]  = HW_PF_particleexplosion,   /* particleexplosion */
    [82]  = HW_PF_H2_82,               /* movestep */
    [83]  = HW_PF_H2_83,               /* advanceweaponframe */
    [84]  = HW_PF_H2_84,               /* sqrt */
    [85]  = HW_PF_particle3,           /* particle3 */
    [86]  = HW_PF_particle4,           /* particle4 */
    [87]  = HW_PF_H2_87,               /* setpuzzlemodel */
    [88]  = HW_PF_starteffect,         /* starteffect */
    [89]  = HW_PF_endeffect,           /* endeffect */
    [90]  = HW_PF_H2_90,               /* precache_puzzle_model */
    [91]  = HW_PF_H2_91,               /* concatv */
    [92]  = HW_PF_H2_92,               /* getstring */
    [93]  = HW_PF_H2_93,               /* spawntemp */
    [94]  = HW_PF_H2_94,               /* v_factor */
    [95]  = HW_PF_H2_95,               /* v_factorrange */
    [96]  = HW_PF_H2_96,               /* precache_sound3 */
    [97]  = HW_PF_H2_97,               /* precache_model3 */
    [98]  = HW_PF_H2_98,               /* precache_file3 */
    [99]  = HW_PF_logfrag,             /* logfrag */
    [100] = HW_PF_infokey,             /* infokey */
    [101] = HW_PF_stof,                /* stof */
    [102] = HW_PF_multicast,           /* multicast */
    [103] = HW_PF_turneffect,          /* turneffect */
    [104] = HW_PF_updateeffect,        /* updateeffect */
    [105] = HW_PF_setseed,             /* setseed */
    [106] = HW_PF_seedrand,            /* seedrand */
    [107] = HW_PF_multieffect,         /* multieffect */
    [108] = HW_PF_getmeid,             /* getmeid */
    [109] = HW_PF_weapon_sound,        /* weapon_sound */
    [110] = HW_PF_bcenterprint2,       /* bcenterprint2 */
    [111] = HW_PF_print_indexed,       /* print_indexed */
    [112] = HW_PF_centerprint2,        /* centerprint2 */
    [113] = HW_PF_name_print,          /* name_print */
    [114] = HW_PF_StopSound,           /* StopSound */
    [115] = HW_PF_UpdateSoundPos,      /* UpdateSoundPos */
    [116] = HW_PF_H2_19,               /* precache_sound4 */
    [117] = HW_PF_H2_20,               /* precache_model4 */
    [118] = HW_PF_H2_68,               /* precache_file4 */
    [119] = HW_PF_setsiegeteam,        /* setsiegeteam */
    [120] = HW_PF_updateSiegeInfo,     /* updateSiegeInfo */
};

const int hw_pr_numbuiltins = (int)q_countof(hw_pr_builtins);
