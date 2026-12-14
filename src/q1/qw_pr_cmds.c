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

#include "q1/qw_defs.h"
#include "q1/q1_progs.h"
#include "q1/q1_server.h"
#include "q1/q1_world.h"
#include "q1/q1_net.h"
#include "common/cmd.h"
#include "common/common.h"
#include "common/cvar.h"
#include "common/math.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static char *QW_PF_VarString(int first)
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

static void QW_PF_Ignore(void)
{
    Q1_G_FLOAT(Q1_OFS_RETURN) = 0.0f;
}

static void QW_PF_DelegateCore(int num)
{
    q1_builtin_t fn = Q1_PR_GetCoreBuiltin(num);
    if (fn) {
        fn();
    }
}

#define QW_WRAP_CORE(N) static void QW_PF_Core_##N(void) { QW_PF_DelegateCore(N); }
QW_WRAP_CORE(1)  QW_WRAP_CORE(2)  QW_WRAP_CORE(3)  QW_WRAP_CORE(4)
QW_WRAP_CORE(6)  QW_WRAP_CORE(7)  QW_WRAP_CORE(9)  QW_WRAP_CORE(10)
QW_WRAP_CORE(11) QW_WRAP_CORE(12) QW_WRAP_CORE(13) QW_WRAP_CORE(14)
QW_WRAP_CORE(15) QW_WRAP_CORE(16) QW_WRAP_CORE(17) QW_WRAP_CORE(18)
QW_WRAP_CORE(19) QW_WRAP_CORE(20) QW_WRAP_CORE(22) QW_WRAP_CORE(25)
QW_WRAP_CORE(26) QW_WRAP_CORE(27) QW_WRAP_CORE(28) QW_WRAP_CORE(29)
QW_WRAP_CORE(30) QW_WRAP_CORE(31) QW_WRAP_CORE(32) QW_WRAP_CORE(34)
QW_WRAP_CORE(36) QW_WRAP_CORE(37) QW_WRAP_CORE(38) QW_WRAP_CORE(40)
QW_WRAP_CORE(41) QW_WRAP_CORE(43) QW_WRAP_CORE(45) QW_WRAP_CORE(46)
QW_WRAP_CORE(47) QW_WRAP_CORE(49) QW_WRAP_CORE(51) QW_WRAP_CORE(60)
QW_WRAP_CORE(61) QW_WRAP_CORE(62) QW_WRAP_CORE(63) QW_WRAP_CORE(64)
QW_WRAP_CORE(67) QW_WRAP_CORE(68) QW_WRAP_CORE(72) QW_WRAP_CORE(75)
QW_WRAP_CORE(76) QW_WRAP_CORE(77)
#undef QW_WRAP_CORE

/* #8: void(entity e, float chan, string samp, float vol, float atten) sound */
static void QW_PF_sound(void)
{
    q1_edict_t *entity = Q1_G_EDICT(Q1_OFS_PARM0);
    int channel        = (int)Q1_G_FLOAT(Q1_OFS_PARM1);
    const char *sample = Q1_G_STRING(Q1_OFS_PARM2);
    int volume         = (int)(Q1_G_FLOAT(Q1_OFS_PARM3) * 255.0f);
    float attenuation  = Q1_G_FLOAT(Q1_OFS_PARM4);

    QW_SV_StartSound(entity, channel, sample, volume, attenuation);
}

/* #21: void(entity client, string s) stuffcmd */
static void QW_PF_stuffcmd(void)
{
    int entnum = Q1_G_EDICTNUM(Q1_OFS_PARM0);
    if (entnum < 1 || entnum > QW_MAX_CLIENTS) {
        return;
    }
    const char *str = Q1_G_STRING(Q1_OFS_PARM1);
    QW_SV_StuffCmd(entnum - 1, str ? str : "");
}

/* #23: void(float level, string s, ...) bprint (or NQ fallback void(string s, ...)) */
static void QW_PF_bprint(void)
{
    if (q1_pr.is_qw) {
        int level = (int)Q1_G_FLOAT(Q1_OFS_PARM0);
        const char *s = QW_PF_VarString(1);
        QW_SV_BroadcastPrint(level, s);
    } else {
        const char *s = QW_PF_VarString(0);
        QW_SV_BroadcastPrint(QW_PRINT_HIGH, s);
    }
}

/* #24: void(entity client, float level, string s, ...) sprint (or NQ fallback) */
static void QW_PF_sprint(void)
{
    int entnum = Q1_G_EDICTNUM(Q1_OFS_PARM0);
    if (entnum < 1 || entnum > QW_MAX_CLIENTS) {
        return;
    }
    if (q1_pr.is_qw) {
        int level = (int)Q1_G_FLOAT(Q1_OFS_PARM1);
        const char *s = QW_PF_VarString(2);
        QW_SV_ClientPrint(entnum - 1, level, s);
    } else {
        const char *s = QW_PF_VarString(1);
        QW_SV_ClientPrint(entnum - 1, QW_PRINT_HIGH, s);
    }
}

/* #35: void(float style, string value) lightstyle */
static void QW_PF_lightstyle(void)
{
    int style = (int)Q1_G_FLOAT(Q1_OFS_PARM0);
    const char *val = Q1_G_STRING(Q1_OFS_PARM1);
    if (style < 0 || style >= Q1_MAX_LIGHTSTYLES) {
        return;
    }
    Q_strlcpy(q1_sv.lightstyles[style], val ? val : "", sizeof(q1_sv.lightstyles[style]));

    if (q1_sv.state != Q1_SS_LOADING) {
        sizebuf_t *sb = QW_SV_WriteDest(Q1_MSG_ALL);
        if (sb) {
            SZ_WriteByte(sb, QW_SVC_LIGHTSTYLE);
            SZ_WriteByte(sb, style);
            SZ_WriteString(sb, q1_sv.lightstyles[style]);
        }
    }
}

/* #44: vector(entity e, float speed) aim — respects QW "noaim" userinfo */
static void QW_PF_aim(void)
{
    q1_edict_t *ent = Q1_G_EDICT(Q1_OFS_PARM0);
    if (QW_SV_ClientNoAim(ent)) {
        VectorCopy(q1_pr.global_struct->v_forward, Q1_G_VECTOR(Q1_OFS_RETURN));
        return;
    }
    QW_PF_DelegateCore(44);
}

/* #48: particle — no-op in QuakeWorld (QW uses TE_BLOOD/TE_GUNSHOT/multicast) */
static void QW_PF_particle(void)
{
}

/* #52..#59: Write* into QW destinations (including MSG_MULTICAST = 4) */
static sizebuf_t *QW_WriteDest(void)
{
    return QW_SV_WriteDest((int)Q1_G_FLOAT(Q1_OFS_PARM0));
}

static void QW_PF_WriteByte(void)
{
    sizebuf_t *sb = QW_WriteDest();
    if (sb) SZ_WriteByte(sb, (int)Q1_G_FLOAT(Q1_OFS_PARM1));
}

static void QW_PF_WriteChar(void)
{
    sizebuf_t *sb = QW_WriteDest();
    if (sb) SZ_WriteByte(sb, (int)Q1_G_FLOAT(Q1_OFS_PARM1) & 0xff);
}

static void QW_PF_WriteShort(void)
{
    sizebuf_t *sb = QW_WriteDest();
    if (sb) SZ_WriteShort(sb, (int)Q1_G_FLOAT(Q1_OFS_PARM1));
}

static void QW_PF_WriteLong(void)
{
    sizebuf_t *sb = QW_WriteDest();
    if (sb) SZ_WriteLong(sb, (int)Q1_G_FLOAT(Q1_OFS_PARM1));
}

static void QW_PF_WriteCoord(void)
{
    sizebuf_t *sb = QW_WriteDest();
    if (sb) Q1_MSG_WriteCoord(sb, Q1_G_FLOAT(Q1_OFS_PARM1), 0u);
}

static void QW_PF_WriteAngle(void)
{
    sizebuf_t *sb = QW_WriteDest();
    if (sb) Q1_MSG_WriteAngle(sb, Q1_G_FLOAT(Q1_OFS_PARM1), 0u);
}

static void QW_PF_WriteString(void)
{
    sizebuf_t *sb = QW_WriteDest();
    if (sb) SZ_WriteString(sb, Q1_G_STRING(Q1_OFS_PARM1));
}

static void QW_PF_WriteEntity(void)
{
    sizebuf_t *sb = QW_WriteDest();
    if (sb) SZ_WriteShort(sb, Q1_G_EDICTNUM(Q1_OFS_PARM1));
}

/* #69: void(entity ent) makestatic */
static void QW_PF_makestatic(void)
{
    q1_edict_t *ent = Q1_G_EDICT(Q1_OFS_PARM0);
    QW_SV_MakeStatic(ent);
    Q1_ED_Free(ent);
}

/* #70: void(string map) changelevel */
static void QW_PF_changelevel(void)
{
    const char *s = Q1_G_STRING(Q1_OFS_PARM0);
    QW_SV_ChangeLevel(s ? s : "");
}

/* #73: void(entity client, string s, ...) centerprint */
static void QW_PF_centerprint(void)
{
    int entnum = Q1_G_EDICTNUM(Q1_OFS_PARM0);
    if (entnum < 1 || entnum > QW_MAX_CLIENTS) {
        return;
    }
    const char *s = QW_PF_VarString(1);
    QW_SV_CenterPrint(entnum - 1, s);
}

/* #74: void(vector pos, string samp, float vol, float atten) ambientsound */
static void QW_PF_ambientsound(void)
{
    const float *pos = Q1_G_VECTOR(Q1_OFS_PARM0);
    const char *samp = Q1_G_STRING(Q1_OFS_PARM1);
    float vol        = Q1_G_FLOAT(Q1_OFS_PARM2);
    float atten      = Q1_G_FLOAT(Q1_OFS_PARM3);
    QW_SV_AmbientSound(pos, samp ? samp : "", vol, atten);
}

/* #78: void(entity e) setspawnparms */
static void QW_PF_setspawnparms(void)
{
    q1_edict_t *ent = Q1_G_EDICT(Q1_OFS_PARM0);
    QW_SV_SetSpawnParms(ent);
}

/* #79: void(entity killer, entity killee) logfrag */
static void QW_PF_logfrag(void)
{
    q1_edict_t *e1 = Q1_G_EDICT(Q1_OFS_PARM0);
    q1_edict_t *e2 = Q1_G_EDICT(Q1_OFS_PARM1);
    QW_SV_LogFrag(e1, e2);
}

/* #80: string(entity e, string key) infokey */
static void QW_PF_infokey(void)
{
    q1_edict_t *e = Q1_G_EDICT(Q1_OFS_PARM0);
    const char *key = Q1_G_STRING(Q1_OFS_PARM1);
    const char *val = QW_SV_InfoKey(e, key ? key : "");
    Q1_G_INT(Q1_OFS_RETURN) = Q1_PR_TempString(val ? val : "");
}

/* #81: float(string s) stof */
static void QW_PF_stof(void)
{
    const char *s = Q1_G_STRING(Q1_OFS_PARM0);
    Q1_G_FLOAT(Q1_OFS_RETURN) = (s && s[0]) ? (float)atof(s) : 0.0f;
}

/* #82: void(vector where, float set) multicast */
static void QW_PF_multicast(void)
{
    const float *org = Q1_G_VECTOR(Q1_OFS_PARM0);
    int to = (int)Q1_G_FLOAT(Q1_OFS_PARM1);
    QW_SV_Multicast(org, to);
}

q1_builtin_t qw_pr_builtins[] = {
    [0]  = QW_PF_Ignore,
    [1]  = QW_PF_Core_1,
    [2]  = QW_PF_Core_2,
    [3]  = QW_PF_Core_3,
    [4]  = QW_PF_Core_4,
    [5]  = QW_PF_Ignore,
    [6]  = QW_PF_Core_6,
    [7]  = QW_PF_Core_7,
    [8]  = QW_PF_sound,
    [9]  = QW_PF_Core_9,
    [10] = QW_PF_Core_10,
    [11] = QW_PF_Core_11,
    [12] = QW_PF_Core_12,
    [13] = QW_PF_Core_13,
    [14] = QW_PF_Core_14,
    [15] = QW_PF_Core_15,
    [16] = QW_PF_Core_16,
    [17] = QW_PF_Core_17,
    [18] = QW_PF_Core_18,
    [19] = QW_PF_Core_19,
    [20] = QW_PF_Core_20,
    [21] = QW_PF_stuffcmd,
    [22] = QW_PF_Core_22,
    [23] = QW_PF_bprint,
    [24] = QW_PF_sprint,
    [25] = QW_PF_Core_25,
    [26] = QW_PF_Core_26,
    [27] = QW_PF_Core_27,
    [28] = QW_PF_Core_28,
    [29] = QW_PF_Core_29,
    [30] = QW_PF_Core_30,
    [31] = QW_PF_Core_31,
    [32] = QW_PF_Core_32,
    [33] = QW_PF_Ignore,
    [34] = QW_PF_Core_34,
    [35] = QW_PF_lightstyle,
    [36] = QW_PF_Core_36,
    [37] = QW_PF_Core_37,
    [38] = QW_PF_Core_38,
    [39] = QW_PF_Ignore,
    [40] = QW_PF_Core_40,
    [41] = QW_PF_Core_41,
    [42] = QW_PF_Ignore,
    [43] = QW_PF_Core_43,
    [44] = QW_PF_aim,
    [45] = QW_PF_Core_45,
    [46] = QW_PF_Core_46,
    [47] = QW_PF_Core_47,
    [48] = QW_PF_particle,
    [49] = QW_PF_Core_49,
    [50] = QW_PF_Ignore,
    [51] = QW_PF_Core_51,
    [52] = QW_PF_WriteByte,
    [53] = QW_PF_WriteChar,
    [54] = QW_PF_WriteShort,
    [55] = QW_PF_WriteLong,
    [56] = QW_PF_WriteCoord,
    [57] = QW_PF_WriteAngle,
    [58] = QW_PF_WriteString,
    [59] = QW_PF_WriteEntity,
    [60] = QW_PF_Core_60,
    [61] = QW_PF_Core_61,
    [62] = QW_PF_Core_62,
    [63] = QW_PF_Core_63,
    [64] = QW_PF_Core_64,
    [65] = QW_PF_Ignore,
    [66] = QW_PF_Ignore,
    [67] = QW_PF_Core_67,
    [68] = QW_PF_Core_68,
    [69] = QW_PF_makestatic,
    [70] = QW_PF_changelevel,
    [71] = QW_PF_Ignore,
    [72] = QW_PF_Core_72,
    [73] = QW_PF_centerprint,
    [74] = QW_PF_ambientsound,
    [75] = QW_PF_Core_75,
    [76] = QW_PF_Core_76,
    [77] = QW_PF_Core_77,
    [78] = QW_PF_setspawnparms,
    [79] = QW_PF_logfrag,
    [80] = QW_PF_infokey,
    [81] = QW_PF_stof,
    [82] = QW_PF_multicast,
};

const int qw_pr_numbuiltins = (int)q_countof(qw_pr_builtins);
