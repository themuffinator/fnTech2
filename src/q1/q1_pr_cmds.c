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

#include "q1/q1_progs.h"
#include "q1/h2_defs.h"
#include "q1/q1_effectinfo.h"
#include "q1/q1_loc.h"
#include "q1/q1_server.h"
#include "q1/q1_world.h"
#include "q1/q1_net.h"
#include "common/bsp.h"
#include "common/cmd.h"
#include "common/common.h"
#include "common/crc.h"
#include "common/cvar.h"
#include "common/files.h"
#include "common/math.h"
#include "common/sizebuf.h"
#include "common/zone.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static char *Q1_PF_VarString(int first)
{
    static char out[4096];
    out[0] = '\0';
    if (first < q1_pr.argc && Q1_Loc_Count() > 0) {
        const char *fmt = Q1_G_STRING(Q1_OFS_PARM0 + first * 3);
        if (fmt && strchr(fmt, '$')) {
            char expanded[2048];
            Q1_Loc_Expand(fmt, expanded, sizeof(expanded));
            if (strstr(expanded, "{0}") || strstr(expanded, "{}")) {
                const char *args[8];
                int nargs = 0;
                for (int i = first + 1; i < q1_pr.argc && nargs < 8; i++) {
                    args[nargs++] = Q1_G_STRING(Q1_OFS_PARM0 + i * 3);
                }
                Q1_Loc_ExpandArgs(fmt, args, nargs, out, sizeof(out));
                return out;
            }
        }
    }
    for (int i = first; i < q1_pr.argc; i++) {
        char part[1024];
        const char *raw = Q1_G_STRING(Q1_OFS_PARM0 + i * 3);
        if (Q1_Loc_Count() > 0 && raw && strchr(raw, '$')) {
            Q1_Loc_Expand(raw, part, sizeof(part));
            Q_strlcat(out, part, sizeof(out));
        } else {
            Q_strlcat(out, raw, sizeof(out));
        }
    }
    return out;
}

static q1_string_t Q1_PF_TempString(const char *s)
{
    return Q1_PR_TempString(s);
}

static void Q1_PF_Fixme(void)
{
    Q1_PR_RunError("unimplemented builtin");
}

static void Q1_PF_makevectors(void)
{
    AngleVectors(Q1_G_VECTOR(Q1_OFS_PARM0),
                 q1_pr.global_struct->v_forward,
                 q1_pr.global_struct->v_right,
                 q1_pr.global_struct->v_up);
}

static void Q1_PF_setorigin(void)
{
    q1_edict_t *e = Q1_G_EDICT(Q1_OFS_PARM0);
    const float *org = Q1_G_VECTOR(Q1_OFS_PARM1);
    VectorCopy(org, e->v.origin);
    Q1_SV_LinkEdict(e, false);
}

static void Q1_SetMinMaxSize(q1_edict_t *e, const float *minv, const float *maxv)
{
    for (int i = 0; i < 3; i++) {
        if (minv[i] > maxv[i]) {
            Q1_PR_RunError("backwards mins/maxs");
        }
    }
    VectorCopy(minv, e->v.mins);
    VectorCopy(maxv, e->v.maxs);
    VectorSubtract(maxv, minv, e->v.size);
    Q1_SV_LinkEdict(e, false);
}

static void Q1_PF_setsize(void)
{
    q1_edict_t *e = Q1_G_EDICT(Q1_OFS_PARM0);
    Q1_SetMinMaxSize(e, Q1_G_VECTOR(Q1_OFS_PARM1), Q1_G_VECTOR(Q1_OFS_PARM2));
}

static void Q1_PF_setmodel(void)
{
    q1_edict_t *e = Q1_G_EDICT(Q1_OFS_PARM0);
    const char *m = Q1_G_STRING(Q1_OFS_PARM1);

    int idx = 0;
    if (m && m[0]) {
        idx = Q1_SV_ModelIndex(m);
        if (idx <= 0) {
            Q1_PR_RunError("no precache: %s", m);
        }
    }

    e->v.model = Q1_G_INT(Q1_OFS_PARM1);
    e->v.modelindex = (float)idx;

    if (idx > 0 && m && m[0] == '*' && q1_sv.worldmodel && q1_sv.worldmodel->q1_data) {
        int sub = atoi(m + 1);
        if (sub >= 0 && sub < q1_sv.worldmodel->q1_data->num_submodels) {
            const q1_submodel_t *sm = &q1_sv.worldmodel->q1_data->submodels[sub];
            Q1_SetMinMaxSize(e, sm->mins, sm->maxs);
            return;
        }
    } else if (idx > 0 && q1_sv.models[idx] && q1_sv.models[idx]->q1_data &&
               q1_sv.models[idx]->q1_data->num_submodels > 0) {
        const q1_submodel_t *sm = &q1_sv.models[idx]->q1_data->submodels[0];
        Q1_SetMinMaxSize(e, sm->mins, sm->maxs);
        return;
    }

    if (q1_pr.is_hexen2 && idx > 0) {
        vec3_t h2_min = { -10.0f, -10.0f, -10.0f };
        vec3_t h2_max = {  10.0f,  10.0f,  10.0f };
        Q1_SetMinMaxSize(e, h2_min, h2_max);
        return;
    }

    Q1_SetMinMaxSize(e, vec3_origin, vec3_origin);
}

static void Q1_PF_bprint(void)
{
    Q1_SV_BroadcastPrintf("%s", Q1_PF_VarString(0));
}

static void Q1_PF_sprint(void)
{
    int entnum = Q1_G_EDICTNUM(Q1_OFS_PARM0);
    const char *s = Q1_PF_VarString(1);

    if (entnum < 1 || entnum > q1_svs.maxclients) {
        Com_DPrintf("Q1_PF_sprint: tried to sprint to a non-client (%d)\n", entnum);
        return;
    }
    q1_client_t *client = &q1_svs.clients[entnum - 1];
    if (!client->active) return;

    SZ_WriteByte(&client->message, Q1_SVC_PRINT);
    SZ_WriteString(&client->message, s);
}

static void Q1_PF_centerprint(void)
{
    int entnum = Q1_G_EDICTNUM(Q1_OFS_PARM0);
    const char *s = Q1_PF_VarString(1);

    if (entnum < 1 || entnum > q1_svs.maxclients) {
        return;
    }
    q1_client_t *client = &q1_svs.clients[entnum - 1];
    if (!client->active) return;

    SZ_WriteByte(&client->message, Q1_SVC_CENTERPRINT);
    SZ_WriteString(&client->message, s);
}

static void Q1_PF_normalize(void)
{
    const float *v1 = Q1_G_VECTOR(Q1_OFS_PARM0);
    vec3_t out;
    float len = sqrtf(v1[0] * v1[0] + v1[1] * v1[1] + v1[2] * v1[2]);
    if (len != 0.0f) {
        float inv = 1.0f / len;
        out[0] = v1[0] * inv;
        out[1] = v1[1] * inv;
        out[2] = v1[2] * inv;
    } else {
        VectorClear(out);
    }
    VectorCopy(out, Q1_G_VECTOR(Q1_OFS_RETURN));
}

static void Q1_PF_vlen(void)
{
    const float *v1 = Q1_G_VECTOR(Q1_OFS_PARM0);
    Q1_G_FLOAT(Q1_OFS_RETURN) = sqrtf(v1[0] * v1[0] + v1[1] * v1[1] + v1[2] * v1[2]);
}

static void Q1_PF_vectoyaw(void)
{
    const float *v = Q1_G_VECTOR(Q1_OFS_PARM0);
    float yaw;
    if (v[1] == 0.0f && v[0] == 0.0f) {
        yaw = 0.0f;
    } else {
        yaw = (float)(int)(atan2f(v[1], v[0]) * 180.0f / M_PIf);
        if (yaw < 0.0f) yaw += 360.0f;
    }
    Q1_G_FLOAT(Q1_OFS_RETURN) = yaw;
}

static void Q1_PF_vectoangles(void)
{
    static cvar_t *pr_checkextension_cv;
    if (!pr_checkextension_cv)
        pr_checkextension_cv = Cvar_FindVar("pr_checkextension");
    const float *v = Q1_G_VECTOR(Q1_OFS_PARM0);
    const bool precise = (pr_checkextension_cv && pr_checkextension_cv->integer != 0);
    float yaw, pitch, roll = 0.0f;

    if (v[1] == 0.0f && v[0] == 0.0f) {
        yaw = 0.0f;
        pitch = (v[2] > 0.0f) ? 90.0f : 270.0f;
    } else {
        float raw_yaw = atan2f(v[1], v[0]) * (180.0f / M_PIf);
        float forward = sqrtf(v[0] * v[0] + v[1] * v[1]);
        float raw_pitch = atan2f(v[2], forward) * (180.0f / M_PIf);

        yaw = precise ? raw_yaw : (float)(int)raw_yaw;
        pitch = precise ? raw_pitch : (float)(int)raw_pitch;
        if (yaw < 0.0f) yaw += 360.0f;
        if (pitch < 0.0f) pitch += 360.0f;

        /* DP_QC_VECTOANGLES_WITH_ROLL: optional second vector parameter supplies up axis */
        if (precise && q1_pr.argc >= 2) {
            const float *up_in = Q1_G_VECTOR(Q1_OFS_PARM1);
            vec3_t fwd_n, left_n, up_n;
            VectorCopy(v, fwd_n);
            if (VectorNormalize(fwd_n) > 1e-6f) {
                CrossProduct(up_in, fwd_n, left_n);
                if (VectorNormalize(left_n) > 1e-6f) {
                    CrossProduct(fwd_n, left_n, up_n);
                    float yrad = raw_yaw * (M_PIf / 180.0f);
                    float sy = sinf(yrad);
                    float cy = cosf(yrad);
                    vec3_t level_left = { -sy, cy, 0.0f };
                    float left_dot = DotProduct(left_n, level_left);
                    float up_dot = DotProduct(up_n, level_left);
                    roll = -atan2f(up_dot, left_dot) * (180.0f / M_PIf);
                }
            }
        }
    }

    Q1_G_FLOAT(Q1_OFS_RETURN + 0) = pitch;
    Q1_G_FLOAT(Q1_OFS_RETURN + 1) = yaw;
    Q1_G_FLOAT(Q1_OFS_RETURN + 2) = roll;
}

static void Q1_PF_random(void)
{
    Q1_G_FLOAT(Q1_OFS_RETURN) = (float)(Q_rand() & 0x7fff) / (float)0x7fff;
}

static void Q1_PF_particle(void)
{
    const float *org = Q1_G_VECTOR(Q1_OFS_PARM0);
    const float *dir = Q1_G_VECTOR(Q1_OFS_PARM1);
    float color = Q1_G_FLOAT(Q1_OFS_PARM2);
    float count = Q1_G_FLOAT(Q1_OFS_PARM3);
    Q1_SV_StartParticle(org, dir, (int)color, (int)count);
}

static void Q1_PF_ambientsound(void)
{
    const float *pos = Q1_G_VECTOR(Q1_OFS_PARM0);
    const char *samp = Q1_G_STRING(Q1_OFS_PARM1);
    float vol = Q1_G_FLOAT(Q1_OFS_PARM2);
    float atten = Q1_G_FLOAT(Q1_OFS_PARM3);

    int soundnum = Q1_SV_SoundIndex(samp);
    if (soundnum <= 0) {
        Com_DPrintf("Q1_PF_ambientsound: no precache %s\n", samp);
        return;
    }

    sizebuf_t *sb = Q1_SV_SignonWriteBuf(32);
    bool is_h2 = (q1_sv.protocol == H2_PROTOCOL_RAVEN_111 || q1_sv.protocol == H2_PROTOCOL_RAVEN_112);
    bool large = (soundnum > 255) && (q1_sv.protocol != Q1_PROTOCOL_NETQUAKE) && !is_h2;
    SZ_WriteByte(sb, large ? Q1_SVC_SPAWNSTATICSOUND2 : Q1_SVC_SPAWNSTATICSOUND);
    for (int i = 0; i < 3; i++) {
        Q1_MSG_WriteCoord(sb, pos[i], q1_sv.protocol_flags);
    }
    if (large) {
        SZ_WriteShort(sb, soundnum);
    } else {
        SZ_WriteByte(sb, soundnum & 255);
    }
    SZ_WriteByte(sb, Q_clip((int)(vol * 255.0f), 0, 255));
    SZ_WriteByte(sb, Q_clip((int)(atten * 64.0f), 0, 255));
}

static void Q1_PF_sound(void)
{
    q1_edict_t *entity = Q1_G_EDICT(Q1_OFS_PARM0);
    int channel = (int)Q1_G_FLOAT(Q1_OFS_PARM1);
    const char *sample = Q1_G_STRING(Q1_OFS_PARM2);
    int volume = (int)(Q1_G_FLOAT(Q1_OFS_PARM3) * 255.0f);
    float attenuation = Q1_G_FLOAT(Q1_OFS_PARM4);

    Q1_SV_StartSound(entity, channel, sample, volume, attenuation);
}

static void Q1_PF_break(void)
{
    Com_Printf("QuakeC break statement\n");
}

static void Q1_PF_error(void)
{
    const char *s = Q1_PF_VarString(0);
    Com_EPrintf("======SERVER ERROR in %s:\n%s\n",
                q1_pr.xfunction ? Q1_PR_GetString(q1_pr.xfunction->s_name) : "", s);
    Q1_ED_Print(Q1_PROG_TO_EDICT(q1_pr.global_struct->self));
    Com_Error(ERR_DROP, "QuakeC error: %s", s);
}

static void Q1_PF_objerror(void)
{
    const char *s = Q1_PF_VarString(0);
    Com_WPrintf("======OBJECT ERROR in %s:\n%s\n",
                q1_pr.xfunction ? Q1_PR_GetString(q1_pr.xfunction->s_name) : "", s);
    q1_edict_t *ed = Q1_PROG_TO_EDICT(q1_pr.global_struct->self);
    Q1_ED_Print(ed);
    Q1_ED_Free(ed);
}

static void Q1_PF_traceline(void)
{
    const float *v1 = Q1_G_VECTOR(Q1_OFS_PARM0);
    const float *v2 = Q1_G_VECTOR(Q1_OFS_PARM1);
    int nomonsters = (int)Q1_G_FLOAT(Q1_OFS_PARM2);
    q1_edict_t *ent = Q1_G_EDICT(Q1_OFS_PARM3);

    q1_trace_t tr = Q1_SV_Move(v1, vec3_origin, vec3_origin, v2, nomonsters, ent);

    q1_pr.global_struct->trace_allsolid = tr.allsolid ? 1.0f : 0.0f;
    q1_pr.global_struct->trace_startsolid = tr.startsolid ? 1.0f : 0.0f;
    q1_pr.global_struct->trace_fraction = tr.fraction;
    q1_pr.global_struct->trace_inwater = tr.inwater ? 1.0f : 0.0f;
    q1_pr.global_struct->trace_inopen = tr.inopen ? 1.0f : 0.0f;
    VectorCopy(tr.endpos, q1_pr.global_struct->trace_endpos);
    VectorCopy(tr.plane.normal, q1_pr.global_struct->trace_plane_normal);
    q1_pr.global_struct->trace_plane_dist = tr.plane.dist;
    q1_pr.global_struct->trace_ent = tr.ent ? Q1_EDICT_TO_PROG(tr.ent) : Q1_EDICT_TO_PROG(Q1_EDICT_NUM(0));
}

static byte q1_checkpvs[VIS_MAX_BYTES];

static int Q1_PF_newcheckclient(int check)
{
    if (check < 1) check = 1;
    if (check > q1_svs.maxclients) check = q1_svs.maxclients;

    int i = (check == q1_svs.maxclients) ? 1 : (check + 1);
    q1_edict_t *ent = NULL;

    for (;; i++) {
        if (i == q1_svs.maxclients + 1) i = 1;
        ent = Q1_EDICT_NUM(i);
        if (i == check) break;
        if (ent->free) continue;
        if (ent->v.health <= 0) continue;
        if ((int)ent->v.flags & Q1_FL_NOTARGET) continue;
        break;
    }

    vec3_t org;
    VectorAdd(ent->v.origin, ent->v.view_ofs, org);
    if (q1_sv.worldmodel) {
        const mleaf_t *leaf = BSP_PointLeaf(q1_sv.worldmodel->nodes, org);
        if (leaf && leaf->cluster >= 0) {
            const byte *pvs = BSP_GetPvs(q1_sv.worldmodel, leaf->cluster);
            if (pvs) {
                memcpy(q1_checkpvs, pvs, (size_t)q1_sv.worldmodel->visrowsize);
            } else if (q1_sv.worldmodel->vis) {
                visrow_t mask;
                BSP_ClusterVis(q1_sv.worldmodel, &mask, leaf->cluster, DVIS_PVS);
                memcpy(q1_checkpvs, mask.b, (size_t)q1_sv.worldmodel->visrowsize);
            } else {
                memset(q1_checkpvs, 0xff, sizeof(q1_checkpvs));
            }
        } else {
            memset(q1_checkpvs, 0xff, sizeof(q1_checkpvs));
        }
    }
    return i;
}

static void Q1_PF_checkclient(void)
{
    if (q1_sv.time - q1_sv.lastchecktime >= 0.1) {
        q1_sv.lastcheck = Q1_PF_newcheckclient(q1_sv.lastcheck);
        q1_sv.lastchecktime = q1_sv.time;
    }

    q1_edict_t *ent = Q1_EDICT_NUM(q1_sv.lastcheck);
    if (ent->free || ent->v.health <= 0 || ((int)ent->v.flags & Q1_FL_NOTARGET)) {
        Q1_RETURN_EDICT(Q1_EDICT_NUM(0));
        return;
    }

    q1_edict_t *self = Q1_PROG_TO_EDICT(q1_pr.global_struct->self);
    vec3_t view;
    VectorAdd(self->v.origin, self->v.view_ofs, view);
    if (q1_sv.worldmodel) {
        const mleaf_t *leaf = BSP_PointLeaf(q1_sv.worldmodel->nodes, view);
        int l = leaf ? leaf->cluster : -1;
        if (l < 0 || !Q_IsBitSet(q1_checkpvs, l)) {
            Q1_RETURN_EDICT(Q1_EDICT_NUM(0));
            return;
        }
    }

    Q1_RETURN_EDICT(ent);
}

static void Q1_PF_stuffcmd(void)
{
    int entnum = Q1_G_EDICTNUM(Q1_OFS_PARM0);
    if (entnum < 1 || entnum > q1_svs.maxclients) {
        return;
    }
    const char *str = Q1_G_STRING(Q1_OFS_PARM1);
    q1_client_t *cl = &q1_svs.clients[entnum - 1];
    if (!cl->active) return;

    SZ_WriteByte(&cl->message, Q1_SVC_STUFFTEXT);
    SZ_WriteString(&cl->message, str);
}

static void Q1_PF_localcmd(void)
{
    const char *str = Q1_G_STRING(Q1_OFS_PARM0);
    Cbuf_AddText(&cmd_buffer, str);
}

static void Q1_PF_cvar(void)
{
    const char *str = Q1_G_STRING(Q1_OFS_PARM0);
    Q1_G_FLOAT(Q1_OFS_RETURN) = Cvar_VariableValue(str);
}

static void Q1_PF_cvar_set(void)
{
    const char *var = Q1_G_STRING(Q1_OFS_PARM0);
    const char *val = Q1_G_STRING(Q1_OFS_PARM1);
    Cvar_Set(var, val);
}

static void Q1_PF_findradius(void)
{
    q1_edict_t *chain = Q1_EDICT_NUM(0);
    const float *org = Q1_G_VECTOR(Q1_OFS_PARM0);
    float rad = Q1_G_FLOAT(Q1_OFS_PARM1);
    float rad_sq = rad * rad;

    for (int i = 1; i < q1_sv.num_edicts; i++) {
        q1_edict_t *ent = Q1_EDICT_NUM(i);
        if (ent->free) continue;
        if (ent->v.solid == Q1_SOLID_NOT) continue;
        float dx = org[0] - (ent->v.origin[0] + (ent->v.mins[0] + ent->v.maxs[0]) * 0.5f);
        float dy = org[1] - (ent->v.origin[1] + (ent->v.mins[1] + ent->v.maxs[1]) * 0.5f);
        float dz = org[2] - (ent->v.origin[2] + (ent->v.mins[2] + ent->v.maxs[2]) * 0.5f);
        if (dx * dx + dy * dy + dz * dz > rad_sq) continue;
        ent->v.chain = Q1_EDICT_TO_PROG(chain);
        chain = ent;
    }
    Q1_RETURN_EDICT(chain);
}

static void Q1_PF_dprint(void)
{
    Com_DPrintf("%s", Q1_PF_VarString(0));
}

static void Q1_PF_ftos(void)
{
    float v = Q1_G_FLOAT(Q1_OFS_PARM0);
    char buf[64];
    if (v == (float)(int)v) {
        Q_snprintf(buf, sizeof(buf), "%d", (int)v);
    } else {
        Q_snprintf(buf, sizeof(buf), "%5.1f", v);
    }
    Q1_G_INT(Q1_OFS_RETURN) = Q1_PF_TempString(buf);
}

static void Q1_PF_fabs(void)
{
    Q1_G_FLOAT(Q1_OFS_RETURN) = fabsf(Q1_G_FLOAT(Q1_OFS_PARM0));
}

static void Q1_PF_vtos(void)
{
    const float *v = Q1_G_VECTOR(Q1_OFS_PARM0);
    char buf[64];
    Q_snprintf(buf, sizeof(buf), "'%5.1f %5.1f %5.1f'", v[0], v[1], v[2]);
    Q1_G_INT(Q1_OFS_RETURN) = Q1_PF_TempString(buf);
}

static void Q1_PF_Spawn(void)
{
    q1_edict_t *ed = Q1_ED_Alloc();
    Q1_RETURN_EDICT(ed);
}

static void Q1_PF_Remove(void)
{
    q1_edict_t *ed = Q1_G_EDICT(Q1_OFS_PARM0);
    Q1_ED_Free(ed);
}

static void Q1_PF_Find(void)
{
    int e = Q1_G_EDICTNUM(Q1_OFS_PARM0);
    int f = Q1_G_INT(Q1_OFS_PARM1);
    const int s_ofs = Q1_G_INT(Q1_OFS_PARM2);
    const char *s = Q1_PR_GetString(s_ofs);
    if (!s) {
        Q1_PR_RunError("PF_Find: bad search string");
    }
    const char s0 = s[0];
    const bool s_empty = (s0 == '\0');

    for (e++; e < q1_sv.num_edicts; e++) {
        q1_edict_t *ed = Q1_EDICT_NUM(e);
        if (ed->free) continue;
        q1_eval_t *val = Q1_GetEdictFieldValue(ed, f);
        if (!val) continue;
        const int v_ofs = val->string;
        if (v_ofs == s_ofs && v_ofs != 0) {
            Q1_RETURN_EDICT(ed);
            return;
        }
        if (v_ofs == 0) {
            if (s_empty) {
                Q1_RETURN_EDICT(ed);
                return;
            }
            continue;
        }
        const char *t = Q1_PR_GetString(v_ofs);
        if (!t) continue;
        if (t[0] == s0 && !strcmp(t, s)) {
            Q1_RETURN_EDICT(ed);
            return;
        }
    }
    Q1_RETURN_EDICT(Q1_EDICT_NUM(0));
}

static void Q1_PF_precache_file(void)
{
    // Retail Q1: precache_file simply returns its argument
    Q1_G_INT(Q1_OFS_RETURN) = Q1_G_INT(Q1_OFS_PARM0);
}

static void Q1_PF_precache_sound(void)
{
    const char *s = Q1_G_STRING(Q1_OFS_PARM0);
    Q1_G_INT(Q1_OFS_RETURN) = Q1_G_INT(Q1_OFS_PARM0);

    if (q1_sv.state != Q1_SS_LOADING) {
        Com_DPrintf("Q1_PF_precache_sound: called after spawn (%s)\n", s);
        return;
    }

    for (int i = 1; i < Q1_MAX_SOUNDS; i++) {
        if (!q1_sv.sound_precache[i][0]) {
            Q_strlcpy(q1_sv.sound_precache[i], s, sizeof(q1_sv.sound_precache[i]));
            return;
        }
        if (!strcmp(q1_sv.sound_precache[i], s)) {
            return;
        }
    }
    Q1_PR_RunError("PF_precache_sound: overflow");
}

static void Q1_PF_precache_model(void)
{
    const char *s = Q1_G_STRING(Q1_OFS_PARM0);
    Q1_G_INT(Q1_OFS_RETURN) = Q1_G_INT(Q1_OFS_PARM0);

    if (q1_sv.state != Q1_SS_LOADING) {
        Com_DPrintf("Q1_PF_precache_model: called after spawn (%s)\n", s);
        return;
    }

    for (int i = 1; i < Q1_MAX_MODELS; i++) {
        if (!q1_sv.model_precache[i][0]) {
            Q_strlcpy(q1_sv.model_precache[i], s, sizeof(q1_sv.model_precache[i]));
            // Load standalone external brush models (e.g. maps/b_bh25.bsp) for hull/bounds
            const char *ext = COM_FileExtension(s);
            if (s[0] != '*' && ext && !Q_stricmp(ext, ".bsp")) {
                bsp_t *b = NULL;
                if (BSP_Load(s, &b) == Q_ERR_SUCCESS && b) {
                    q1_sv.models[i] = b;
                }
            }
            return;
        }
        if (!strcmp(q1_sv.model_precache[i], s)) {
            return;
        }
    }
    Q1_PR_RunError("PF_precache_model: overflow");
}

static void Q1_PF_coredump(void)
{
    Com_Printf("Q1_PF_coredump: %d edicts active\n", q1_sv.num_edicts);
}

static void Q1_PF_traceon(void)  { q1_pr.trace = true; }
static void Q1_PF_traceoff(void) { q1_pr.trace = false; }

static void Q1_PF_eprint(void)
{
    Q1_ED_Print(Q1_G_EDICT(Q1_OFS_PARM0));
}

static void Q1_PF_walkmove(void)
{
    q1_edict_t *ent = Q1_PROG_TO_EDICT(q1_pr.global_struct->self);
    float yaw = Q1_G_FLOAT(Q1_OFS_PARM0);
    float dist = Q1_G_FLOAT(Q1_OFS_PARM1);
    Q1_G_FLOAT(Q1_OFS_RETURN) = Q1_SV_WalkMove(ent, yaw, dist) ? 1.0f : 0.0f;
}

static void Q1_PF_droptofloor(void)
{
    q1_edict_t *ent = Q1_PROG_TO_EDICT(q1_pr.global_struct->self);
    vec3_t end;
    VectorCopy(ent->v.origin, end);
    end[2] -= 256.0f;

    q1_trace_t tr = Q1_SV_Move(ent->v.origin, ent->v.mins, ent->v.maxs, end, Q1_MOVE_NORMAL, ent);
    if (tr.fraction == 1.0f || tr.allsolid) {
        Q1_G_FLOAT(Q1_OFS_RETURN) = 0.0f;
    } else {
        VectorCopy(tr.endpos, ent->v.origin);
        Q1_SV_LinkEdict(ent, false);
        ent->v.flags = (float)((int)ent->v.flags | Q1_FL_ONGROUND);
        ent->v.groundentity = Q1_EDICT_TO_PROG(tr.ent ? tr.ent : Q1_EDICT_NUM(0));
        Q1_G_FLOAT(Q1_OFS_RETURN) = 1.0f;
    }
}

static void Q1_PF_lightstyle(void)
{
    int style = (int)Q1_G_FLOAT(Q1_OFS_PARM0);
    const char *val = Q1_G_STRING(Q1_OFS_PARM1);

    if (style < 0 || style >= Q1_MAX_LIGHTSTYLES) {
        return;
    }
    Q_strlcpy(q1_sv.lightstyles[style], val ? val : "", sizeof(q1_sv.lightstyles[style]));

    if (q1_sv.state != Q1_SS_ACTIVE) {
        return;
    }
    for (int j = 0; j < q1_svs.maxclients; j++) {
        q1_client_t *cl = &q1_svs.clients[j];
        if (cl->active || cl->spawned) {
            SZ_WriteByte(&cl->message, Q1_SVC_LIGHTSTYLE);
            SZ_WriteByte(&cl->message, style);
            SZ_WriteString(&cl->message, q1_sv.lightstyles[style]);
        }
    }
}

static void Q1_PF_rint(void)
{
    float f = Q1_G_FLOAT(Q1_OFS_PARM0);
    Q1_G_FLOAT(Q1_OFS_RETURN) = (f > 0.0f) ? (float)(int)(f + 0.5f) : (float)(int)(f - 0.5f);
}

static void Q1_PF_floor(void)
{
    Q1_G_FLOAT(Q1_OFS_RETURN) = floorf(Q1_G_FLOAT(Q1_OFS_PARM0));
}

static void Q1_PF_ceil(void)
{
    Q1_G_FLOAT(Q1_OFS_RETURN) = ceilf(Q1_G_FLOAT(Q1_OFS_PARM0));
}

static void Q1_PF_checkbottom(void)
{
    q1_edict_t *ent = Q1_G_EDICT(Q1_OFS_PARM0);
    Q1_G_FLOAT(Q1_OFS_RETURN) = Q1_SV_CheckBottom(ent) ? 1.0f : 0.0f;
}

static void Q1_PF_pointcontents(void)
{
    Q1_G_FLOAT(Q1_OFS_RETURN) = (float)Q1_SV_PointContents(Q1_G_VECTOR(Q1_OFS_PARM0));
}

static void Q1_PF_nextent(void)
{
    int i = Q1_G_EDICTNUM(Q1_OFS_PARM0);
    while (1) {
        i++;
        if (i >= q1_sv.num_edicts) {
            Q1_RETURN_EDICT(Q1_EDICT_NUM(0));
            return;
        }
        q1_edict_t *ent = Q1_EDICT_NUM(i);
        if (!ent->free) {
            Q1_RETURN_EDICT(ent);
            return;
        }
    }
}

static void Q1_PF_aim(void)
{
    q1_edict_t *ent = Q1_G_EDICT(Q1_OFS_PARM0);
    vec3_t start, dir, end, bestdir;
    VectorCopy(ent->v.origin, start);
    start[2] += 20.0f;

    VectorCopy(q1_pr.global_struct->v_forward, dir);
    VectorMA(start, 2048.0f, dir, end);
    q1_trace_t tr = Q1_SV_Move(start, vec3_origin, vec3_origin, end, Q1_MOVE_NORMAL, ent);
    if (tr.ent && tr.ent->v.takedamage == 2.0f &&
        (!q1_teamplay || !q1_teamplay->value || ent->v.team <= 0 || ent->v.team != tr.ent->v.team)) {
        VectorCopy(q1_pr.global_struct->v_forward, Q1_G_VECTOR(Q1_OFS_RETURN));
        return;
    }

    VectorCopy(dir, bestdir);
    float bestdist = q1_sv_aim ? q1_sv_aim->value : 0.93f;
    q1_edict_t *bestent = NULL;

    for (int i = 1; i < q1_sv.num_edicts; i++) {
        q1_edict_t *check = Q1_EDICT_NUM(i);
        if (check->free || check == ent) continue;
        if (check->v.takedamage != 2.0f) continue;
        if (q1_teamplay && q1_teamplay->value && ent->v.team > 0 && ent->v.team == check->v.team) continue;

        for (int j = 0; j < 3; j++) {
            end[j] = check->v.origin[j] + 0.5f * (check->v.mins[j] + check->v.maxs[j]);
        }
        VectorSubtract(end, start, dir);
        VectorNormalize(dir);
        float dist = DotProduct(dir, q1_pr.global_struct->v_forward);
        if (dist < bestdist) continue;

        tr = Q1_SV_Move(start, vec3_origin, vec3_origin, end, Q1_MOVE_NORMAL, ent);
        if (tr.ent == check) {
            bestdist = dist;
            bestent = check;
        }
    }

    if (bestent) {
        VectorSubtract(bestent->v.origin, ent->v.origin, dir);
        float dist = DotProduct(dir, q1_pr.global_struct->v_forward);
        VectorScale(q1_pr.global_struct->v_forward, dist, end);
        end[2] = dir[2];
        VectorNormalize(end);
        VectorCopy(end, Q1_G_VECTOR(Q1_OFS_RETURN));
    } else {
        VectorCopy(bestdir, Q1_G_VECTOR(Q1_OFS_RETURN));
    }
}

static void Q1_PF_changeyaw(void)
{
    q1_edict_t *ent = Q1_PROG_TO_EDICT(q1_pr.global_struct->self);
    float current = anglemod(ent->v.angles[1]);
    float ideal = ent->v.ideal_yaw;
    float speed = ent->v.yaw_speed;

    if (current == ideal) return;
    float move = ideal - current;
    if (ideal > current) {
        if (move >= 180.0f) move -= 360.0f;
    } else {
        if (move <= -180.0f) move += 360.0f;
    }
    if (move > 0.0f) {
        if (move > speed) move = speed;
    } else {
        if (move < -speed) move = -speed;
    }
    ent->v.angles[1] = anglemod(current + move);
}

sizebuf_t *Q1_PR_WriteDest(int dest)
{
    switch (dest) {
    case Q1_MSG_BROADCAST:
        return &q1_sv.datagram;
    case Q1_MSG_ONE: {
        q1_edict_t *ent = Q1_PROG_TO_EDICT(q1_pr.global_struct->msg_entity);
        int entnum = Q1_NUM_FOR_EDICT(ent);
        if (entnum < 1 || entnum > q1_svs.maxclients) {
            Q1_PR_RunError("WriteDest: MSG_ONE to non-client (%d)", entnum);
        }
        return &q1_svs.clients[entnum - 1].message;
    }
    case Q1_MSG_ALL:
        return &q1_sv.reliable_datagram;
    case Q1_MSG_INIT:
        return Q1_SV_SignonWriteBuf(64);
    default:
        Q1_PR_RunError("WriteDest: bad destination %d", dest);
        return &q1_sv.datagram;
    }
}

static sizebuf_t *Q1_WriteDest(void)
{
    return Q1_PR_WriteDest((int)Q1_G_FLOAT(Q1_OFS_PARM0));
}

static void Q1_PF_WriteByte(void)   { SZ_WriteByte(Q1_WriteDest(), (int)Q1_G_FLOAT(Q1_OFS_PARM1)); }
static void Q1_PF_WriteChar(void)   { SZ_WriteByte(Q1_WriteDest(), (int)Q1_G_FLOAT(Q1_OFS_PARM1) & 0xff); }
static void Q1_PF_WriteShort(void)  { SZ_WriteShort(Q1_WriteDest(), (int)Q1_G_FLOAT(Q1_OFS_PARM1)); }
static void Q1_PF_WriteLong(void)   { SZ_WriteLong(Q1_WriteDest(), (int)Q1_G_FLOAT(Q1_OFS_PARM1)); }
static void Q1_PF_WriteAngle(void)  { Q1_MSG_WriteAngle(Q1_WriteDest(), Q1_G_FLOAT(Q1_OFS_PARM1), q1_sv.protocol_flags); }
static void Q1_PF_WriteCoord(void)  { Q1_MSG_WriteCoord(Q1_WriteDest(), Q1_G_FLOAT(Q1_OFS_PARM1), q1_sv.protocol_flags); }
static void Q1_PF_WriteString(void) { SZ_WriteString(Q1_WriteDest(), Q1_G_STRING(Q1_OFS_PARM1)); }
static void Q1_PF_WriteEntity(void) { SZ_WriteShort(Q1_WriteDest(), Q1_G_EDICTNUM(Q1_OFS_PARM1)); }

static void Q1_PF_makestatic(void)
{
    q1_edict_t *ent = Q1_G_EDICT(Q1_OFS_PARM0);
    int modelidx = Q1_SV_ModelIndex(Q1_PR_GetString(ent->v.model));
    int frame = (int)ent->v.frame;

    if (q1_sv.protocol == H2_PROTOCOL_RAVEN_111 || q1_sv.protocol == H2_PROTOCOL_RAVEN_112) {
        sizebuf_t *sb = Q1_SV_SignonWriteBuf(32);
        SZ_WriteByte(sb, Q1_SVC_SPAWNSTATIC);
        SZ_WriteShort(sb, modelidx);
        SZ_WriteByte(sb, frame & 255);
        SZ_WriteByte(sb, (int)ent->v.colormap & 255);
        SZ_WriteByte(sb, (int)ent->v.skin & 255);
        SZ_WriteByte(sb, (int)(H2_E_GetFloat(ent, q1_pr.h2_f.scale, 0.0f) * 100.0f) & 255);
        SZ_WriteByte(sb, (int)H2_E_GetFloat(ent, q1_pr.h2_f.drawflags, 0.0f) & 255);
        SZ_WriteByte(sb, (int)(H2_E_GetFloat(ent, q1_pr.h2_f.abslight, 0.0f) * 255.0f) & 255);
        for (int i = 0; i < 3; i++) {
            Q1_MSG_WriteCoord(sb, ent->v.origin[i], q1_sv.protocol_flags);
            Q1_MSG_WriteAngle(sb, ent->v.angles[i], q1_sv.protocol_flags);
        }
        Q1_ED_Free(ent);
        return;
    }

    byte alpha = ent->alpha;
    if (q1_pr.ofs_alpha >= 0) {
        q1_eval_t *va = Q1_GetEdictFieldValue(ent, q1_pr.ofs_alpha);
        if (va && va->_float > 0.0f && va->_float < 1.0f) {
            alpha = (byte)Q_clip((int)(va->_float * 254.0f + 1.0f), 1, 255);
        }
    }
    byte scale = ent->scale;
    if (q1_pr.ofs_scale >= 0) {
        q1_eval_t *vs = Q1_GetEdictFieldValue(ent, q1_pr.ofs_scale);
        if (vs && vs->_float > 0.0f && fabsf(vs->_float - 1.0f) > 0.01f) {
            scale = (byte)Q_clip((int)roundf(vs->_float * 16.0f), 1, 255);
        }
    }

    uint32_t bits = 0;
    if (q1_sv.protocol != Q1_PROTOCOL_NETQUAKE) {
        if (modelidx & 0xff00) bits |= Q1_B_LARGEMODEL;
        if (frame & 0xff00)    bits |= Q1_B_LARGEFRAME;
        if (alpha && alpha != Q1_ENTALPHA_OPAQUE) bits |= Q1_B_ALPHA;
        if (q1_sv.protocol == Q1_PROTOCOL_RMQ &&
            (q1_sv.protocol_flags & Q1_PRFL_EDICTSCALE) &&
            scale && scale != Q1_ENTSCALE_DEFAULT) {
            bits |= Q1_B_SCALE;
        }
    }

    sizebuf_t *sb = Q1_SV_SignonWriteBuf(48);
    if (bits) {
        SZ_WriteByte(sb, Q1_SVC_SPAWNSTATIC2);
        SZ_WriteByte(sb, (int)bits);
    } else {
        SZ_WriteByte(sb, Q1_SVC_SPAWNSTATIC);
    }

    if (bits & Q1_B_LARGEMODEL) SZ_WriteShort(sb, modelidx);
    else                        SZ_WriteByte(sb, modelidx & 255);

    if (bits & Q1_B_LARGEFRAME) SZ_WriteShort(sb, frame);
    else                        SZ_WriteByte(sb, frame & 255);

    SZ_WriteByte(sb, (int)ent->v.colormap & 255);
    SZ_WriteByte(sb, (int)ent->v.skin & 255);
    for (int i = 0; i < 3; i++) {
        Q1_MSG_WriteCoord(sb, ent->v.origin[i], q1_sv.protocol_flags);
        Q1_MSG_WriteAngle(sb, ent->v.angles[i], q1_sv.protocol_flags);
    }
    if (bits & Q1_B_ALPHA) {
        SZ_WriteByte(sb, alpha);
    }
    if (bits & Q1_B_SCALE) {
        SZ_WriteByte(sb, scale);
    }

    Q1_ED_Free(ent);
}

static void Q1_PF_setspawnparms(void)
{
    q1_edict_t *ent = Q1_G_EDICT(Q1_OFS_PARM0);
    int i = Q1_NUM_FOR_EDICT(ent);
    if (i < 1 || i > q1_svs.maxclients) {
        Q1_PR_RunError("PF_setspawnparms: entity is not a client");
    }
    q1_client_t *cl = &q1_svs.clients[i - 1];
    for (int j = 0; j < Q1_NUM_SPAWN_PARMS; j++) {
        (&q1_pr.global_struct->parm1)[j] = cl->spawn_parms[j];
    }
}

static void Q1_PF_changelevel(void)
{
    if (q1_svs.changelevel_issued) {
        return;
    }
    q1_svs.changelevel_issued = true;
    const char *s = Q1_G_STRING(Q1_OFS_PARM0);
    Cbuf_AddText(&cmd_buffer, va("changelevel %s\n", s));
}

static void Q1_PF_sin(void)   { Q1_G_FLOAT(Q1_OFS_RETURN) = sinf(Q1_G_FLOAT(Q1_OFS_PARM0)); }
static void Q1_PF_cos(void)   { Q1_G_FLOAT(Q1_OFS_RETURN) = cosf(Q1_G_FLOAT(Q1_OFS_PARM0)); }
static void Q1_PF_sqrt(void)  { float v = Q1_G_FLOAT(Q1_OFS_PARM0); Q1_G_FLOAT(Q1_OFS_RETURN) = v > 0.0f ? sqrtf(v) : 0.0f; }
static void Q1_PF_asin(void)  { Q1_G_FLOAT(Q1_OFS_RETURN) = asinf(Q_clipf(Q1_G_FLOAT(Q1_OFS_PARM0), -1.0f, 1.0f)); }
static void Q1_PF_acos(void)  { Q1_G_FLOAT(Q1_OFS_RETURN) = acosf(Q_clipf(Q1_G_FLOAT(Q1_OFS_PARM0), -1.0f, 1.0f)); }
static void Q1_PF_atan(void)  { Q1_G_FLOAT(Q1_OFS_RETURN) = atanf(Q1_G_FLOAT(Q1_OFS_PARM0)); }
static void Q1_PF_atan2(void) { Q1_G_FLOAT(Q1_OFS_RETURN) = atan2f(Q1_G_FLOAT(Q1_OFS_PARM0), Q1_G_FLOAT(Q1_OFS_PARM1)); }
static void Q1_PF_tan(void)   { Q1_G_FLOAT(Q1_OFS_RETURN) = tanf(Q1_G_FLOAT(Q1_OFS_PARM0)); }
static void Q1_PF_log(void)   { float v = Q1_G_FLOAT(Q1_OFS_PARM0); Q1_G_FLOAT(Q1_OFS_RETURN) = v > 0.0f ? logf(v) : 0.0f; }
static void Q1_PF_pow(void)   { Q1_G_FLOAT(Q1_OFS_RETURN) = powf(Q1_G_FLOAT(Q1_OFS_PARM0), Q1_G_FLOAT(Q1_OFS_PARM1)); }

static void Q1_PF_changepitch(void)
{
    q1_edict_t *ent = Q1_G_EDICT(Q1_OFS_PARM0);
    float ideal = ent->v.idealpitch;
    float speed = 0.0f;
    if (q1_pr.ofs_pitch_speed >= 0) {
        q1_eval_t *v = Q1_GetEdictFieldValue(ent, q1_pr.ofs_pitch_speed);
        if (v) speed = v->_float;
    }
    if (speed <= 0.0f) speed = ent->v.yaw_speed > 0.0f ? ent->v.yaw_speed : 10.0f;

    float current = anglemod(ent->v.angles[0]);
    if (current == ideal) return;
    float move = ideal - current;
    if (ideal > current) {
        if (move >= 180.0f) move -= 360.0f;
    } else {
        if (move <= -180.0f) move += 360.0f;
    }
    if (move > 0.0f) {
        if (move > speed) move = speed;
    } else {
        if (move < -speed) move = -speed;
    }
    ent->v.angles[0] = anglemod(current + move);
}

static void Q1_PF_tracetoss(void)
{
    q1_edict_t *ent = Q1_G_EDICT(Q1_OFS_PARM0);
    q1_edict_t *ignore = Q1_G_EDICT(Q1_OFS_PARM1);
    vec3_t start, vel, end;
    VectorCopy(ent->v.origin, start);
    VectorCopy(ent->v.velocity, vel);

    float grav = q1_sv_gravity ? q1_sv_gravity->value : 800.0f;
    if (q1_pr.ofs_gravity >= 0) {
        q1_eval_t *vg = Q1_GetEdictFieldValue(ent, q1_pr.ofs_gravity);
        if (vg && vg->_float != 0.0f) grav *= vg->_float;
    }

    q1_trace_t tr;
    memset(&tr, 0, sizeof(tr));
    tr.fraction = 1.0f;
    VectorCopy(start, tr.endpos);

    const float dt = 0.05f;
    for (int i = 0; i < 200; i++) {
        vel[2] -= grav * dt;
        VectorMA(start, dt, vel, end);
        tr = Q1_SV_Move(start, ent->v.mins, ent->v.maxs, end, Q1_MOVE_NORMAL, ent);
        VectorCopy(tr.endpos, start);
        if (tr.fraction < 1.0f && tr.ent != ignore) {
            break;
        }
    }

    q1_pr.global_struct->trace_allsolid = tr.allsolid ? 1.0f : 0.0f;
    q1_pr.global_struct->trace_startsolid = tr.startsolid ? 1.0f : 0.0f;
    q1_pr.global_struct->trace_fraction = tr.fraction;
    q1_pr.global_struct->trace_inwater = tr.inwater ? 1.0f : 0.0f;
    q1_pr.global_struct->trace_inopen = tr.inopen ? 1.0f : 0.0f;
    VectorCopy(tr.endpos, q1_pr.global_struct->trace_endpos);
    VectorCopy(tr.plane.normal, q1_pr.global_struct->trace_plane_normal);
    q1_pr.global_struct->trace_plane_dist = tr.plane.dist;
    q1_pr.global_struct->trace_ent = Q1_EDICT_TO_PROG(tr.ent ? tr.ent : Q1_EDICT_NUM(0));
    Q1_RETURN_EDICT(tr.ent ? tr.ent : Q1_EDICT_NUM(0));
}

static void Q1_PF_stof(void)
{
    Q1_G_FLOAT(Q1_OFS_RETURN) = (float)atof(Q1_G_STRING(Q1_OFS_PARM0));
}

static void Q1_PF_tracebox(void)
{
    const float *v1   = Q1_G_VECTOR(Q1_OFS_PARM0);
    const float *mins = Q1_G_VECTOR(Q1_OFS_PARM1);
    const float *maxs = Q1_G_VECTOR(Q1_OFS_PARM2);
    const float *v2   = Q1_G_VECTOR(Q1_OFS_PARM3);
    int nomonsters    = (int)Q1_G_FLOAT(Q1_OFS_PARM4);
    q1_edict_t *ent   = Q1_G_EDICT(Q1_OFS_PARM5);

    q1_trace_t tr = Q1_SV_Move(v1, mins, maxs, v2, nomonsters, ent);

    q1_pr.global_struct->trace_allsolid   = tr.allsolid ? 1.0f : 0.0f;
    q1_pr.global_struct->trace_startsolid = tr.startsolid ? 1.0f : 0.0f;
    q1_pr.global_struct->trace_fraction   = tr.fraction;
    q1_pr.global_struct->trace_inwater    = tr.inwater ? 1.0f : 0.0f;
    q1_pr.global_struct->trace_inopen     = tr.inopen ? 1.0f : 0.0f;
    VectorCopy(tr.endpos, q1_pr.global_struct->trace_endpos);
    VectorCopy(tr.plane.normal, q1_pr.global_struct->trace_plane_normal);
    q1_pr.global_struct->trace_plane_dist = tr.plane.dist;
    q1_pr.global_struct->trace_ent = Q1_EDICT_TO_PROG(tr.ent ? tr.ent : Q1_EDICT_NUM(0));
}

static void Q1_PF_randomvec(void)
{
    vec3_t v;
    for (int tries = 0; tries < 64; tries++) {
        v[0] = ((float)(rand() & 0x7fff) / 16384.0f) - 1.0f;
        v[1] = ((float)(rand() & 0x7fff) / 16384.0f) - 1.0f;
        v[2] = ((float)(rand() & 0x7fff) / 16384.0f) - 1.0f;
        if (DotProduct(v, v) < 1.0f) {
            VectorCopy(v, Q1_G_VECTOR(Q1_OFS_RETURN));
            return;
        }
    }
    VectorClear(Q1_G_VECTOR(Q1_OFS_RETURN));
}

static void Q1_PF_registercvar(void)
{
    const char *name = Q1_G_STRING(Q1_OFS_PARM0);
    const char *val  = Q1_G_STRING(Q1_OFS_PARM1);
    if (!name || !name[0]) {
        Q1_G_FLOAT(Q1_OFS_RETURN) = 0.0f;
        return;
    }
    if (Cvar_FindVar(name)) {
        Q1_G_FLOAT(Q1_OFS_RETURN) = 0.0f;
        return;
    }
    Cvar_Get(name, val ? val : "", 0);
    Q1_G_FLOAT(Q1_OFS_RETURN) = 1.0f;
}

static void Q1_PF_min(void)
{
    float best = Q1_G_FLOAT(Q1_OFS_PARM0);
    for (int i = 1; i < q1_pr.argc; i++) {
        float v = Q1_G_FLOAT(Q1_OFS_PARM0 + i * 3);
        if (v < best) best = v;
    }
    Q1_G_FLOAT(Q1_OFS_RETURN) = best;
}

static void Q1_PF_max(void)
{
    float best = Q1_G_FLOAT(Q1_OFS_PARM0);
    for (int i = 1; i < q1_pr.argc; i++) {
        float v = Q1_G_FLOAT(Q1_OFS_PARM0 + i * 3);
        if (v > best) best = v;
    }
    Q1_G_FLOAT(Q1_OFS_RETURN) = best;
}

static void Q1_PF_bound(void)
{
    float lo = Q1_G_FLOAT(Q1_OFS_PARM0);
    float v  = Q1_G_FLOAT(Q1_OFS_PARM1);
    float hi = Q1_G_FLOAT(Q1_OFS_PARM2);
    if (v < lo) v = lo;
    if (v > hi) v = hi;
    Q1_G_FLOAT(Q1_OFS_RETURN) = v;
}

static void Q1_PF_findfloat(void)
{
    int e = Q1_G_EDICTNUM(Q1_OFS_PARM0);
    int f = Q1_G_INT(Q1_OFS_PARM1);
    int32_t match = Q1_G_INT(Q1_OFS_PARM2);

    if (f < 0 || f >= q1_pr.progs->entityfields) {
        Q1_RETURN_EDICT(Q1_EDICT_NUM(0));
        return;
    }

    for (e++; e < q1_sv.num_edicts; e++) {
        q1_edict_t *ed = Q1_EDICT_NUM(e);
        if (ed->free) continue;
        const q1_eval_t *val = Q1_GetEdictFieldValue(ed, f);
        if (val && val->_int == match) {
            Q1_RETURN_EDICT(ed);
            return;
        }
    }
    Q1_RETURN_EDICT(Q1_EDICT_NUM(0));
}

static void Q1_PF_findflags(void)
{
    int e = Q1_G_EDICTNUM(Q1_OFS_PARM0);
    int f = Q1_G_INT(Q1_OFS_PARM1);
    int32_t bits = (int32_t)Q1_G_FLOAT(Q1_OFS_PARM2);

    if (f < 0 || f >= q1_pr.progs->entityfields) {
        Q1_RETURN_EDICT(Q1_EDICT_NUM(0));
        return;
    }

    for (e++; e < q1_sv.num_edicts; e++) {
        q1_edict_t *ed = Q1_EDICT_NUM(e);
        if (ed->free) continue;
        const q1_eval_t *val = Q1_GetEdictFieldValue(ed, f);
        if (val && (((int32_t)val->_float) & bits)) {
            Q1_RETURN_EDICT(ed);
            return;
        }
    }
    Q1_RETURN_EDICT(Q1_EDICT_NUM(0));
}

static void Q1_PF_findchain(void)
{
    int f = Q1_G_INT(Q1_OFS_PARM0);
    const char *s = Q1_G_STRING(Q1_OFS_PARM1);
    int chain_ofs = (q1_pr.argc >= 3) ? Q1_G_INT(Q1_OFS_PARM2)
                                      : (int)(offsetof(q1_entvars_t, chain) / 4);
    if (!s || f < 0 || f >= q1_pr.progs->entityfields ||
        chain_ofs < 0 || chain_ofs >= q1_pr.progs->entityfields) {
        Q1_RETURN_EDICT(Q1_EDICT_NUM(0));
        return;
    }

    q1_edict_t *chain = Q1_EDICT_NUM(0);
    for (int i = 1; i < q1_sv.num_edicts; i++) {
        q1_edict_t *ed = Q1_EDICT_NUM(i);
        if (ed->free) continue;
        const q1_eval_t *val = Q1_GetEdictFieldValue(ed, f);
        if (!val) continue;
        const char *t = Q1_PR_GetString(val->string);
        if (t && !strcmp(t, s)) {
            q1_eval_t *cf = Q1_GetEdictFieldValue(ed, chain_ofs);
            if (cf) cf->edict = Q1_EDICT_TO_PROG(chain);
            chain = ed;
        }
    }
    Q1_RETURN_EDICT(chain);
}

static void Q1_PF_findchainfloat(void)
{
    int f = Q1_G_INT(Q1_OFS_PARM0);
    int32_t match = Q1_G_INT(Q1_OFS_PARM1);
    int chain_ofs = (q1_pr.argc >= 3) ? Q1_G_INT(Q1_OFS_PARM2)
                                      : (int)(offsetof(q1_entvars_t, chain) / 4);
    if (f < 0 || f >= q1_pr.progs->entityfields ||
        chain_ofs < 0 || chain_ofs >= q1_pr.progs->entityfields) {
        Q1_RETURN_EDICT(Q1_EDICT_NUM(0));
        return;
    }

    q1_edict_t *chain = Q1_EDICT_NUM(0);
    for (int i = 1; i < q1_sv.num_edicts; i++) {
        q1_edict_t *ed = Q1_EDICT_NUM(i);
        if (ed->free) continue;
        const q1_eval_t *val = Q1_GetEdictFieldValue(ed, f);
        if (val && val->_int == match) {
            q1_eval_t *cf = Q1_GetEdictFieldValue(ed, chain_ofs);
            if (cf) cf->edict = Q1_EDICT_TO_PROG(chain);
            chain = ed;
        }
    }
    Q1_RETURN_EDICT(chain);
}

static void Q1_PF_findchainflags(void)
{
    int f = Q1_G_INT(Q1_OFS_PARM0);
    int32_t bits = (int32_t)Q1_G_FLOAT(Q1_OFS_PARM1);
    int chain_ofs = (q1_pr.argc >= 3) ? Q1_G_INT(Q1_OFS_PARM2)
                                      : (int)(offsetof(q1_entvars_t, chain) / 4);
    if (f < 0 || f >= q1_pr.progs->entityfields ||
        chain_ofs < 0 || chain_ofs >= q1_pr.progs->entityfields) {
        Q1_RETURN_EDICT(Q1_EDICT_NUM(0));
        return;
    }

    q1_edict_t *chain = Q1_EDICT_NUM(0);
    for (int i = 1; i < q1_sv.num_edicts; i++) {
        q1_edict_t *ed = Q1_EDICT_NUM(i);
        if (ed->free) continue;
        const q1_eval_t *val = Q1_GetEdictFieldValue(ed, f);
        if (val && (((int32_t)val->_float) & bits)) {
            q1_eval_t *cf = Q1_GetEdictFieldValue(ed, chain_ofs);
            if (cf) cf->edict = Q1_EDICT_TO_PROG(chain);
            chain = ed;
        }
    }
    Q1_RETURN_EDICT(chain);
}

static void Q1_PF_copyentity(void)
{
    q1_edict_t *src = Q1_G_EDICT(Q1_OFS_PARM0);
    q1_edict_t *dst = Q1_G_EDICT(Q1_OFS_PARM1);
    if (!src || !dst || src == dst) return;
    memcpy(&dst->v, &src->v, (size_t)q1_pr.progs->entityfields * 4);
    dst->alpha = src->alpha;
    dst->scale = src->scale;
    Q1_SV_LinkEdict(dst, false);
}

static void Q1_PF_wasfreed(void)
{
    q1_edict_t *ent = Q1_G_EDICT(Q1_OFS_PARM0);
    Q1_G_FLOAT(Q1_OFS_RETURN) = (!ent || ent->free) ? 1.0f : 0.0f;
}

static void Q1_PF_edict_num(void)
{
    int n = (int)Q1_G_FLOAT(Q1_OFS_PARM0);
    if (n < 0 || n >= q1_sv.num_edicts) n = 0;
    Q1_RETURN_EDICT(Q1_EDICT_NUM(n));
}

static void Q1_PF_num_for_edict(void)
{
    Q1_G_FLOAT(Q1_OFS_RETURN) = (float)Q1_G_EDICTNUM(Q1_OFS_PARM0);
}

/* =========================================================================
 * EXT_BITSHIFT (#218)
 * ========================================================================= */

static void Q1_PF_bitshift(void)
{
    int32_t num   = (int32_t)Q1_G_FLOAT(Q1_OFS_PARM0);
    int32_t shift = (int32_t)Q1_G_FLOAT(Q1_OFS_PARM1);
    if (shift < 0) {
        int s = -shift;
        Q1_G_FLOAT(Q1_OFS_RETURN) = (s >= 32) ? 0.0f : (float)((uint32_t)num >> s);
    } else if (shift > 0) {
        Q1_G_FLOAT(Q1_OFS_RETURN) = (shift >= 32) ? 0.0f : (float)((int32_t)((uint32_t)num << shift));
    } else {
        Q1_G_FLOAT(Q1_OFS_RETURN) = (float)num;
    }
}

/* =========================================================================
 * FRIK_FILE (#110-#113) — strictly homedir/data/<rel> sandboxed
 * ========================================================================= */

static void Q1_PF_fopen(void)
{
    const char *rel = Q1_G_STRING(Q1_OFS_PARM0);
    int mode = (int)Q1_G_FLOAT(Q1_OFS_PARM1);

    char vfs_path[MAX_QPATH];
    if (!Q1_PR_ValidateFrikPath(rel, vfs_path, sizeof(vfs_path))) {
        Com_WPrintf("Q1 FRIK_FILE: rejected unsafe path '%s'\n", rel ? rel : "");
        Q1_G_FLOAT(Q1_OFS_RETURN) = -1.0f;
        return;
    }

    int slot = -1;
    for (int i = 0; i < Q1_MAX_QC_FILES; i++) {
        if (!q1_pr.files[i].used) {
            slot = i;
            break;
        }
    }
    if (slot < 0) {
        Com_WPrintf("Q1 FRIK_FILE: too many open files (%d)\n", Q1_MAX_QC_FILES);
        Q1_G_FLOAT(Q1_OFS_RETURN) = -1.0f;
        return;
    }

    q1_qc_file_t *qf = &q1_pr.files[slot];
    memset(qf, 0, sizeof(*qf));
    qf->mode = mode;

    if (mode == 0) {
        /* FILE_READ: prefer homedir data/<rel>, fallback to VFS <rel> read-only */
        byte *raw = NULL;
        int len = FS_LoadFile(vfs_path, (void **)&raw);
        if (!raw || len < 0) {
            const char *bare = vfs_path + 5; // skip "data/"
            len = FS_LoadFile(bare, (void **)&raw);
        }
        if (!raw || len < 0) {
            Q1_G_FLOAT(Q1_OFS_RETURN) = -1.0f;
            return;
        }
        qf->read_buf = Z_Malloc((size_t)len + 1);
        memcpy(qf->read_buf, raw, (size_t)len);
        qf->read_buf[len] = '\0';
        qf->read_len = (size_t)len;
        qf->read_pos = 0;
        FS_FreeFile(raw);
        qf->used = true;
        Q1_G_FLOAT(Q1_OFS_RETURN) = (float)slot;
        return;
    }

    if (mode == 1 || mode == 2) {
        /* FILE_APPEND (1) or FILE_WRITE (2): strictly inside homedir/<gamedir>/data/ */
        unsigned fs_mode = (mode == 1) ? FS_MODE_APPEND : FS_MODE_WRITE;
        int64_t ret = FS_OpenFile(vfs_path, &qf->handle, fs_mode);
        if (ret < 0 || !qf->handle) {
            Q1_G_FLOAT(Q1_OFS_RETURN) = -1.0f;
            return;
        }
        qf->used = true;
        Q1_G_FLOAT(Q1_OFS_RETURN) = (float)slot;
        return;
    }

    Q1_G_FLOAT(Q1_OFS_RETURN) = -1.0f;
}

static void Q1_PF_fclose(void)
{
    int slot = (int)Q1_G_FLOAT(Q1_OFS_PARM0);
    if (slot < 0 || slot >= Q1_MAX_QC_FILES || !q1_pr.files[slot].used) {
        return;
    }
    if (q1_pr.files[slot].handle) {
        FS_CloseFile(q1_pr.files[slot].handle);
        q1_pr.files[slot].handle = 0;
    }
    Z_Freep(&q1_pr.files[slot].read_buf);
    memset(&q1_pr.files[slot], 0, sizeof(q1_pr.files[slot]));
}

static void Q1_PF_fgets(void)
{
    int slot = (int)Q1_G_FLOAT(Q1_OFS_PARM0);
    if (slot < 0 || slot >= Q1_MAX_QC_FILES || !q1_pr.files[slot].used ||
        q1_pr.files[slot].mode != 0 || !q1_pr.files[slot].read_buf) {
        Q1_G_INT(Q1_OFS_RETURN) = 0;
        return;
    }
    q1_qc_file_t *qf = &q1_pr.files[slot];
    if (qf->read_pos >= qf->read_len) {
        Q1_G_INT(Q1_OFS_RETURN) = 0;
        return;
    }
    char line[Q1_TEMP_STRING_LEN];
    size_t out = 0;
    while (qf->read_pos < qf->read_len) {
        char ch = qf->read_buf[qf->read_pos++];
        if (ch == '\n') break;
        if (ch == '\r') continue;
        if (out + 1 < sizeof(line)) {
            line[out++] = ch;
        }
    }
    line[out] = '\0';
    Q1_G_INT(Q1_OFS_RETURN) = Q1_PF_TempString(line);
}

static void Q1_PF_fputs(void)
{
    int slot = (int)Q1_G_FLOAT(Q1_OFS_PARM0);
    if (slot < 0 || slot >= Q1_MAX_QC_FILES || !q1_pr.files[slot].used ||
        q1_pr.files[slot].mode == 0 || !q1_pr.files[slot].handle) {
        return;
    }
    for (int i = 1; i < q1_pr.argc; i++) {
        const char *s = Q1_G_STRING(Q1_OFS_PARM0 + i * 3);
        if (s && s[0]) {
            FS_Write(s, strlen(s), q1_pr.files[slot].handle);
        }
    }
}

/* =========================================================================
 * DP_QC_STRING_FUNCTIONS, FTE_STRINGS, DP_QC_TOKENIZEBYSEPARATOR, DP_QC_SPRINTF
 * ========================================================================= */

static void Q1_PF_strlen(void)
{
    Q1_G_FLOAT(Q1_OFS_RETURN) = (float)strlen(Q1_G_STRING(Q1_OFS_PARM0));
}

static void Q1_PF_strcat(void)
{
    Q1_G_INT(Q1_OFS_RETURN) = Q1_PF_TempString(Q1_PF_VarString(0));
}

static void Q1_PF_substring(void)
{
    const char *s = Q1_G_STRING(Q1_OFS_PARM0);
    int start = (int)Q1_G_FLOAT(Q1_OFS_PARM1);
    int length = (int)Q1_G_FLOAT(Q1_OFS_PARM2);
    int slen = (int)strlen(s);

    if (start < 0) {
        start = slen + start;
        if (start < 0) start = 0;
    }
    if (length < 0) {
        length = slen - start + (length + 1);
    }
    if (start >= slen || length <= 0) {
        Q1_G_INT(Q1_OFS_RETURN) = 0;
        return;
    }
    if (start + length > slen) {
        length = slen - start;
    }
    if (length >= Q1_TEMP_STRING_LEN) {
        length = Q1_TEMP_STRING_LEN - 1;
    }
    char buf[Q1_TEMP_STRING_LEN];
    memcpy(buf, s + start, (size_t)length);
    buf[length] = '\0';
    Q1_G_INT(Q1_OFS_RETURN) = Q1_PF_TempString(buf);
}

static void Q1_PF_stov(void)
{
    const char *s = Q1_G_STRING(Q1_OFS_PARM0);
    float *out = Q1_G_VECTOR(Q1_OFS_RETURN);
    VectorClear(out);
    if (!s) return;
    while (*s == ' ' || *s == '\t' || *s == '\'' || *s == '"') s++;
    for (int i = 0; i < 3 && *s; i++) {
        char *end = NULL;
        out[i] = (float)strtod(s, &end);
        if (end == s) break;
        s = end;
        while (*s == ' ' || *s == '\t') s++;
    }
}

static void Q1_PF_strzone(void)
{
    Q1_G_INT(Q1_OFS_RETURN) = Q1_PR_ZoneString(Q1_PF_VarString(0));
}

static void Q1_PF_strunzone(void)
{
    Q1_PR_UnzoneString(Q1_G_INT(Q1_OFS_PARM0));
}

static void Q1_PF_strstrofs(void)
{
    const char *hay = Q1_G_STRING(Q1_OFS_PARM0);
    const char *sub = Q1_G_STRING(Q1_OFS_PARM1);
    int start = (q1_pr.argc >= 3) ? (int)Q1_G_FLOAT(Q1_OFS_PARM2) : 0;
    int hlen = (int)strlen(hay);
    if (start < 0 || start > hlen) {
        Q1_G_FLOAT(Q1_OFS_RETURN) = -1.0f;
        return;
    }
    const char *p = strstr(hay + start, sub);
    Q1_G_FLOAT(Q1_OFS_RETURN) = p ? (float)(p - hay) : -1.0f;
}

static void Q1_PF_str2chr(void)
{
    const char *s = Q1_G_STRING(Q1_OFS_PARM0);
    int ofs = (int)Q1_G_FLOAT(Q1_OFS_PARM1);
    int slen = (int)strlen(s);
    if (ofs < 0) ofs = slen + ofs;
    if (ofs < 0 || ofs >= slen) {
        Q1_G_FLOAT(Q1_OFS_RETURN) = 0.0f;
        return;
    }
    Q1_G_FLOAT(Q1_OFS_RETURN) = (float)(unsigned char)s[ofs];
}

static void Q1_PF_chr2str(void)
{
    char buf[16];
    int out = 0;
    for (int i = 0; i < q1_pr.argc && out + 1 < (int)sizeof(buf); i++) {
        int ch = (int)Q1_G_FLOAT(Q1_OFS_PARM0 + i * 3) & 0xff;
        if (!ch) break;
        buf[out++] = (char)ch;
    }
    buf[out] = '\0';
    Q1_G_INT(Q1_OFS_RETURN) = Q1_PF_TempString(buf);
}

static void Q1_PF_strconv(void)
{
    int ccase    = (int)Q1_G_FLOAT(Q1_OFS_PARM0);
    int redalpha = (int)Q1_G_FLOAT(Q1_OFS_PARM1);
    int rednum   = (int)Q1_G_FLOAT(Q1_OFS_PARM2);
    const char *s = Q1_G_STRING(Q1_OFS_PARM3);

    char buf[Q1_TEMP_STRING_LEN];
    size_t out = 0;
    for (; *s && out + 1 < sizeof(buf); s++) {
        unsigned char c = (unsigned char)*s;
        bool hi = (c & 128) != 0;
        unsigned char lo = c & 127;
        if (ccase == 1 && lo >= 'A' && lo <= 'Z') lo = (unsigned char)(lo - 'A' + 'a');
        else if (ccase == 2 && lo >= 'a' && lo <= 'z') lo = (unsigned char)(lo - 'a' + 'A');

        if ((lo >= 'A' && lo <= 'Z') || (lo >= 'a' && lo <= 'z')) {
            if (redalpha == 1) hi = false;
            else if (redalpha == 2) hi = true;
            else if (redalpha == 5) hi = !hi;
        } else if (lo >= '0' && lo <= '9') {
            if (rednum == 1) hi = false;
            else if (rednum == 2) hi = true;
            else if (rednum == 5) hi = !hi;
        }
        buf[out++] = (char)(lo | (hi ? 128 : 0));
    }
    buf[out] = '\0';
    Q1_G_INT(Q1_OFS_RETURN) = Q1_PF_TempString(buf);
}

static void Q1_PF_strpad(void)
{
    int width = (int)Q1_G_FLOAT(Q1_OFS_PARM0);
    const char *s = Q1_G_STRING(Q1_OFS_PARM1);
    char buf[Q1_TEMP_STRING_LEN];
    int slen = (int)strlen(s);
    int absw = abs(width);
    if (absw >= Q1_TEMP_STRING_LEN) absw = Q1_TEMP_STRING_LEN - 1;

    if (slen >= absw) {
        memcpy(buf, s, (size_t)absw);
        buf[absw] = '\0';
    } else if (width < 0) {
        /* Right-aligned */
        int pad = absw - slen;
        memset(buf, ' ', (size_t)pad);
        memcpy(buf + pad, s, (size_t)slen);
        buf[absw] = '\0';
    } else {
        /* Left-aligned */
        memcpy(buf, s, (size_t)slen);
        memset(buf + slen, ' ', (size_t)(absw - slen));
        buf[absw] = '\0';
    }
    Q1_G_INT(Q1_OFS_RETURN) = Q1_PF_TempString(buf);
}

static void Q1_PF_infoget(void)
{
    const char *info = Q1_G_STRING(Q1_OFS_PARM0);
    const char *key  = Q1_G_STRING(Q1_OFS_PARM1);
    if (!info || !key || !key[0]) {
        Q1_G_INT(Q1_OFS_RETURN) = 0;
        return;
    }
    const char *p = info;
    if (*p == '\\') p++;
    while (*p) {
        const char *k_end = strchr(p, '\\');
        if (!k_end) break;
        const char *v_start = k_end + 1;
        const char *v_end = strchr(v_start, '\\');
        size_t klen = (size_t)(k_end - p);
        size_t vlen = v_end ? (size_t)(v_end - v_start) : strlen(v_start);
        if (strlen(key) == klen && !strncmp(p, key, klen)) {
            char buf[Q1_TEMP_STRING_LEN];
            if (vlen >= sizeof(buf)) vlen = sizeof(buf) - 1;
            memcpy(buf, v_start, vlen);
            buf[vlen] = '\0';
            Q1_G_INT(Q1_OFS_RETURN) = Q1_PF_TempString(buf);
            return;
        }
        p = v_end ? (v_end + 1) : (v_start + vlen);
    }
    Q1_G_INT(Q1_OFS_RETURN) = 0;
}

static void Q1_PF_infoadd(void)
{
    const char *info = Q1_G_STRING(Q1_OFS_PARM0);
    const char *key  = Q1_G_STRING(Q1_OFS_PARM1);
    const char *val  = Q1_G_STRING(Q1_OFS_PARM2);
    char out[Q1_TEMP_STRING_LEN];
    out[0] = '\0';

    if (info && info[0]) {
        const char *p = info;
        if (*p == '\\') p++;
        while (*p) {
            const char *k_end = strchr(p, '\\');
            if (!k_end) break;
            const char *v_start = k_end + 1;
            const char *v_end = strchr(v_start, '\\');
            size_t klen = (size_t)(k_end - p);
            size_t vlen = v_end ? (size_t)(v_end - v_start) : strlen(v_start);
            if (!key || strlen(key) != klen || strncmp(p, key, klen) != 0) {
                char pair[512];
                Q_snprintf(pair, sizeof(pair), "\\%.*s\\%.*s",
                           (int)klen, p, (int)vlen, v_start);
                Q_strlcat(out, pair, sizeof(out));
            }
            p = v_end ? (v_end + 1) : (v_start + vlen);
        }
    }
    if (key && key[0] && val && val[0]) {
        char pair[512];
        Q_snprintf(pair, sizeof(pair), "\\%s\\%s", key, val);
        Q_strlcat(out, pair, sizeof(out));
    }
    Q1_G_INT(Q1_OFS_RETURN) = Q1_PF_TempString(out);
}

static void Q1_PF_strncmp(void)
{
    Q1_G_FLOAT(Q1_OFS_RETURN) = (float)strncmp(Q1_G_STRING(Q1_OFS_PARM0),
                                               Q1_G_STRING(Q1_OFS_PARM1),
                                               (size_t)max((int)Q1_G_FLOAT(Q1_OFS_PARM2), 0));
}

static void Q1_PF_strcasecmp(void)
{
    Q1_G_FLOAT(Q1_OFS_RETURN) = (float)Q_stricmp(Q1_G_STRING(Q1_OFS_PARM0),
                                                 Q1_G_STRING(Q1_OFS_PARM1));
}

static void Q1_PF_strncasecmp(void)
{
    Q1_G_FLOAT(Q1_OFS_RETURN) = (float)Q_strncasecmp(Q1_G_STRING(Q1_OFS_PARM0),
                                                     Q1_G_STRING(Q1_OFS_PARM1),
                                                     (size_t)max((int)Q1_G_FLOAT(Q1_OFS_PARM2), 0));
}

static void Q1_PF_strtolower(void)
{
    const char *s = Q1_G_STRING(Q1_OFS_PARM0);
    char buf[Q1_TEMP_STRING_LEN];
    size_t i = 0;
    for (; s[i] && i + 1 < sizeof(buf); i++) {
        buf[i] = (char)tolower((unsigned char)s[i]);
    }
    buf[i] = '\0';
    Q1_G_INT(Q1_OFS_RETURN) = Q1_PF_TempString(buf);
}

static void Q1_PF_strtoupper(void)
{
    const char *s = Q1_G_STRING(Q1_OFS_PARM0);
    char buf[Q1_TEMP_STRING_LEN];
    size_t i = 0;
    for (; s[i] && i + 1 < sizeof(buf); i++) {
        buf[i] = (char)toupper((unsigned char)s[i]);
    }
    buf[i] = '\0';
    Q1_G_INT(Q1_OFS_RETURN) = Q1_PF_TempString(buf);
}

static void Q1_PF_strdecolorize_impl(const char *s, char *out, size_t out_sz)
{
    size_t oi = 0;
    for (size_t i = 0; s[i] && oi + 1 < out_sz; ) {
        if (s[i] == '^') {
            if (s[i + 1] == '^') {
                out[oi++] = '^';
                i += 2;
                continue;
            }
            if (s[i + 1] >= '0' && s[i + 1] <= '9') {
                i += 2;
                continue;
            }
            if (s[i + 1] == 'x' && s[i + 2] && s[i + 3] && s[i + 4]) {
                i += 5;
                continue;
            }
        }
        out[oi++] = s[i++];
    }
    out[oi] = '\0';
}

static void Q1_PF_strlennocol(void)
{
    char buf[Q1_TEMP_STRING_LEN];
    Q1_PF_strdecolorize_impl(Q1_G_STRING(Q1_OFS_PARM0), buf, sizeof(buf));
    Q1_G_FLOAT(Q1_OFS_RETURN) = (float)strlen(buf);
}

static void Q1_PF_strdecolorize(void)
{
    char buf[Q1_TEMP_STRING_LEN];
    Q1_PF_strdecolorize_impl(Q1_G_STRING(Q1_OFS_PARM0), buf, sizeof(buf));
    Q1_G_INT(Q1_OFS_RETURN) = Q1_PF_TempString(buf);
}

static void Q1_PF_strreplace_impl(bool nocase)
{
    const char *search  = Q1_G_STRING(Q1_OFS_PARM0);
    const char *replace = Q1_G_STRING(Q1_OFS_PARM1);
    const char *subject = Q1_G_STRING(Q1_OFS_PARM2);
    size_t slen = strlen(search);
    if (!slen) {
        Q1_G_INT(Q1_OFS_RETURN) = Q1_PF_TempString(subject);
        return;
    }
    char out[Q1_TEMP_STRING_LEN];
    size_t oi = 0;
    const char *p = subject;
    while (*p && oi + 1 < sizeof(out)) {
        bool match = nocase ? (Q_strncasecmp(p, search, slen) == 0)
                            : (strncmp(p, search, slen) == 0);
        if (match) {
            for (const char *r = replace; *r && oi + 1 < sizeof(out); r++) {
                out[oi++] = *r;
            }
            p += slen;
        } else {
            out[oi++] = *p++;
        }
    }
    out[oi] = '\0';
    Q1_G_INT(Q1_OFS_RETURN) = Q1_PF_TempString(out);
}

static void Q1_PF_strreplace(void)  { Q1_PF_strreplace_impl(false); }
static void Q1_PF_strireplace(void) { Q1_PF_strreplace_impl(true); }

static void Q1_PF_tokenize(void)
{
    const char *s = Q1_G_STRING(Q1_OFS_PARM0);
    q1_pr.tok_argc = 0;
    char *dst = q1_pr.tok_buf;
    char *dst_end = q1_pr.tok_buf + sizeof(q1_pr.tok_buf) - 1;
    const char *p = s;

    while (*p && q1_pr.tok_argc < Q1_MAX_QC_TOKENS && dst < dst_end) {
        while (*p && (unsigned char)*p <= ' ') p++;
        if (!*p) break;
        if (p[0] == '/' && p[1] == '/') break;

        int idx = q1_pr.tok_argc;
        q1_pr.tok_argv[idx] = dst;
        if (*p == '"') {
            p++;
            q1_pr.tok_start[idx] = (int)(p - s);
            while (*p && *p != '"' && dst < dst_end) *dst++ = *p++;
            q1_pr.tok_end[idx] = (int)(p - s);
            if (*p == '"') p++;
        } else if (*p == '{' || *p == '}' || *p == ')' || *p == '(' || *p == '\'' || *p == ':') {
            q1_pr.tok_start[idx] = (int)(p - s);
            *dst++ = *p++;
            q1_pr.tok_end[idx] = (int)(p - s);
        } else {
            q1_pr.tok_start[idx] = (int)(p - s);
            while (*p && (unsigned char)*p > ' ' &&
                   *p != '"' && *p != '{' && *p != '}' && *p != '(' && *p != ')' &&
                   *p != '\'' && *p != ':' && dst < dst_end) {
                *dst++ = *p++;
            }
            q1_pr.tok_end[idx] = (int)(p - s);
        }
        *dst++ = '\0';
        q1_pr.tok_argc++;
    }
    Q1_G_FLOAT(Q1_OFS_RETURN) = (float)q1_pr.tok_argc;
}

static void Q1_PF_tokenize_console(void)
{
    const char *s = Q1_G_STRING(Q1_OFS_PARM0);
    q1_pr.tok_argc = 0;
    char *dst = q1_pr.tok_buf;
    char *dst_end = q1_pr.tok_buf + sizeof(q1_pr.tok_buf) - 1;
    const char *p = s;

    while (*p && q1_pr.tok_argc < Q1_MAX_QC_TOKENS && dst < dst_end) {
        while (*p && (unsigned char)*p <= ' ') p++;
        if (!*p) break;
        int idx = q1_pr.tok_argc;
        q1_pr.tok_argv[idx] = dst;
        if (*p == '"') {
            p++;
            q1_pr.tok_start[idx] = (int)(p - s);
            while (*p && *p != '"' && dst < dst_end) *dst++ = *p++;
            q1_pr.tok_end[idx] = (int)(p - s);
            if (*p == '"') p++;
        } else {
            q1_pr.tok_start[idx] = (int)(p - s);
            while (*p && (unsigned char)*p > ' ' && dst < dst_end) *dst++ = *p++;
            q1_pr.tok_end[idx] = (int)(p - s);
        }
        *dst++ = '\0';
        q1_pr.tok_argc++;
    }
    Q1_G_FLOAT(Q1_OFS_RETURN) = (float)q1_pr.tok_argc;
}

static void Q1_PF_tokenizebyseparator(void)
{
    const char *s = Q1_G_STRING(Q1_OFS_PARM0);
    const char *seps[7];
    size_t seplens[7];
    int nseps = 0;
    for (int i = 1; i < q1_pr.argc && nseps < 7; i++) {
        const char *sep = Q1_G_STRING(Q1_OFS_PARM0 + i * 3);
        if (sep && sep[0]) {
            seps[nseps] = sep;
            seplens[nseps] = strlen(sep);
            nseps++;
        }
    }

    q1_pr.tok_argc = 0;
    char *dst = q1_pr.tok_buf;
    char *dst_end = q1_pr.tok_buf + sizeof(q1_pr.tok_buf) - 1;
    const char *p = s;

    if (!*p) {
        Q1_G_FLOAT(Q1_OFS_RETURN) = 0.0f;
        return;
    }

    while (q1_pr.tok_argc < Q1_MAX_QC_TOKENS && dst < dst_end) {
        int idx = q1_pr.tok_argc;
        q1_pr.tok_argv[idx] = dst;
        q1_pr.tok_start[idx] = (int)(p - s);

        bool hit_sep = false;
        while (*p && dst < dst_end) {
            int matched_len = 0;
            for (int k = 0; k < nseps; k++) {
                if (!strncmp(p, seps[k], seplens[k])) {
                    matched_len = (int)seplens[k];
                    break;
                }
            }
            if (matched_len > 0) {
                q1_pr.tok_end[idx] = (int)(p - s);
                p += matched_len;
                hit_sep = true;
                break;
            }
            *dst++ = *p++;
        }
        if (!hit_sep) {
            q1_pr.tok_end[idx] = (int)(p - s);
        }
        *dst++ = '\0';
        q1_pr.tok_argc++;
        if (!hit_sep) break;
    }
    Q1_G_FLOAT(Q1_OFS_RETURN) = (float)q1_pr.tok_argc;
}

static void Q1_PF_argv(void)
{
    int idx = (int)Q1_G_FLOAT(Q1_OFS_PARM0);
    if (idx < 0) idx = q1_pr.tok_argc + idx;
    if (idx < 0 || idx >= q1_pr.tok_argc) {
        Q1_G_INT(Q1_OFS_RETURN) = 0;
        return;
    }
    Q1_G_INT(Q1_OFS_RETURN) = Q1_PF_TempString(q1_pr.tok_argv[idx]);
}

static void Q1_PF_argv_start_index(void)
{
    int idx = (int)Q1_G_FLOAT(Q1_OFS_PARM0);
    if (idx < 0) idx = q1_pr.tok_argc + idx;
    Q1_G_FLOAT(Q1_OFS_RETURN) = (idx >= 0 && idx < q1_pr.tok_argc) ? (float)q1_pr.tok_start[idx] : -1.0f;
}

static void Q1_PF_argv_end_index(void)
{
    int idx = (int)Q1_G_FLOAT(Q1_OFS_PARM0);
    if (idx < 0) idx = q1_pr.tok_argc + idx;
    Q1_G_FLOAT(Q1_OFS_RETURN) = (idx >= 0 && idx < q1_pr.tok_argc) ? (float)q1_pr.tok_end[idx] : -1.0f;
}

static void Q1_PF_sprintf(void)
{
    const char *fmt = Q1_G_STRING(Q1_OFS_PARM0);
    char out[Q1_TEMP_STRING_LEN];
    size_t oi = 0;
    int arg = 1;

    for (const char *p = fmt; *p && oi + 1 < sizeof(out); ) {
        if (*p != '%') {
            out[oi++] = *p++;
            continue;
        }
        p++;
        if (*p == '%') {
            out[oi++] = '%';
            p++;
            continue;
        }
        /* Parse optional safe flags, width, precision */
        char spec[32];
        size_t si = 0;
        spec[si++] = '%';
        while (*p && (*p == '-' || *p == '+' || *p == ' ' || *p == '0' || *p == '#') && si + 4 < sizeof(spec)) {
            spec[si++] = *p++;
        }
        while (*p && isdigit((unsigned char)*p) && si + 4 < sizeof(spec)) {
            spec[si++] = *p++;
        }
        if (*p == '.' && si + 4 < sizeof(spec)) {
            spec[si++] = *p++;
            while (*p && isdigit((unsigned char)*p) && si + 4 < sizeof(spec)) {
                spec[si++] = *p++;
            }
        }
        char conv = *p ? *p++ : '\0';
        char piece[256];
        piece[0] = '\0';
        int parm = Q1_OFS_PARM0 + arg * 3;

        switch (conv) {
        case 's': {
            const char *sv = (arg < q1_pr.argc) ? Q1_G_STRING(parm) : "";
            arg++;
            spec[si++] = 's'; spec[si] = '\0';
            Q_snprintf(piece, sizeof(piece), spec, sv);
            break;
        }
        case 'd':
        case 'i': {
            int iv = (arg < q1_pr.argc) ? (int)Q1_G_FLOAT(parm) : 0;
            arg++;
            spec[si++] = 'd'; spec[si] = '\0';
            Q_snprintf(piece, sizeof(piece), spec, iv);
            break;
        }
        case 'u':
        case 'x':
        case 'X': {
            unsigned uv = (arg < q1_pr.argc) ? (unsigned)(int)Q1_G_FLOAT(parm) : 0u;
            arg++;
            spec[si++] = conv; spec[si] = '\0';
            Q_snprintf(piece, sizeof(piece), spec, uv);
            break;
        }
        case 'f':
        case 'g':
        case 'G':
        case 'e':
        case 'E': {
            double fv = (arg < q1_pr.argc) ? (double)Q1_G_FLOAT(parm) : 0.0;
            arg++;
            spec[si++] = conv; spec[si] = '\0';
            Q_snprintf(piece, sizeof(piece), spec, fv);
            break;
        }
        case 'c': {
            int cv = (arg < q1_pr.argc) ? ((int)Q1_G_FLOAT(parm) & 0xff) : ' ';
            arg++;
            piece[0] = (char)(cv ? cv : ' ');
            piece[1] = '\0';
            break;
        }
        case 'v': {
            const float *vv = (arg < q1_pr.argc) ? Q1_G_VECTOR(parm) : vec3_origin;
            arg++;
            Q_snprintf(piece, sizeof(piece), "'%g %g %g'", vv[0], vv[1], vv[2]);
            break;
        }
        default:
            break;
        }

        for (size_t k = 0; piece[k] && oi + 1 < sizeof(out); k++) {
            out[oi++] = piece[k];
        }
    }
    out[oi] = '\0';
    Q1_G_INT(Q1_OFS_RETURN) = Q1_PF_TempString(out);
}

/* =========================================================================
 * DP_QC_GETSURFACE & DP_QC_GETSURFACEPOINTATTRIBUTE (#434-#439, #486, #628-#629)
 *   Unified across client (USE_REF -> bsp->faces) and dedicated/test (!USE_REF -> ded_surfaces).
 * ========================================================================= */

typedef struct {
    const bsp_t         *bsp;
    int                 num_verts;
    vec3_t              normal;
    float               dist;
    const char          *tex_name;
#if USE_REF
    const mface_t       *face;
#else
    const q1_ded_surface_t *ds;
#endif
} q1_surf_ref_t;

static void Q1_SurfTransformPoint(const q1_edict_t *ent, const vec3_t local, vec3_t out)
{
    if (ent && ent != Q1_EDICT_NUM(0) &&
        (ent->v.angles[0] != 0.0f || ent->v.angles[1] != 0.0f || ent->v.angles[2] != 0.0f)) {
        vec3_t fwd, right, up;
        AngleVectors(ent->v.angles, fwd, right, up);
        for (int i = 0; i < 3; i++) {
            out[i] = local[0] * fwd[i] - local[1] * right[i] + local[2] * up[i] + ent->v.origin[i];
        }
    } else if (ent && ent != Q1_EDICT_NUM(0)) {
        VectorAdd(local, ent->v.origin, out);
    } else {
        VectorCopy(local, out);
    }
}

static bool Q1_GetSurfaceRef(const q1_edict_t *ent, int surfnum, q1_surf_ref_t *out)
{
    int sub = 0;
    const bsp_t *bsp = Q1_SV_GetEntityBspModel(ent, &sub);
    if (!bsp || !bsp->q1_data || sub < 0 || sub >= bsp->q1_data->num_submodels) {
        return false;
    }
    memset(out, 0, sizeof(*out));
    out->bsp = bsp;
#if USE_REF
    if (!bsp->models || sub >= bsp->nummodels) return false;
    const mmodel_t *m = &bsp->models[sub];
    if (!m->firstface || surfnum < 0 || surfnum >= m->numfaces) return false;
    const mface_t *face = &m->firstface[surfnum];
    if (!face->plane) return false;
    out->face = face;
    out->num_verts = face->numsurfedges;
    VectorCopy(face->plane->normal, out->normal);
    out->dist = face->plane->dist;
    if (face->drawflags & DSURF_PLANEBACK) {
        VectorNegate(out->normal, out->normal);
        out->dist = -out->dist;
    }
    out->tex_name = "";
    if (face->texinfo) {
        out->tex_name = face->texinfo->name;
        int ti = (int)(face->texinfo - bsp->texinfo);
        if (bsp->q1_data->texinfo_miptex && bsp->q1_data->miptex && ti >= 0 && ti < bsp->numtexinfo) {
            int mt = bsp->q1_data->texinfo_miptex[ti];
            if (mt >= 0 && mt < bsp->q1_data->num_miptex) {
                out->tex_name = bsp->q1_data->miptex[mt].name;
            }
        }
    }
    return true;
#else
    const q1_submodel_t *sm = &bsp->q1_data->submodels[sub];
    if (!bsp->q1_data->ded_surfaces || surfnum < 0 || surfnum >= sm->numfaces) return false;
    int fidx = sm->firstface + surfnum;
    if (fidx < 0 || fidx >= bsp->q1_data->num_ded_surfaces) return false;
    const q1_ded_surface_t *ds = &bsp->q1_data->ded_surfaces[fidx];
    if (ds->num_verts < 3) return false;
    out->ds = ds;
    out->num_verts = ds->num_verts;
    VectorCopy(ds->normal, out->normal);
    out->dist = ds->dist;
    out->tex_name = (ds->miptex_index >= 0 && ds->miptex_index < bsp->q1_data->num_miptex)
                        ? bsp->q1_data->miptex[ds->miptex_index].name : "";
    return true;
#endif
}

static void Q1_SurfGetLocalVert(const q1_surf_ref_t *sr, int idx, vec3_t out)
{
#if USE_REF
    const msurfedge_t *se = &sr->face->firstsurfedge[idx];
    const medge_t *edge = &sr->bsp->edges[se->edge];
    VectorCopy(sr->bsp->vertices[edge->v[se->vert]].point, out);
#else
    VectorCopy(sr->bsp->q1_data->ded_verts[sr->ds->first_vert + (uint32_t)idx], out);
#endif
}

static float Q1_SurfClosestPoint(const q1_surf_ref_t *sr, const vec3_t local_pt, vec3_t out_clamped)
{
    if (sr->num_verts < 3) {
        VectorCopy(local_pt, out_clamped);
        return 1e30f;
    }
    float d = DotProduct(local_pt, sr->normal) - sr->dist;
    vec3_t proj;
    VectorMA(local_pt, -d, sr->normal, proj);

    bool all_nonneg = true;
    bool all_nonpos = true;
    float best_d2 = 1e30f;
    vec3_t best_pt;
    VectorCopy(proj, best_pt);

    for (int i = 0; i < sr->num_verts; i++) {
        vec3_t v0, v1, edge, edgenorm, rel;
        Q1_SurfGetLocalVert(sr, i, v0);
        Q1_SurfGetLocalVert(sr, (i + 1) % sr->num_verts, v1);
        VectorSubtract(v1, v0, edge);
        CrossProduct(edge, sr->normal, edgenorm);
        VectorSubtract(proj, v0, rel);
        float side = DotProduct(rel, edgenorm);
        if (side < -1e-4f) all_nonneg = false;
        if (side >  1e-4f) all_nonpos = false;
        float elen2 = DotProduct(edge, edge);
        float t = (elen2 > 1e-6f) ? Q_clipf(DotProduct(rel, edge) / elen2, 0.0f, 1.0f) : 0.0f;
        vec3_t ep, diff;
        VectorMA(v0, t, edge, ep);
        VectorSubtract(local_pt, ep, diff);
        float dd = DotProduct(diff, diff);
        if (dd < best_d2) {
            best_d2 = dd;
            VectorCopy(ep, best_pt);
        }
    }

    if (all_nonneg || all_nonpos) {
        VectorCopy(proj, out_clamped);
        return d * d;
    }
    VectorCopy(best_pt, out_clamped);
    return best_d2;
}

static void Q1_PF_getsurfacenumpoints(void)
{
    q1_surf_ref_t sr;
    Q1_G_FLOAT(Q1_OFS_RETURN) = Q1_GetSurfaceRef(Q1_G_EDICT(Q1_OFS_PARM0), (int)Q1_G_FLOAT(Q1_OFS_PARM1), &sr)
                                    ? (float)sr.num_verts : 0.0f;
}

static void Q1_PF_getsurfacepoint(void)
{
    q1_edict_t *ent = Q1_G_EDICT(Q1_OFS_PARM0);
    int surfnum = (int)Q1_G_FLOAT(Q1_OFS_PARM1);
    int ptnum   = (int)Q1_G_FLOAT(Q1_OFS_PARM2);
    q1_surf_ref_t sr;
    if (!Q1_GetSurfaceRef(ent, surfnum, &sr) || ptnum < 0 || ptnum >= sr.num_verts) {
        VectorClear(Q1_G_VECTOR(Q1_OFS_RETURN));
        return;
    }
    vec3_t local;
    Q1_SurfGetLocalVert(&sr, ptnum, local);
    Q1_SurfTransformPoint(ent, local, Q1_G_VECTOR(Q1_OFS_RETURN));
}

static void Q1_PF_getsurfacenormal(void)
{
    q1_edict_t *ent = Q1_G_EDICT(Q1_OFS_PARM0);
    int surfnum = (int)Q1_G_FLOAT(Q1_OFS_PARM1);
    q1_surf_ref_t sr;
    if (!Q1_GetSurfaceRef(ent, surfnum, &sr)) {
        VectorClear(Q1_G_VECTOR(Q1_OFS_RETURN));
        return;
    }
    vec3_t n;
    VectorCopy(sr.normal, n);
    if (ent && ent != Q1_EDICT_NUM(0) &&
        (ent->v.angles[0] != 0.0f || ent->v.angles[1] != 0.0f || ent->v.angles[2] != 0.0f)) {
        vec3_t fwd, right, up, tmp;
        AngleVectors(ent->v.angles, fwd, right, up);
        VectorCopy(n, tmp);
        for (int i = 0; i < 3; i++) {
            n[i] = tmp[0] * fwd[i] - tmp[1] * right[i] + tmp[2] * up[i];
        }
    }
    VectorCopy(n, Q1_G_VECTOR(Q1_OFS_RETURN));
}

static void Q1_PF_getsurfacetexture(void)
{
    q1_surf_ref_t sr;
    if (!Q1_GetSurfaceRef(Q1_G_EDICT(Q1_OFS_PARM0), (int)Q1_G_FLOAT(Q1_OFS_PARM1), &sr)) {
        Q1_G_INT(Q1_OFS_RETURN) = 0;
        return;
    }
    Q1_G_INT(Q1_OFS_RETURN) = Q1_PF_TempString(sr.tex_name);
}

typedef struct {
    const q1_edict_t *ent;
    const bsp_t      *bsp;
    vec3_t            local_pt;
    int               best_surf;
    float             best_d2;
} q1_surf_search_t;

static float Q1_PointBoxDist2(const vec3_t pt, const vec3_t mins, const vec3_t maxs)
{
    float d2 = 0.0f;
    for (int i = 0; i < 3; i++) {
        if (pt[i] < mins[i]) {
            float d = mins[i] - pt[i];
            d2 += d * d;
        } else if (pt[i] > maxs[i]) {
            float d = pt[i] - maxs[i];
            d2 += d * d;
        }
    }
    return d2;
}

static void Q1_SurfNearPointRecursive(q1_surf_search_t *ctx, const mnode_t *node)
{
    if (!node || !node->plane) {
        return;
    }
    const bsp_t *bsp = ctx->bsp;
    const float *mins, *maxs;
    int first_idx, count;
#if USE_REF
    mins = node->mins;
    maxs = node->maxs;
    first_idx = (node->firstface && bsp->models && bsp->models[0].firstface)
                    ? (int)(node->firstface - bsp->models[0].firstface) : 0;
    count = node->numfaces;
#else
    int nidx = (int)(node - bsp->nodes);
    if (nidx < 0 || nidx >= bsp->q1_data->num_ded_nodes) return;
    const q1_ded_node_t *dn = &bsp->q1_data->ded_nodes[nidx];
    mins = dn->mins;
    maxs = dn->maxs;
    first_idx = (int)dn->firstface;
    count = (int)dn->numfaces;
#endif

    if (Q1_PointBoxDist2(ctx->local_pt, mins, maxs) >= ctx->best_d2) {
        return;
    }

    float pd = PlaneDiffFast(ctx->local_pt, node->plane);
    float pd2 = pd * pd;
    int near_side = (pd < 0.0f) ? 1 : 0;

    /* Visit nearer subtree first to tighten best_d2 rapidly */
    Q1_SurfNearPointRecursive(ctx, node->children[near_side]);

    /* Test faces lying on this split plane only if plane itself is closer than best_d2 */
    if (pd2 < ctx->best_d2 && count > 0) {
        vec3_t dummy;
        for (int i = 0; i < count; i++) {
            int fidx = first_idx + i;
            q1_surf_ref_t sr;
            if (!Q1_GetSurfaceRef(ctx->ent, fidx, &sr)) continue;
            float d2 = Q1_SurfClosestPoint(&sr, ctx->local_pt, dummy);
            if (d2 < ctx->best_d2) {
                ctx->best_d2 = d2;
                ctx->best_surf = fidx;
            }
        }
    }

    /* Visit farther subtree only if it can beat best_d2 */
    if (pd2 < ctx->best_d2) {
        Q1_SurfNearPointRecursive(ctx, node->children[near_side ^ 1]);
    }
}

static void Q1_PF_getsurfacenearpoint(void)
{
    q1_edict_t *ent = Q1_G_EDICT(Q1_OFS_PARM0);
    const float *pt = Q1_G_VECTOR(Q1_OFS_PARM1);
    int sub = 0;
    const bsp_t *bsp = Q1_SV_GetEntityBspModel(ent, &sub);
    if (!bsp || !bsp->q1_data || sub < 0 || sub >= bsp->q1_data->num_submodels) {
        Q1_G_FLOAT(Q1_OFS_RETURN) = -1.0f;
        return;
    }
    const int numfaces = bsp->q1_data->submodels[sub].numfaces;
    if (numfaces <= 0) {
        Q1_G_FLOAT(Q1_OFS_RETURN) = -1.0f;
        return;
    }

    vec3_t local_pt;
    if (ent && ent != Q1_EDICT_NUM(0)) {
        VectorSubtract(pt, ent->v.origin, local_pt);
        if (ent->v.angles[0] != 0.0f || ent->v.angles[1] != 0.0f || ent->v.angles[2] != 0.0f) {
            vec3_t fwd, right, up, tmp;
            AngleVectors(ent->v.angles, fwd, right, up);
            VectorCopy(local_pt, tmp);
            local_pt[0] = DotProduct(tmp, fwd);
            local_pt[1] = -DotProduct(tmp, right);
            local_pt[2] = DotProduct(tmp, up);
        }
    } else {
        VectorCopy(pt, local_pt);
    }

    /* O(log N) exact BSP branch-and-bound for world model (both client and dedicated server) */
    if (sub == 0 && bsp->nodes && bsp->models && bsp->models[0].headnode) {
        q1_surf_search_t ctx;
        ctx.ent = ent;
        ctx.bsp = bsp;
        VectorCopy(local_pt, ctx.local_pt);
        ctx.best_surf = -1;
        ctx.best_d2 = 1e30f;

        Q1_SurfNearPointRecursive(&ctx, bsp->models[0].headnode);
        if (ctx.best_surf >= 0) {
            Q1_G_FLOAT(Q1_OFS_RETURN) = (float)ctx.best_surf;
            return;
        }
    }

    /* Submodels (small face count) or synthetic BSP fallback */
    int best_surf = -1;
    float best_d2 = 1e30f;
    vec3_t dummy;
    for (int i = 0; i < numfaces; i++) {
        q1_surf_ref_t sr;
        if (!Q1_GetSurfaceRef(ent, i, &sr)) continue;
        float pd = DotProduct(local_pt, sr.normal) - sr.dist;
        if (pd * pd >= best_d2) continue;
        float d2 = Q1_SurfClosestPoint(&sr, local_pt, dummy);
        if (d2 < best_d2) {
            best_d2 = d2;
            best_surf = i;
        }
    }
    Q1_G_FLOAT(Q1_OFS_RETURN) = (float)best_surf;
}

static void Q1_PF_getsurfaceclippedpoint(void)
{
    q1_edict_t *ent = Q1_G_EDICT(Q1_OFS_PARM0);
    int surfnum = (int)Q1_G_FLOAT(Q1_OFS_PARM1);
    const float *pt = Q1_G_VECTOR(Q1_OFS_PARM2);
    q1_surf_ref_t sr;
    if (!Q1_GetSurfaceRef(ent, surfnum, &sr)) {
        VectorCopy(pt, Q1_G_VECTOR(Q1_OFS_RETURN));
        return;
    }

    vec3_t local_pt, clamped;
    if (ent && ent != Q1_EDICT_NUM(0)) {
        VectorSubtract(pt, ent->v.origin, local_pt);
        if (ent->v.angles[0] != 0.0f || ent->v.angles[1] != 0.0f || ent->v.angles[2] != 0.0f) {
            vec3_t fwd, right, up, tmp;
            AngleVectors(ent->v.angles, fwd, right, up);
            VectorCopy(local_pt, tmp);
            local_pt[0] = DotProduct(tmp, fwd);
            local_pt[1] = -DotProduct(tmp, right);
            local_pt[2] = DotProduct(tmp, up);
        }
    } else {
        VectorCopy(pt, local_pt);
    }
    Q1_SurfClosestPoint(&sr, local_pt, clamped);
    Q1_SurfTransformPoint(ent, clamped, Q1_G_VECTOR(Q1_OFS_RETURN));
}

static void Q1_PF_getsurfacepointattribute(void)
{
    q1_edict_t *ent = Q1_G_EDICT(Q1_OFS_PARM0);
    int surfnum = (int)Q1_G_FLOAT(Q1_OFS_PARM1);
    int ptnum   = (int)Q1_G_FLOAT(Q1_OFS_PARM2);
    int attr    = (int)Q1_G_FLOAT(Q1_OFS_PARM3);
    q1_surf_ref_t sr;
    if (!Q1_GetSurfaceRef(ent, surfnum, &sr) || ptnum < 0 || ptnum >= sr.num_verts) {
        VectorClear(Q1_G_VECTOR(Q1_OFS_RETURN));
        return;
    }
    switch (attr) {
    case 0: { /* SPA_POSITION */
        vec3_t local;
        Q1_SurfGetLocalVert(&sr, ptnum, local);
        Q1_SurfTransformPoint(ent, local, Q1_G_VECTOR(Q1_OFS_RETURN));
        break;
    }
    case 3: { /* SPA_R_AXIS (surface normal) */
        vec3_t n;
        VectorCopy(sr.normal, n);
        if (ent && ent != Q1_EDICT_NUM(0) &&
            (ent->v.angles[0] != 0.0f || ent->v.angles[1] != 0.0f || ent->v.angles[2] != 0.0f)) {
            vec3_t fwd, right, up, tmp;
            AngleVectors(ent->v.angles, fwd, right, up);
            VectorCopy(n, tmp);
            for (int i = 0; i < 3; i++) {
                n[i] = tmp[0] * fwd[i] - tmp[1] * right[i] + tmp[2] * up[i];
            }
        }
        VectorCopy(n, Q1_G_VECTOR(Q1_OFS_RETURN));
        break;
    }
    case 6: /* SPA_LIGHTMAP0_COLOR */
        VectorSet(Q1_G_VECTOR(Q1_OFS_RETURN), 1.0f, 1.0f, 1.0f);
        break;
    default:
        VectorClear(Q1_G_VECTOR(Q1_OFS_RETURN));
        break;
    }
}

static void Q1_PF_getsurfacenumtriangles(void)
{
    q1_surf_ref_t sr;
    Q1_G_FLOAT(Q1_OFS_RETURN) = (Q1_GetSurfaceRef(Q1_G_EDICT(Q1_OFS_PARM0), (int)Q1_G_FLOAT(Q1_OFS_PARM1), &sr) &&
                                 sr.num_verts >= 3)
                                    ? (float)(sr.num_verts - 2) : 0.0f;
}

static void Q1_PF_getsurfacetriangle(void)
{
    q1_surf_ref_t sr;
    int tri = (int)Q1_G_FLOAT(Q1_OFS_PARM2);
    if (!Q1_GetSurfaceRef(Q1_G_EDICT(Q1_OFS_PARM0), (int)Q1_G_FLOAT(Q1_OFS_PARM1), &sr) ||
        tri < 0 || tri >= sr.num_verts - 2) {
        VectorClear(Q1_G_VECTOR(Q1_OFS_RETURN));
        return;
    }
    if (q1_pr.argc >= 4) {
        int index = (int)Q1_G_FLOAT(Q1_OFS_PARM3);
        if (index < 0 || index > 2) {
            Q1_G_FLOAT(Q1_OFS_RETURN) = 0.0f;
            return;
        }
        Q1_G_FLOAT(Q1_OFS_RETURN) = (index == 0) ? 0.0f : (float)(tri + index);
        return;
    }
    VectorSet(Q1_G_VECTOR(Q1_OFS_RETURN), 0.0f, (float)(tri + 1), (float)(tri + 2));
}

/* =========================================================================
 * DP_TE_* & DP_SV_POINTPARTICLES (#335-#337, #405-#433, #457)
 * ========================================================================= */

static void Q1_PF_particleeffectnum(void)
{
    const char *name = Q1_G_STRING(Q1_OFS_PARM0);
    if (!name || !name[0]) {
        Q1_G_FLOAT(Q1_OFS_RETURN) = -1.0f;
        return;
    }
    int idx = Q1_EffectInfo_Find(name);
    Q1_G_FLOAT(Q1_OFS_RETURN) = (float)idx;
}

static void Q1_PF_pointparticles(void)
{
    int eff = (int)Q1_G_FLOAT(Q1_OFS_PARM0);
    const float *org = Q1_G_VECTOR(Q1_OFS_PARM1);
    const float *vel = (q1_pr.argc >= 3) ? Q1_G_VECTOR(Q1_OFS_PARM2) : vec3_origin;
    int count = (q1_pr.argc >= 4) ? (int)Q1_G_FLOAT(Q1_OFS_PARM3) : 1;
    if (eff <= 0 || count <= 0) return;

    if (q1_sv.protocol == Q1_PROTOCOL_NETQUAKE) {
        Q1_SV_StartParticle(org, vel, 73, Q_clip(count * 8, 1, 255));
        return;
    }
    SZ_WriteByte(&q1_sv.datagram, Q1_SVC_TEMP_ENTITY);
    SZ_WriteByte(&q1_sv.datagram, Q1_TE_POINTPARTICLES);
    SZ_WriteShort(&q1_sv.datagram, eff & 0xffff);
    for (int i = 0; i < 3; i++) Q1_MSG_WriteCoord(&q1_sv.datagram, org[i], q1_sv.protocol_flags);
    for (int i = 0; i < 3; i++) Q1_MSG_WriteCoord(&q1_sv.datagram, vel[i], q1_sv.protocol_flags);
    SZ_WriteShort(&q1_sv.datagram, Q_clip(count, 1, 255));
}

static void Q1_PF_trailparticles(void)
{
    int eff = (int)Q1_G_FLOAT(Q1_OFS_PARM1);
    const float *start = Q1_G_VECTOR(Q1_OFS_PARM2);
    const float *end   = Q1_G_VECTOR(Q1_OFS_PARM3);
    if (eff <= 0) return;

    if (q1_sv.protocol == Q1_PROTOCOL_NETQUAKE) {
        Q1_SV_StartParticle(start, vec3_origin, 73, 8);
        return;
    }
    SZ_WriteByte(&q1_sv.datagram, Q1_SVC_TEMP_ENTITY);
    SZ_WriteByte(&q1_sv.datagram, Q1_TE_TRAILPARTICLES);
    SZ_WriteShort(&q1_sv.datagram, eff & 0xffff);
    for (int i = 0; i < 3; i++) Q1_MSG_WriteCoord(&q1_sv.datagram, start[i], q1_sv.protocol_flags);
    for (int i = 0; i < 3; i++) Q1_MSG_WriteCoord(&q1_sv.datagram, end[i], q1_sv.protocol_flags);
}

static void Q1_PF_te_blood(void)
{
    const float *org = Q1_G_VECTOR(Q1_OFS_PARM0);
    const float *vel = Q1_G_VECTOR(Q1_OFS_PARM1);
    int count = Q_clip((int)Q1_G_FLOAT(Q1_OFS_PARM2), 1, 255);
    if (q1_sv.protocol == Q1_PROTOCOL_NETQUAKE) {
        Q1_SV_StartParticle(org, vel, 67, count);
        return;
    }
    SZ_WriteByte(&q1_sv.datagram, Q1_SVC_TEMP_ENTITY);
    SZ_WriteByte(&q1_sv.datagram, Q1_TE_BLOOD);
    for (int i = 0; i < 3; i++) Q1_MSG_WriteCoord(&q1_sv.datagram, org[i], q1_sv.protocol_flags);
    for (int i = 0; i < 3; i++) SZ_WriteByte(&q1_sv.datagram, Q_clip((int)vel[i], -128, 127) & 0xff);
    SZ_WriteByte(&q1_sv.datagram, count);
}

static void Q1_PF_te_bloodshower(void)
{
    const float *mins = Q1_G_VECTOR(Q1_OFS_PARM0);
    const float *maxs = Q1_G_VECTOR(Q1_OFS_PARM1);
    float speed = Q1_G_FLOAT(Q1_OFS_PARM2);
    int count = Q_clip((int)Q1_G_FLOAT(Q1_OFS_PARM3), 1, 1024);
    if (q1_sv.protocol == Q1_PROTOCOL_NETQUAKE) {
        vec3_t mid;
        VectorAvg(mins, maxs, mid);
        Q1_SV_StartParticle(mid, vec3_origin, 67, min(count, 255));
        return;
    }
    SZ_WriteByte(&q1_sv.datagram, Q1_SVC_TEMP_ENTITY);
    SZ_WriteByte(&q1_sv.datagram, Q1_TE_BLOODSHOWER);
    for (int i = 0; i < 3; i++) Q1_MSG_WriteCoord(&q1_sv.datagram, mins[i], q1_sv.protocol_flags);
    for (int i = 0; i < 3; i++) Q1_MSG_WriteCoord(&q1_sv.datagram, maxs[i], q1_sv.protocol_flags);
    Q1_MSG_WriteCoord(&q1_sv.datagram, speed, q1_sv.protocol_flags);
    SZ_WriteShort(&q1_sv.datagram, count);
}

static void Q1_PF_te_explosionrgb(void)
{
    const float *org = Q1_G_VECTOR(Q1_OFS_PARM0);
    const float *rgb = Q1_G_VECTOR(Q1_OFS_PARM1);
    if (q1_sv.protocol == Q1_PROTOCOL_NETQUAKE) {
        SZ_WriteByte(&q1_sv.datagram, Q1_SVC_TEMP_ENTITY);
        SZ_WriteByte(&q1_sv.datagram, Q1_TE_EXPLOSION);
        for (int i = 0; i < 3; i++) Q1_MSG_WriteCoord(&q1_sv.datagram, org[i], q1_sv.protocol_flags);
        return;
    }
    SZ_WriteByte(&q1_sv.datagram, Q1_SVC_TEMP_ENTITY);
    SZ_WriteByte(&q1_sv.datagram, Q1_TE_EXPLOSIONRGB);
    for (int i = 0; i < 3; i++) Q1_MSG_WriteCoord(&q1_sv.datagram, org[i], q1_sv.protocol_flags);
    for (int i = 0; i < 3; i++) SZ_WriteByte(&q1_sv.datagram, Q_clip((int)(rgb[i] * 255.0f), 0, 255));
}

static void Q1_PF_te_particlecube(void)
{
    const float *mins = Q1_G_VECTOR(Q1_OFS_PARM0);
    const float *maxs = Q1_G_VECTOR(Q1_OFS_PARM1);
    const float *dir  = Q1_G_VECTOR(Q1_OFS_PARM2);
    int count = Q_clip((int)Q1_G_FLOAT(Q1_OFS_PARM3), 1, 1024);
    int color = (int)Q1_G_FLOAT(Q1_OFS_PARM4) & 0xff;
    int grav  = (int)Q1_G_FLOAT(Q1_OFS_PARM5) ? 1 : 0;
    float jit = Q1_G_FLOAT(Q1_OFS_PARM6);
    if (q1_sv.protocol == Q1_PROTOCOL_NETQUAKE) return;
    SZ_WriteByte(&q1_sv.datagram, Q1_SVC_TEMP_ENTITY);
    SZ_WriteByte(&q1_sv.datagram, Q1_TE_PARTICLECUBE);
    for (int i = 0; i < 3; i++) Q1_MSG_WriteCoord(&q1_sv.datagram, mins[i], q1_sv.protocol_flags);
    for (int i = 0; i < 3; i++) Q1_MSG_WriteCoord(&q1_sv.datagram, maxs[i], q1_sv.protocol_flags);
    for (int i = 0; i < 3; i++) Q1_MSG_WriteCoord(&q1_sv.datagram, dir[i],  q1_sv.protocol_flags);
    SZ_WriteShort(&q1_sv.datagram, count);
    SZ_WriteByte(&q1_sv.datagram, color);
    SZ_WriteByte(&q1_sv.datagram, grav);
    Q1_MSG_WriteCoord(&q1_sv.datagram, jit, q1_sv.protocol_flags);
}

static void Q1_PF_te_weather_impl(int te_type)
{
    const float *mins = Q1_G_VECTOR(Q1_OFS_PARM0);
    const float *maxs = Q1_G_VECTOR(Q1_OFS_PARM1);
    const float *dir  = Q1_G_VECTOR(Q1_OFS_PARM2);
    int count = Q_clip((int)Q1_G_FLOAT(Q1_OFS_PARM3), 1, 1024);
    int color = (int)Q1_G_FLOAT(Q1_OFS_PARM4) & 0xff;
    if (q1_sv.protocol == Q1_PROTOCOL_NETQUAKE) return;
    SZ_WriteByte(&q1_sv.datagram, Q1_SVC_TEMP_ENTITY);
    SZ_WriteByte(&q1_sv.datagram, te_type);
    for (int i = 0; i < 3; i++) Q1_MSG_WriteCoord(&q1_sv.datagram, mins[i], q1_sv.protocol_flags);
    for (int i = 0; i < 3; i++) Q1_MSG_WriteCoord(&q1_sv.datagram, maxs[i], q1_sv.protocol_flags);
    for (int i = 0; i < 3; i++) Q1_MSG_WriteCoord(&q1_sv.datagram, dir[i],  q1_sv.protocol_flags);
    SZ_WriteShort(&q1_sv.datagram, count);
    SZ_WriteByte(&q1_sv.datagram, color);
}

static void Q1_PF_te_particlerain(void) { Q1_PF_te_weather_impl(Q1_TE_PARTICLERAIN); }
static void Q1_PF_te_particlesnow(void) { Q1_PF_te_weather_impl(Q1_TE_PARTICLESNOW); }

static void Q1_PF_te_spark(void)
{
    const float *org = Q1_G_VECTOR(Q1_OFS_PARM0);
    const float *vel = Q1_G_VECTOR(Q1_OFS_PARM1);
    int count = Q_clip((int)Q1_G_FLOAT(Q1_OFS_PARM2), 1, 255);
    if (q1_sv.protocol == Q1_PROTOCOL_NETQUAKE) {
        Q1_SV_StartParticle(org, vel, 226, count);
        return;
    }
    SZ_WriteByte(&q1_sv.datagram, Q1_SVC_TEMP_ENTITY);
    SZ_WriteByte(&q1_sv.datagram, Q1_TE_SPARK);
    for (int i = 0; i < 3; i++) Q1_MSG_WriteCoord(&q1_sv.datagram, org[i], q1_sv.protocol_flags);
    for (int i = 0; i < 3; i++) SZ_WriteByte(&q1_sv.datagram, Q_clip((int)vel[i], -128, 127) & 0xff);
    SZ_WriteByte(&q1_sv.datagram, count);
}

static void Q1_PF_te_simple_pos(int te_type)
{
    const float *org = Q1_G_VECTOR(Q1_OFS_PARM0);
    SZ_WriteByte(&q1_sv.datagram, Q1_SVC_TEMP_ENTITY);
    SZ_WriteByte(&q1_sv.datagram, te_type);
    for (int i = 0; i < 3; i++) Q1_MSG_WriteCoord(&q1_sv.datagram, org[i], q1_sv.protocol_flags);
}

static void Q1_PF_te_gunshotquad(void)    { Q1_PF_te_simple_pos(q1_sv.protocol == Q1_PROTOCOL_NETQUAKE ? Q1_TE_GUNSHOT : Q1_TE_GUNSHOTQUAD); }
static void Q1_PF_te_spikequad(void)      { Q1_PF_te_simple_pos(q1_sv.protocol == Q1_PROTOCOL_NETQUAKE ? Q1_TE_SPIKE : Q1_TE_SPIKEQUAD); }
static void Q1_PF_te_superspikequad(void) { Q1_PF_te_simple_pos(q1_sv.protocol == Q1_PROTOCOL_NETQUAKE ? Q1_TE_SUPERSPIKE : Q1_TE_SUPERSPIKEQUAD); }
static void Q1_PF_te_explosionquad(void)  { Q1_PF_te_simple_pos(q1_sv.protocol == Q1_PROTOCOL_NETQUAKE ? Q1_TE_EXPLOSION : Q1_TE_EXPLOSIONQUAD); }
static void Q1_PF_te_smallflash(void)     { if (q1_sv.protocol != Q1_PROTOCOL_NETQUAKE) Q1_PF_te_simple_pos(Q1_TE_SMALLFLASH); }
static void Q1_PF_te_gunshot(void)        { Q1_PF_te_simple_pos(Q1_TE_GUNSHOT); }
static void Q1_PF_te_spike(void)          { Q1_PF_te_simple_pos(Q1_TE_SPIKE); }
static void Q1_PF_te_superspike(void)     { Q1_PF_te_simple_pos(Q1_TE_SUPERSPIKE); }
static void Q1_PF_te_explosion(void)      { Q1_PF_te_simple_pos(Q1_TE_EXPLOSION); }
static void Q1_PF_te_tarexplosion(void)   { Q1_PF_te_simple_pos(Q1_TE_TAREXPLOSION); }
static void Q1_PF_te_wizspike(void)       { Q1_PF_te_simple_pos(Q1_TE_WIZSPIKE); }
static void Q1_PF_te_knightspike(void)    { Q1_PF_te_simple_pos(Q1_TE_KNIGHTSPIKE); }
static void Q1_PF_te_lavasplash(void)     { Q1_PF_te_simple_pos(Q1_TE_LAVASPLASH); }
static void Q1_PF_te_teleport(void)       { Q1_PF_te_simple_pos(Q1_TE_TELEPORT); }
static void Q1_PF_te_plasmaburn(void)     { if (q1_sv.protocol != Q1_PROTOCOL_NETQUAKE) Q1_PF_te_simple_pos(Q1_TE_PLASMABURN); }

static void Q1_PF_te_explosion2(void)
{
    const float *org = Q1_G_VECTOR(Q1_OFS_PARM0);
    int cstart = (int)Q1_G_FLOAT(Q1_OFS_PARM1) & 0xff;
    int clen   = (int)Q1_G_FLOAT(Q1_OFS_PARM2) & 0xff;
    SZ_WriteByte(&q1_sv.datagram, Q1_SVC_TEMP_ENTITY);
    SZ_WriteByte(&q1_sv.datagram, Q1_TE_EXPLOSION2);
    for (int i = 0; i < 3; i++) Q1_MSG_WriteCoord(&q1_sv.datagram, org[i], q1_sv.protocol_flags);
    SZ_WriteByte(&q1_sv.datagram, cstart);
    SZ_WriteByte(&q1_sv.datagram, clen);
}

static void Q1_PF_te_beam_impl(int te_type)
{
    int entnum = Q1_G_EDICTNUM(Q1_OFS_PARM0);
    const float *start = Q1_G_VECTOR(Q1_OFS_PARM1);
    const float *end   = Q1_G_VECTOR(Q1_OFS_PARM2);
    SZ_WriteByte(&q1_sv.datagram, Q1_SVC_TEMP_ENTITY);
    SZ_WriteByte(&q1_sv.datagram, te_type);
    SZ_WriteShort(&q1_sv.datagram, entnum);
    for (int i = 0; i < 3; i++) Q1_MSG_WriteCoord(&q1_sv.datagram, start[i], q1_sv.protocol_flags);
    for (int i = 0; i < 3; i++) Q1_MSG_WriteCoord(&q1_sv.datagram, end[i],   q1_sv.protocol_flags);
}

static void Q1_PF_te_lightning1(void) { Q1_PF_te_beam_impl(Q1_TE_LIGHTNING1); }
static void Q1_PF_te_lightning2(void) { Q1_PF_te_beam_impl(Q1_TE_LIGHTNING2); }
static void Q1_PF_te_lightning3(void) { Q1_PF_te_beam_impl(Q1_TE_LIGHTNING3); }
static void Q1_PF_te_beam(void)       { Q1_PF_te_beam_impl(Q1_TE_BEAM); }

static void Q1_PF_te_customflash(void)
{
    const float *org = Q1_G_VECTOR(Q1_OFS_PARM0);
    float radius = Q1_G_FLOAT(Q1_OFS_PARM1);
    float life   = Q1_G_FLOAT(Q1_OFS_PARM2);
    const float *rgb = Q1_G_VECTOR(Q1_OFS_PARM3);
    if (q1_sv.protocol == Q1_PROTOCOL_NETQUAKE) return;
    SZ_WriteByte(&q1_sv.datagram, Q1_SVC_TEMP_ENTITY);
    SZ_WriteByte(&q1_sv.datagram, Q1_TE_CUSTOMFLASH);
    for (int i = 0; i < 3; i++) Q1_MSG_WriteCoord(&q1_sv.datagram, org[i], q1_sv.protocol_flags);
    SZ_WriteByte(&q1_sv.datagram, Q_clip((int)(radius / 8.0f) - 1, 0, 255));
    SZ_WriteByte(&q1_sv.datagram, Q_clip((int)(life * 256.0f) - 1, 0, 255));
    for (int i = 0; i < 3; i++) SZ_WriteByte(&q1_sv.datagram, Q_clip((int)(rgb[i] * 255.0f), 0, 255));
}

static void Q1_PF_te_flamejet(void)
{
    const float *org = Q1_G_VECTOR(Q1_OFS_PARM0);
    const float *vel = Q1_G_VECTOR(Q1_OFS_PARM1);
    int count = Q_clip((int)Q1_G_FLOAT(Q1_OFS_PARM2), 1, 255);
    if (q1_sv.protocol == Q1_PROTOCOL_NETQUAKE) {
        Q1_SV_StartParticle(org, vel, 232, count);
        return;
    }
    SZ_WriteByte(&q1_sv.datagram, Q1_SVC_TEMP_ENTITY);
    SZ_WriteByte(&q1_sv.datagram, Q1_TE_FLAMEJET);
    for (int i = 0; i < 3; i++) Q1_MSG_WriteCoord(&q1_sv.datagram, org[i], q1_sv.protocol_flags);
    for (int i = 0; i < 3; i++) Q1_MSG_WriteCoord(&q1_sv.datagram, vel[i], q1_sv.protocol_flags);
    SZ_WriteByte(&q1_sv.datagram, count);
}

static void Q1_PF_vectorvectors(void)
{
    vec3_t fwd, right, up;
    VectorCopy(Q1_G_VECTOR(Q1_OFS_PARM0), fwd);
    VectorNormalize(fwd);
    if (fabsf(fwd[2]) > 0.99f) {
        VectorSet(up, 1.0f, 0.0f, 0.0f);
    } else {
        VectorSet(up, 0.0f, 0.0f, 1.0f);
    }
    CrossProduct(fwd, up, right);
    VectorNormalize(right);
    CrossProduct(right, fwd, up);
    VectorNormalize(up);
    VectorCopy(fwd,   q1_pr.global_struct->v_forward);
    VectorCopy(right, q1_pr.global_struct->v_right);
    VectorCopy(up,    q1_pr.global_struct->v_up);
}

/* =========================================================================
 * Console, Cvar, ClientCommand, Reflection, & Miscellaneous Builtins
 * ========================================================================= */

static void Q1_PF_checkcommand(void)
{
    const char *name = Q1_G_STRING(Q1_OFS_PARM0);
    if (!name || !name[0]) {
        Q1_G_FLOAT(Q1_OFS_RETURN) = 0.0f;
        return;
    }
    if (Cmd_Exists(name)) {
        Q1_G_FLOAT(Q1_OFS_RETURN) = 1.0f;
    } else if (Cvar_FindVar(name)) {
        Q1_G_FLOAT(Q1_OFS_RETURN) = 2.0f;
    } else if (Cmd_AliasCommand(name)) {
        Q1_G_FLOAT(Q1_OFS_RETURN) = 3.0f;
    } else {
        Q1_G_FLOAT(Q1_OFS_RETURN) = 0.0f;
    }
}

static void Q1_PF_clientcommand(void)
{
    int entnum = Q1_G_EDICTNUM(Q1_OFS_PARM0);
    const char *cmd = Q1_G_STRING(Q1_OFS_PARM1);
    if (entnum < 1 || entnum > q1_svs.maxclients || !cmd || !cmd[0]) {
        return;
    }
    q1_client_t *save_client = q1_host_client;
    q1_edict_t  *save_player = q1_sv_player;
    q1_host_client = &q1_svs.clients[entnum - 1];
    q1_sv_player   = q1_host_client->edict;
    Q1_SV_ExecuteClientStringCmdDefault(cmd);
    q1_host_client = save_client;
    q1_sv_player   = save_player;
}

static void Q1_PF_cvar_string(void)
{
    const char *name = Q1_G_STRING(Q1_OFS_PARM0);
    cvar_t *v = name ? Cvar_FindVar(name) : NULL;
    Q1_G_INT(Q1_OFS_RETURN) = Q1_PF_TempString(v ? v->string : "");
}

static void Q1_PF_cvar_defstring(void)
{
    const char *name = Q1_G_STRING(Q1_OFS_PARM0);
    cvar_t *v = name ? Cvar_FindVar(name) : NULL;
    Q1_G_INT(Q1_OFS_RETURN) = Q1_PF_TempString((v && v->default_string) ? v->default_string : "");
}

static void Q1_PF_cvar_type(void)
{
    const char *name = Q1_G_STRING(Q1_OFS_PARM0);
    cvar_t *v = name ? Cvar_FindVar(name) : NULL;
    if (!v) {
        Q1_G_FLOAT(Q1_OFS_RETURN) = 0.0f;
        return;
    }
    int flags = 1; /* CVAR_TYPEFLAG_EXISTS */
    if (v->flags & CVAR_ARCHIVE)  flags |= 2;
    if (v->flags & CVAR_ROM)      flags |= 8;
    Q1_G_FLOAT(Q1_OFS_RETURN) = (float)flags;
}

static void Q1_PF_pointsound(void)
{
    const float *org   = Q1_G_VECTOR(Q1_OFS_PARM0);
    const char *sample = Q1_G_STRING(Q1_OFS_PARM1);
    float vol          = Q1_G_FLOAT(Q1_OFS_PARM2);
    float atten        = Q1_G_FLOAT(Q1_OFS_PARM3);
    int sound_num = Q1_SV_SoundIndex(sample);
    if (sound_num <= 0) return;

    int vol_b = Q_clip((int)(vol * 255.0f), 0, 255);
    int att_b = Q_clip((int)(atten * 64.0f), 0, 255);
    int flags = 0;
    if (vol_b != 255) flags |= Q1_SND_VOLUME;
    if (att_b != 64)  flags |= Q1_SND_ATTENUATION;
    if (sound_num >= 256 && q1_sv.protocol != Q1_PROTOCOL_NETQUAKE) flags |= Q1_SND_LARGESOUND;

    SZ_WriteByte(&q1_sv.datagram, Q1_SVC_SOUND);
    SZ_WriteByte(&q1_sv.datagram, flags);
    if (flags & Q1_SND_VOLUME)      SZ_WriteByte(&q1_sv.datagram, vol_b);
    if (flags & Q1_SND_ATTENUATION) SZ_WriteByte(&q1_sv.datagram, att_b);
    SZ_WriteShort(&q1_sv.datagram, 0);
    if (flags & Q1_SND_LARGESOUND)  SZ_WriteShort(&q1_sv.datagram, sound_num);
    else                            SZ_WriteByte(&q1_sv.datagram, sound_num & 0xff);
    for (int i = 0; i < 3; i++) Q1_MSG_WriteCoord(&q1_sv.datagram, org[i], q1_sv.protocol_flags);
}

static void Q1_PF_WriteUnterminatedString(void)
{
    const char *s = Q1_G_STRING(Q1_OFS_PARM1);
    sizebuf_t *sb = Q1_WriteDest();
    if (s && s[0]) {
        SZ_Write(sb, s, strlen(s));
    }
}

static void Q1_PF_checkpvs(void)
{
    const float *viewpos = Q1_G_VECTOR(Q1_OFS_PARM0);
    q1_edict_t *ent = Q1_G_EDICT(Q1_OFS_PARM1);
    if (!q1_sv.worldmodel || !q1_sv.worldmodel->nodes || !ent || ent->free) {
        Q1_G_FLOAT(Q1_OFS_RETURN) = 0.0f;
        return;
    }
    const mleaf_t *leaf = BSP_PointLeaf(q1_sv.worldmodel->nodes, viewpos);
    if (!leaf || leaf->cluster < 0) {
        Q1_G_FLOAT(Q1_OFS_RETURN) = 1.0f;
        return;
    }
    visrow_t pvs_buf;
    const byte *pvs = BSP_GetPvs(q1_sv.worldmodel, leaf->cluster);
    if (!pvs && q1_sv.worldmodel->vis) {
        BSP_ClusterVis(q1_sv.worldmodel, &pvs_buf, leaf->cluster, DVIS_PVS);
        pvs = pvs_buf.b;
    }
    if (!pvs || ent->num_leafs <= 0) {
        Q1_G_FLOAT(Q1_OFS_RETURN) = 1.0f;
        return;
    }
    for (int i = 0; i < ent->num_leafs; i++) {
        if (Q_IsBitSet(pvs, ent->leafnums[i])) {
            Q1_G_FLOAT(Q1_OFS_RETURN) = 1.0f;
            return;
        }
    }
    Q1_G_FLOAT(Q1_OFS_RETURN) = 0.0f;
}

static void Q1_PF_crc16(void)
{
    bool caseinsensitive = Q1_G_FLOAT(Q1_OFS_PARM0) != 0.0f;
    const char *s = Q1_G_STRING(Q1_OFS_PARM1);
    if (!caseinsensitive) {
        Q1_G_FLOAT(Q1_OFS_RETURN) = (float)CRC_Block((const byte *)s, strlen(s));
        return;
    }
    char buf[Q1_TEMP_STRING_LEN];
    size_t i = 0;
    for (; s[i] && i + 1 < sizeof(buf); i++) buf[i] = (char)tolower((unsigned char)s[i]);
    buf[i] = '\0';
    Q1_G_FLOAT(Q1_OFS_RETURN) = (float)CRC_Block((const byte *)buf, i);
}

static void Q1_PF_numentityfields(void)
{
    Q1_G_FLOAT(Q1_OFS_RETURN) = q1_pr.progs ? (float)q1_pr.progs->numfielddefs : 0.0f;
}

static void Q1_PF_entityfieldname(void)
{
    int idx = (int)Q1_G_FLOAT(Q1_OFS_PARM0);
    if (!q1_pr.progs || idx < 0 || idx >= q1_pr.progs->numfielddefs) {
        Q1_G_INT(Q1_OFS_RETURN) = 0;
        return;
    }
    Q1_G_INT(Q1_OFS_RETURN) = q1_pr.fielddefs[idx].s_name;
}

static void Q1_PF_entityfieldtype(void)
{
    int idx = (int)Q1_G_FLOAT(Q1_OFS_PARM0);
    if (!q1_pr.progs || idx < 0 || idx >= q1_pr.progs->numfielddefs) {
        Q1_G_FLOAT(Q1_OFS_RETURN) = -1.0f;
        return;
    }
    Q1_G_FLOAT(Q1_OFS_RETURN) = (float)(q1_pr.fielddefs[idx].type & ~Q1_DEF_SAVEGLOBAL);
}

static void Q1_PF_getentityfieldstring(void)
{
    int idx = (int)Q1_G_FLOAT(Q1_OFS_PARM0);
    q1_edict_t *ent = Q1_G_EDICT(Q1_OFS_PARM1);
    if (!q1_pr.progs || !ent || idx < 0 || idx >= q1_pr.progs->numfielddefs) {
        Q1_G_INT(Q1_OFS_RETURN) = 0;
        return;
    }
    const q1_ddef32_t *d = &q1_pr.fielddefs[idx];
    const q1_eval_t *v = Q1_GetEdictFieldValue(ent, (int)d->ofs);
    if (!v) {
        Q1_G_INT(Q1_OFS_RETURN) = 0;
        return;
    }
    int type = (int)(d->type & ~Q1_DEF_SAVEGLOBAL);
    char buf[256];
    switch (type) {
    case Q1_EV_STRING:
        Q1_G_INT(Q1_OFS_RETURN) = Q1_PF_TempString(Q1_PR_GetString(v->string));
        return;
    case Q1_EV_FLOAT:
        Q_snprintf(buf, sizeof(buf), "%.9g", v->_float);
        break;
    case Q1_EV_INTEGER:
        Q_snprintf(buf, sizeof(buf), "%d", v->_int);
        break;
    case Q1_EV_VECTOR:
        Q_snprintf(buf, sizeof(buf), "%.9g %.9g %.9g", v->vector[0], v->vector[1], v->vector[2]);
        break;
    case Q1_EV_ENTITY:
        Q_snprintf(buf, sizeof(buf), "%d", Q1_NUM_FOR_EDICT(Q1_PROG_TO_EDICT(v->edict)));
        break;
    case Q1_EV_FUNCTION:
        if (v->function >= 0 && v->function < q1_pr.progs->numfunctions) {
            Q_strlcpy(buf, Q1_PR_GetString(q1_pr.functions[v->function].s_name), sizeof(buf));
        } else {
            buf[0] = '\0';
        }
        break;
    default:
        buf[0] = '\0';
        break;
    }
    Q1_G_INT(Q1_OFS_RETURN) = Q1_PF_TempString(buf);
}

static void Q1_PF_putentityfieldstring(void)
{
    int idx = (int)Q1_G_FLOAT(Q1_OFS_PARM0);
    q1_edict_t *ent = Q1_G_EDICT(Q1_OFS_PARM1);
    const char *val = Q1_G_STRING(Q1_OFS_PARM2);
    if (!q1_pr.progs || !ent || idx < 0 || idx >= q1_pr.progs->numfielddefs) {
        Q1_G_FLOAT(Q1_OFS_RETURN) = 0.0f;
        return;
    }
    Q1_G_FLOAT(Q1_OFS_RETURN) = Q1_ED_ParseEpair(&ent->v, &q1_pr.fielddefs[idx], val) ? 1.0f : 0.0f;
}

static void Q1_PF_addstat(void)
{
    int statnum = (int)Q1_G_FLOAT(Q1_OFS_PARM0);
    int type    = (int)Q1_G_FLOAT(Q1_OFS_PARM1);
    int fld     = Q1_G_INT(Q1_OFS_PARM2);

    if (statnum < 32 || statnum >= Q1_MAX_CL_STATS) {
        return;
    }
    if (!q1_pr.progs || fld < 0 || fld >= q1_pr.progs->entityfields) {
        q1_sv.custom_stats[statnum].type = 0;
        q1_sv.custom_stats[statnum].field_ofs = 0;
        return;
    }
    q1_sv.custom_stats[statnum].type = (uint8_t)type;
    q1_sv.custom_stats[statnum].field_ofs = fld;
}

static void Q1_PF_setmodelindex(void)
{
    q1_edict_t *e = Q1_G_EDICT(Q1_OFS_PARM0);
    int idx = (int)Q1_G_FLOAT(Q1_OFS_PARM1);
    if (!e) return;
    if (idx <= 0 || idx >= Q1_MAX_MODELS || !q1_sv.model_precache[idx][0]) {
        e->v.modelindex = 0.0f;
        e->v.model = 0;
        Q1_SetMinMaxSize(e, vec3_origin, vec3_origin);
        return;
    }
    const char *m = q1_sv.model_precache[idx];
    e->v.model = Q1_PR_SetEngineString(m);
    e->v.modelindex = (float)idx;
    if (m[0] == '*' && q1_sv.worldmodel && q1_sv.worldmodel->q1_data) {
        int sub = atoi(m + 1);
        if (sub >= 0 && sub < q1_sv.worldmodel->q1_data->num_submodels) {
            const q1_submodel_t *sm = &q1_sv.worldmodel->q1_data->submodels[sub];
            Q1_SetMinMaxSize(e, sm->mins, sm->maxs);
            return;
        }
    } else if (q1_sv.models[idx] && q1_sv.models[idx]->q1_data &&
               q1_sv.models[idx]->q1_data->num_submodels > 0) {
        const q1_submodel_t *sm = &q1_sv.models[idx]->q1_data->submodels[0];
        Q1_SetMinMaxSize(e, sm->mins, sm->maxs);
        return;
    }
    if (q1_pr.is_hexen2 && idx > 0) {
        vec3_t h2_min = { -10.0f, -10.0f, -10.0f };
        vec3_t h2_max = {  10.0f,  10.0f,  10.0f };
        Q1_SetMinMaxSize(e, h2_min, h2_max);
        return;
    }

    Q1_SetMinMaxSize(e, vec3_origin, vec3_origin);
}

static void Q1_PF_modelnameforindex(void)
{
    int idx = (int)Q1_G_FLOAT(Q1_OFS_PARM0);
    if (idx <= 0 || idx >= Q1_MAX_MODELS || !q1_sv.model_precache[idx][0]) {
        Q1_G_INT(Q1_OFS_RETURN) = 0;
        return;
    }
    Q1_G_INT(Q1_OFS_RETURN) = Q1_PF_TempString(q1_sv.model_precache[idx]);
}

static void Q1_PF_setcolor(void)
{
    int entnum = Q1_G_EDICTNUM(Q1_OFS_PARM0);
    int col = (int)Q1_G_FLOAT(Q1_OFS_PARM1) & 0xff;
    if (entnum < 1 || entnum > q1_svs.maxclients) return;
    q1_client_t *cl = &q1_svs.clients[entnum - 1];
    cl->colors = col;
    if (cl->edict) {
        cl->edict->v.team = (float)((col & 15) + 1);
    }
    SZ_WriteByte(&q1_sv.reliable_datagram, Q1_SVC_UPDATECOLORS);
    SZ_WriteByte(&q1_sv.reliable_datagram, entnum - 1);
    SZ_WriteByte(&q1_sv.reliable_datagram, col);
}

static void Q1_PF_dropclient(void)
{
    int entnum = Q1_G_EDICTNUM(Q1_OFS_PARM0);
    if (entnum < 1 || entnum > q1_svs.maxclients) return;
    q1_client_t *save = q1_host_client;
    q1_host_client = &q1_svs.clients[entnum - 1];
    if (q1_host_client->active) {
        Q1_SV_DropClient(false);
    }
    q1_host_client = save;
}

static void Q1_PF_clienttype(void)
{
    int entnum = Q1_G_EDICTNUM(Q1_OFS_PARM0);
    if (entnum < 1 || entnum > q1_svs.maxclients) {
        Q1_G_FLOAT(Q1_OFS_RETURN) = 3.0f; /* CLIENTTYPE_NOTACLIENT */
        return;
    }
    q1_client_t *cl = &q1_svs.clients[entnum - 1];
    Q1_G_FLOAT(Q1_OFS_RETURN) = cl->active ? 1.0f : 0.0f; /* REAL or DISCONNECTED */
}

static void Q1_PF_gettime(void)
{
    Q1_G_FLOAT(Q1_OFS_RETURN) = (float)Sys_Milliseconds() * 0.001f;
}

static void Q1_PF_whichpack(void)
{
    const char *fn = Q1_G_STRING(Q1_OFS_PARM0);
    Q1_G_INT(Q1_OFS_RETURN) = (fn && FS_FileExists(fn)) ? Q1_PF_TempString(fn) : 0;
}

static void Q1_PF_setpause(void)
{
    bool p = Q1_G_FLOAT(Q1_OFS_PARM0) != 0.0f;
    q1_sv.paused = p;
    SZ_WriteByte(&q1_sv.reliable_datagram, Q1_SVC_SETPAUSE);
    SZ_WriteByte(&q1_sv.reliable_datagram, p ? 1 : 0);
}

static void Q1_PF_isfunction(void)
{
    const char *name = Q1_G_STRING(Q1_OFS_PARM0);
    Q1_G_FLOAT(Q1_OFS_RETURN) = (name && Q1_ED_FindFunction(name)) ? 1.0f : 0.0f;
}

static void Q1_PF_callfunction(void)
{
    int n = q1_pr.argc;
    if (n < 1) return;
    const char *name = Q1_G_STRING(Q1_OFS_PARM0 + (n - 1) * 3);
    q1_dfunction_t *fn = name ? Q1_ED_FindFunction(name) : NULL;
    if (!fn) return;
    Q1_PR_ExecuteProgram((q1_func_t)(fn - q1_pr.functions));
}

/* =========================================================================
 * Extension Registry (#99 checkextension) — strictly truthful!
 *   Every advertised extension below is fully implemented & unit-tested.
 * ========================================================================= */

static const char *const q1_supported_extensions[] = {
    "DP_CON_ALIASPARAMETERS",
    "DP_CON_SET",
    "DP_EF_ADDITIVE",
    "DP_EF_BLUE",
    "DP_EF_FULLBRIGHT",
    "DP_EF_NODEPTHTEST",
    "DP_EF_NODRAW",
    "DP_EF_NOSHADOW",
    "DP_EF_RED",
    "DP_ENT_ALPHA",
    "DP_ENT_COLORMOD",
    "DP_ENT_GLOW",
    "DP_ENT_SCALE",
    "DP_GFX_FOG",
    "DP_QC_ASINACOSATANATAN2TAN",
    "DP_QC_CHANGEPITCH",
    "DP_QC_COPYENTITY",
    "DP_QC_CRC16",
    "DP_QC_CVAR_DEFSTRING",
    "DP_QC_CVAR_STRING",
    "DP_QC_CVAR_TYPE",
    "DP_QC_EDICT_NUM",
    "DP_QC_ENTITYDATA",
    "DP_QC_FINDCHAIN",
    "DP_QC_FINDCHAINFLAGS",
    "DP_QC_FINDCHAINFLOAT",
    "DP_QC_FINDFLAGS",
    "DP_QC_FINDFLOAT",
    "DP_QC_GETSURFACE",
    "DP_QC_GETSURFACEPOINTATTRIBUTE",
    "DP_QC_GETSURFACETRIANGLE",
    "DP_QC_MINMAXBOUND",
    "DP_QC_RANDOMVEC",
    "DP_QC_SINCOSSQRTPOW",
    "DP_QC_SPRINTF",
    "DP_QC_STRING_CASE_FUNCTIONS",
    "DP_QC_STRINGCOLORFUNCTIONS",
    "DP_QC_STRING_FUNCTIONS",
    "DP_QC_TOKENIZEBYSEPARATOR",
    "DP_QC_TOKENIZE_CONSOLE",
    "DP_QC_TRACEBOX",
    "DP_QC_TRACETOSS",
    "DP_QC_VECTOANGLES_WITH_ROLL",
    "DP_QC_VECTORVECTORS",
    "DP_QC_WHICHPACK",
    "DP_REGISTERCVAR",
    "DP_SV_CLIENTSTAT",
    "DP_SV_POINTPARTICLES",
    "DP_SV_ROTATINGBMODEL",
    "DP_TE_BLOOD",
    "DP_TE_BLOODSHOWER",
    "DP_TE_CUSTOMFLASH",
    "DP_TE_EXPLOSIONRGB",
    "DP_TE_FLAMEJET",
    "DP_TE_PARTICLECUBE",
    "DP_TE_PARTICLERAIN",
    "DP_TE_PARTICLESNOW",
    "DP_TE_PLASMABURN",
    "DP_TE_QUADEFFECTS1",
    "DP_TE_SMALLFLASH",
    "DP_TE_SPARK",
    "DP_TE_STANDARDEFFECTBUILTINS",
    "EXT_BITSHIFT",
    "EXT_CSQC",
    "FRIK_FILE",
    "FTE_PART_NAMESPACE_EFFECTINFO",
    "FTE_QC_CHECKCOMMAND",
    "FTE_QC_CHECKPVS",
    "FTE_STRINGS",
    "FTE_SV_POINTPARTICLES",
    "KRIMZON_SV_PARSECLIENTCOMMAND",
    "PR_EXT_QC_32BIT",
    "QUAKE_EX",
    NULL
};

bool Q1_PR_HasExtension(const char *ext)
{
    if (!ext || !ext[0]) {
        return false;
    }
    for (int i = 0; q1_supported_extensions[i]; i++) {
        if (!Q_stricmp(ext, q1_supported_extensions[i])) {
            return true;
        }
    }
    return false;
}

static void Q1_PF_checkextension(void)
{
    const char *ext = Q1_G_STRING(Q1_OFS_PARM0);
    Q1_G_FLOAT(Q1_OFS_RETURN) = Q1_PR_HasExtension(ext) ? 1.0f : 0.0f;
}

q1_builtin_t q1_pr_builtins[640] = {
    [0]   = Q1_PF_Fixme,
    [1]   = Q1_PF_makevectors,
    [2]   = Q1_PF_setorigin,
    [3]   = Q1_PF_setmodel,
    [4]   = Q1_PF_setsize,
    [5]   = Q1_PF_Fixme,
    [6]   = Q1_PF_break,
    [7]   = Q1_PF_random,
    [8]   = Q1_PF_sound,
    [9]   = Q1_PF_normalize,
    [10]  = Q1_PF_error,
    [11]  = Q1_PF_objerror,
    [12]  = Q1_PF_vlen,
    [13]  = Q1_PF_vectoyaw,
    [14]  = Q1_PF_Spawn,
    [15]  = Q1_PF_Remove,
    [16]  = Q1_PF_traceline,
    [17]  = Q1_PF_checkclient,
    [18]  = Q1_PF_Find,
    [19]  = Q1_PF_precache_sound,
    [20]  = Q1_PF_precache_model,
    [21]  = Q1_PF_stuffcmd,
    [22]  = Q1_PF_findradius,
    [23]  = Q1_PF_bprint,
    [24]  = Q1_PF_sprint,
    [25]  = Q1_PF_dprint,
    [26]  = Q1_PF_ftos,
    [27]  = Q1_PF_vtos,
    [28]  = Q1_PF_coredump,
    [29]  = Q1_PF_traceon,
    [30]  = Q1_PF_traceoff,
    [31]  = Q1_PF_eprint,
    [32]  = Q1_PF_walkmove,
    [33]  = Q1_PF_Fixme,
    [34]  = Q1_PF_droptofloor,
    [35]  = Q1_PF_lightstyle,
    [36]  = Q1_PF_rint,
    [37]  = Q1_PF_floor,
    [38]  = Q1_PF_ceil,
    [39]  = Q1_PF_Fixme,
    [40]  = Q1_PF_checkbottom,
    [41]  = Q1_PF_pointcontents,
    [42]  = Q1_PF_Fixme,
    [43]  = Q1_PF_fabs,
    [44]  = Q1_PF_aim,
    [45]  = Q1_PF_cvar,
    [46]  = Q1_PF_localcmd,
    [47]  = Q1_PF_nextent,
    [48]  = Q1_PF_particle,
    [49]  = Q1_PF_changeyaw,
    [50]  = Q1_PF_Fixme,
    [51]  = Q1_PF_vectoangles,
    [52]  = Q1_PF_WriteByte,
    [53]  = Q1_PF_WriteChar,
    [54]  = Q1_PF_WriteShort,
    [55]  = Q1_PF_WriteLong,
    [56]  = Q1_PF_WriteCoord,
    [57]  = Q1_PF_WriteAngle,
    [58]  = Q1_PF_WriteString,
    [59]  = Q1_PF_WriteEntity,
    [60]  = Q1_PF_sin,
    [61]  = Q1_PF_cos,
    [62]  = Q1_PF_sqrt,
    [63]  = Q1_PF_changepitch,
    [64]  = Q1_PF_tracetoss,
    [65]  = Q1_PF_Fixme,
    [66]  = Q1_PF_Fixme,
    [67]  = Q1_SV_MoveToGoal,
    [68]  = Q1_PF_precache_file,
    [69]  = Q1_PF_makestatic,
    [70]  = Q1_PF_changelevel,
    [71]  = Q1_PF_Fixme,
    [72]  = Q1_PF_cvar_set,
    [73]  = Q1_PF_centerprint,
    [74]  = Q1_PF_ambientsound,
    [75]  = Q1_PF_precache_model,
    [76]  = Q1_PF_precache_sound,
    [77]  = Q1_PF_precache_file,
    [78]  = Q1_PF_setspawnparms,
    [81]  = Q1_PF_stof,
    [90]  = Q1_PF_tracebox,
    [91]  = Q1_PF_randomvec,
    [93]  = Q1_PF_registercvar,
    [94]  = Q1_PF_min,
    [95]  = Q1_PF_max,
    [96]  = Q1_PF_bound,
    [97]  = Q1_PF_pow,
    [98]  = Q1_PF_findfloat,
    [99]  = Q1_PF_checkextension,
    [110] = Q1_PF_fopen,
    [111] = Q1_PF_fclose,
    [112] = Q1_PF_fgets,
    [113] = Q1_PF_fputs,
    [114] = Q1_PF_strlen,
    [115] = Q1_PF_strcat,
    [116] = Q1_PF_substring,
    [117] = Q1_PF_stov,
    [118] = Q1_PF_strzone,
    [119] = Q1_PF_strunzone,
    [218] = Q1_PF_bitshift,
    [221] = Q1_PF_strstrofs,
    [222] = Q1_PF_str2chr,
    [223] = Q1_PF_chr2str,
    [224] = Q1_PF_strconv,
    [225] = Q1_PF_strpad,
    [226] = Q1_PF_infoadd,
    [227] = Q1_PF_infoget,
    [228] = Q1_PF_strncmp,
    [229] = Q1_PF_strcasecmp,
    [230] = Q1_PF_strncasecmp,
    [232] = Q1_PF_addstat,
    [240] = Q1_PF_checkpvs,
    [294] = Q1_PF_checkcommand,
    [333] = Q1_PF_setmodelindex,
    [334] = Q1_PF_modelnameforindex,
    [335] = Q1_PF_particleeffectnum,
    [336] = Q1_PF_trailparticles,
    [337] = Q1_PF_pointparticles,
    [353] = Q1_PF_wasfreed,
    [400] = Q1_PF_copyentity,
    [401] = Q1_PF_setcolor,
    [402] = Q1_PF_findchain,
    [403] = Q1_PF_findchainfloat,
    [405] = Q1_PF_te_blood,
    [406] = Q1_PF_te_bloodshower,
    [407] = Q1_PF_te_explosionrgb,
    [408] = Q1_PF_te_particlecube,
    [409] = Q1_PF_te_particlerain,
    [410] = Q1_PF_te_particlesnow,
    [411] = Q1_PF_te_spark,
    [412] = Q1_PF_te_gunshotquad,
    [413] = Q1_PF_te_spikequad,
    [414] = Q1_PF_te_superspikequad,
    [415] = Q1_PF_te_explosionquad,
    [416] = Q1_PF_te_smallflash,
    [417] = Q1_PF_te_customflash,
    [418] = Q1_PF_te_gunshot,
    [419] = Q1_PF_te_spike,
    [420] = Q1_PF_te_superspike,
    [421] = Q1_PF_te_explosion,
    [422] = Q1_PF_te_tarexplosion,
    [423] = Q1_PF_te_wizspike,
    [424] = Q1_PF_te_knightspike,
    [425] = Q1_PF_te_lavasplash,
    [426] = Q1_PF_te_teleport,
    [427] = Q1_PF_te_explosion2,
    [428] = Q1_PF_te_lightning1,
    [429] = Q1_PF_te_lightning2,
    [430] = Q1_PF_te_lightning3,
    [431] = Q1_PF_te_beam,
    [432] = Q1_PF_vectorvectors,
    [433] = Q1_PF_te_plasmaburn,
    [434] = Q1_PF_getsurfacenumpoints,
    [435] = Q1_PF_getsurfacepoint,
    [436] = Q1_PF_getsurfacenormal,
    [437] = Q1_PF_getsurfacetexture,
    [438] = Q1_PF_getsurfacenearpoint,
    [439] = Q1_PF_getsurfaceclippedpoint,
    [440] = Q1_PF_clientcommand,
    [441] = Q1_PF_tokenize,
    [442] = Q1_PF_argv,
    [448] = Q1_PF_cvar_string,
    [449] = Q1_PF_findflags,
    [450] = Q1_PF_findchainflags,
    [453] = Q1_PF_dropclient,
    [455] = Q1_PF_clienttype,
    [456] = Q1_PF_WriteUnterminatedString,
    [457] = Q1_PF_te_flamejet,
    [459] = Q1_PF_edict_num,
    [471] = Q1_PF_asin,
    [472] = Q1_PF_acos,
    [473] = Q1_PF_atan,
    [474] = Q1_PF_atan2,
    [475] = Q1_PF_tan,
    [476] = Q1_PF_strlennocol,
    [477] = Q1_PF_strdecolorize,
    [479] = Q1_PF_tokenizebyseparator,
    [480] = Q1_PF_strtolower,
    [481] = Q1_PF_strtoupper,
    [482] = Q1_PF_cvar_defstring,
    [483] = Q1_PF_pointsound,
    [484] = Q1_PF_strreplace,
    [485] = Q1_PF_strireplace,
    [486] = Q1_PF_getsurfacepointattribute,
    [494] = Q1_PF_crc16,
    [495] = Q1_PF_cvar_type,
    [496] = Q1_PF_numentityfields,
    [497] = Q1_PF_entityfieldname,
    [498] = Q1_PF_entityfieldtype,
    [499] = Q1_PF_getentityfieldstring,
    [500] = Q1_PF_putentityfieldstring,
    [503] = Q1_PF_whichpack,
    [512] = Q1_PF_num_for_edict,
    [514] = Q1_PF_tokenize_console,
    [515] = Q1_PF_argv_start_index,
    [516] = Q1_PF_argv_end_index,
    [519] = Q1_PF_gettime,
    [531] = Q1_PF_setpause,
    [532] = Q1_PF_log,
    [605] = Q1_PF_callfunction,
    [607] = Q1_PF_isfunction,
    [627] = Q1_PF_sprintf,
    [628] = Q1_PF_getsurfacenumtriangles,
    [629] = Q1_PF_getsurfacetriangle,
};

const int q1_pr_numbuiltins = (int)q_countof(q1_pr_builtins);

q1_builtin_t Q1_PR_GetCoreBuiltin(int num)
{
    if (num < 0 || num >= q1_pr_numbuiltins) {
        return NULL;
    }
    return q1_pr_builtins[num];
}

void Q1_PR_SetTraceGlobals(const q1_trace_t *tr)
{
    if (!tr || !q1_pr.global_struct) return;
    q1_pr.global_struct->trace_allsolid = tr->allsolid ? 1.0f : 0.0f;
    q1_pr.global_struct->trace_startsolid = tr->startsolid ? 1.0f : 0.0f;
    q1_pr.global_struct->trace_fraction = tr->fraction;
    q1_pr.global_struct->trace_inwater = tr->inwater ? 1.0f : 0.0f;
    q1_pr.global_struct->trace_inopen = tr->inopen ? 1.0f : 0.0f;
    VectorCopy(tr->endpos, q1_pr.global_struct->trace_endpos);
    VectorCopy(tr->plane.normal, q1_pr.global_struct->trace_plane_normal);
    q1_pr.global_struct->trace_plane_dist = tr->plane.dist;
    q1_pr.global_struct->trace_ent = tr->ent ? Q1_EDICT_TO_PROG(tr->ent)
                                             : Q1_EDICT_TO_PROG(Q1_EDICT_NUM(0));
}
