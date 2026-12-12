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
#include "q1/q1_server.h"
#include "q1/q1_world.h"
#include "q1/q1_net.h"
#include "common/cmd.h"
#include "common/common.h"
#include "common/cvar.h"
#include "common/files.h"
#include "common/math.h"
#include "common/sizebuf.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static char *Q1_PF_VarString(int first)
{
    static char out[4096];
    out[0] = '\0';
    for (int i = first; i < q1_pr.argc; i++) {
        Q_strlcat(out, Q1_G_STRING(Q1_OFS_PARM0 + i * 3), sizeof(out));
    }
    return out;
}

static q1_string_t Q1_PF_TempString(const char *s)
{
    char *slot = q1_pr.temp_strings[q1_pr.temp_string_idx & 15];
    q1_pr.temp_string_idx++;
    Q_strlcpy(slot, s ? s : "", 128);
    return Q1_PR_SetEngineString(slot);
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
    const float *v = Q1_G_VECTOR(Q1_OFS_PARM0);
    float yaw, pitch;

    if (v[1] == 0.0f && v[0] == 0.0f) {
        yaw = 0.0f;
        pitch = (v[2] > 0.0f) ? 90.0f : 270.0f;
    } else {
        yaw = (float)(int)(atan2f(v[1], v[0]) * 180.0f / M_PIf);
        if (yaw < 0.0f) yaw += 360.0f;
        float forward = sqrtf(v[0] * v[0] + v[1] * v[1]);
        pitch = (float)(int)(atan2f(v[2], forward) * 180.0f / M_PIf);
        if (pitch < 0.0f) pitch += 360.0f;
    }

    Q1_G_FLOAT(Q1_OFS_RETURN + 0) = pitch;
    Q1_G_FLOAT(Q1_OFS_RETURN + 1) = yaw;
    Q1_G_FLOAT(Q1_OFS_RETURN + 2) = 0.0f;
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
    bool large = (soundnum > 255) && (q1_sv.protocol != Q1_PROTOCOL_NETQUAKE);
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
    if (ent->free || ent->v.health <= 0) {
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

    for (int i = 1; i < q1_sv.num_edicts; i++) {
        q1_edict_t *ent = Q1_EDICT_NUM(i);
        if (ent->free) continue;
        if (ent->v.solid == Q1_SOLID_NOT) continue;
        vec3_t eorg;
        for (int j = 0; j < 3; j++) {
            eorg[j] = org[j] - (ent->v.origin[j] + (ent->v.mins[j] + ent->v.maxs[j]) * 0.5f);
        }
        if (VectorLength(eorg) > rad) continue;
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
    const char *s = Q1_G_STRING(Q1_OFS_PARM2);
    if (!s) {
        Q1_PR_RunError("PF_Find: bad search string");
    }

    for (e++; e < q1_sv.num_edicts; e++) {
        q1_edict_t *ed = Q1_EDICT_NUM(e);
        if (ed->free) continue;
        q1_eval_t *val = Q1_GetEdictFieldValue(ed, f);
        if (!val) continue;
        const char *t = Q1_PR_GetString(val->string);
        if (!t) continue;
        if (!strcmp(t, s)) {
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

static sizebuf_t *Q1_WriteDest(void)
{
    int dest = (int)Q1_G_FLOAT(Q1_OFS_PARM0);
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

static void Q1_PF_sin(void)  { Q1_G_FLOAT(Q1_OFS_RETURN) = sinf(Q1_G_FLOAT(Q1_OFS_PARM0)); }
static void Q1_PF_cos(void)  { Q1_G_FLOAT(Q1_OFS_RETURN) = cosf(Q1_G_FLOAT(Q1_OFS_PARM0)); }
static void Q1_PF_sqrt(void) { float v = Q1_G_FLOAT(Q1_OFS_PARM0); Q1_G_FLOAT(Q1_OFS_RETURN) = v > 0.0f ? sqrtf(v) : 0.0f; }

static void Q1_PF_checkextension(void)
{
    const char *ext = Q1_G_STRING(Q1_OFS_PARM0);
    if (ext && (!Q_stricmp(ext, "DP_ENT_ALPHA") ||
                !Q_stricmp(ext, "DP_ENT_SCALE") ||
                !Q_stricmp(ext, "QUAKE_EX"))) {
        Q1_G_FLOAT(Q1_OFS_RETURN) = 1.0f;
        return;
    }
    Q1_G_FLOAT(Q1_OFS_RETURN) = 0.0f;
}

q1_builtin_t q1_pr_builtins[] = {
    Q1_PF_Fixme,            // #0
    Q1_PF_makevectors,      // #1
    Q1_PF_setorigin,        // #2
    Q1_PF_setmodel,         // #3
    Q1_PF_setsize,          // #4
    Q1_PF_Fixme,            // #5
    Q1_PF_break,            // #6
    Q1_PF_random,           // #7
    Q1_PF_sound,            // #8
    Q1_PF_normalize,        // #9
    Q1_PF_error,            // #10
    Q1_PF_objerror,         // #11
    Q1_PF_vlen,             // #12
    Q1_PF_vectoyaw,         // #13
    Q1_PF_Spawn,            // #14
    Q1_PF_Remove,           // #15
    Q1_PF_traceline,        // #16
    Q1_PF_checkclient,      // #17
    Q1_PF_Find,             // #18
    Q1_PF_precache_sound,   // #19
    Q1_PF_precache_model,   // #20
    Q1_PF_stuffcmd,         // #21
    Q1_PF_findradius,       // #22
    Q1_PF_bprint,           // #23
    Q1_PF_sprint,           // #24
    Q1_PF_dprint,           // #25
    Q1_PF_ftos,             // #26
    Q1_PF_vtos,             // #27
    Q1_PF_coredump,         // #28
    Q1_PF_traceon,          // #29
    Q1_PF_traceoff,         // #30
    Q1_PF_eprint,           // #31
    Q1_PF_walkmove,         // #32
    Q1_PF_Fixme,            // #33
    Q1_PF_droptofloor,      // #34
    Q1_PF_lightstyle,       // #35
    Q1_PF_rint,             // #36
    Q1_PF_floor,            // #37
    Q1_PF_ceil,             // #38
    Q1_PF_Fixme,            // #39
    Q1_PF_checkbottom,      // #40
    Q1_PF_pointcontents,    // #41
    Q1_PF_Fixme,            // #42
    Q1_PF_fabs,             // #43
    Q1_PF_aim,              // #44
    Q1_PF_cvar,             // #45
    Q1_PF_localcmd,         // #46
    Q1_PF_nextent,          // #47
    Q1_PF_particle,         // #48
    Q1_PF_changeyaw,        // #49
    Q1_PF_Fixme,            // #50
    Q1_PF_vectoangles,      // #51
    Q1_PF_WriteByte,        // #52
    Q1_PF_WriteChar,        // #53
    Q1_PF_WriteShort,       // #54
    Q1_PF_WriteLong,        // #55
    Q1_PF_WriteCoord,       // #56
    Q1_PF_WriteAngle,       // #57
    Q1_PF_WriteString,      // #58
    Q1_PF_WriteEntity,      // #59
    Q1_PF_sin,              // #60
    Q1_PF_cos,              // #61
    Q1_PF_sqrt,             // #62
    Q1_PF_Fixme,            // #63
    Q1_PF_Fixme,            // #64
    Q1_PF_Fixme,            // #65
    Q1_PF_Fixme,            // #66
    Q1_SV_MoveToGoal,       // #67
    Q1_PF_precache_file,    // #68
    Q1_PF_makestatic,       // #69
    Q1_PF_changelevel,      // #70
    Q1_PF_Fixme,            // #71
    Q1_PF_cvar_set,         // #72
    Q1_PF_centerprint,      // #73
    Q1_PF_ambientsound,     // #74
    Q1_PF_precache_model,   // #75 (precache_model2)
    Q1_PF_precache_sound,   // #76 (precache_sound2)
    Q1_PF_precache_file,    // #77 (precache_file2)
    Q1_PF_setspawnparms,    // #78
    Q1_PF_Fixme, Q1_PF_Fixme, Q1_PF_Fixme, Q1_PF_Fixme, Q1_PF_Fixme, // 79-83
    Q1_PF_Fixme, Q1_PF_Fixme, Q1_PF_Fixme, Q1_PF_Fixme, Q1_PF_Fixme, // 84-88
    Q1_PF_Fixme, Q1_PF_Fixme, Q1_PF_Fixme, Q1_PF_Fixme, Q1_PF_Fixme, // 89-93
    Q1_PF_Fixme, Q1_PF_Fixme, Q1_PF_Fixme, Q1_PF_Fixme, Q1_PF_Fixme, // 94-98
    Q1_PF_checkextension,   // #99
};

const int q1_pr_numbuiltins = (int)q_countof(q1_pr_builtins);
