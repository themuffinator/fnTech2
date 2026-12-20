/*
Copyright (C) 2026 fnTech2 contributors

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
GNU General Public License for more details.
*/

#include "server/antilag.h"

#include <string.h>

void SV_Antilag_HistoryReset(sv_antilag_history_t *h)
{
    if (!h)
        return;
    memset(h, 0, sizeof(*h));
}

void SV_Antilag_HistoryPush(sv_antilag_history_t *h, unsigned time_ms,
                            const float origin[3], const float mins[3],
                            const float maxs[3])
{
    if (!h || !origin || !mins || !maxs)
        return;
    sv_antilag_sample_t *slot = &h->samples[h->head];
    slot->time_ms = time_ms;
    memcpy(slot->origin, origin, sizeof(slot->origin));
    memcpy(slot->mins, mins, sizeof(slot->mins));
    memcpy(slot->maxs, maxs, sizeof(slot->maxs));
    slot->valid = true;

    h->head = (h->head + 1) % SV_ANTILAG_HISTORY_FRAMES;
    if (h->count < SV_ANTILAG_HISTORY_FRAMES)
        h->count++;
}

static void al_lerp3(const float a[3], const float b[3], float t, float out[3])
{
    out[0] = a[0] + (b[0] - a[0]) * t;
    out[1] = a[1] + (b[1] - a[1]) * t;
    out[2] = a[2] + (b[2] - a[2]) * t;
}

bool SV_Antilag_HistorySample(const sv_antilag_history_t *h, unsigned target_time_ms,
                              float out_origin[3], float out_mins[3], float out_maxs[3])
{
    if (!h || h->count <= 0 || !out_origin || !out_mins || !out_maxs)
        return false;

    /* Walk newest -> oldest */
    int newest_idx = (h->head + SV_ANTILAG_HISTORY_FRAMES - 1) % SV_ANTILAG_HISTORY_FRAMES;
    const sv_antilag_sample_t *newest = &h->samples[newest_idx];
    if (!newest->valid)
        return false;

    if (target_time_ms >= newest->time_ms || h->count == 1) {
        memcpy(out_origin, newest->origin, sizeof(newest->origin));
        memcpy(out_mins, newest->mins, sizeof(newest->mins));
        memcpy(out_maxs, newest->maxs, sizeof(newest->maxs));
        return true;
    }

    const sv_antilag_sample_t *after = newest;
    for (int step = 1; step < h->count; step++) {
        int idx = (newest_idx + SV_ANTILAG_HISTORY_FRAMES - step) % SV_ANTILAG_HISTORY_FRAMES;
        const sv_antilag_sample_t *cur = &h->samples[idx];
        if (!cur->valid)
            break;
        if (cur->time_ms <= target_time_ms) {
            float dx = after->origin[0] - cur->origin[0];
            float dy = after->origin[1] - cur->origin[1];
            float dz = after->origin[2] - cur->origin[2];
            if (dx * dx + dy * dy + dz * dz > 256.0f * 256.0f) {
                /* Discontinuity (teleporter/respawn): snap instead of lerping through geometry */
                unsigned dt_cur = target_time_ms - cur->time_ms;
                unsigned dt_after = (after->time_ms >= target_time_ms) ? (after->time_ms - target_time_ms) : 0u;
                const sv_antilag_sample_t *pick = (dt_cur < dt_after) ? cur : after;
                memcpy(out_origin, pick->origin, sizeof(pick->origin));
                memcpy(out_mins, pick->mins, sizeof(pick->mins));
                memcpy(out_maxs, pick->maxs, sizeof(pick->maxs));
                return true;
            }
            unsigned span = after->time_ms - cur->time_ms;
            float frac = (span > 0u) ? ((float)(target_time_ms - cur->time_ms) / (float)span) : 1.0f;
            if (frac < 0.0f) frac = 0.0f;
            if (frac > 1.0f) frac = 1.0f;
            al_lerp3(cur->origin, after->origin, frac, out_origin);
            al_lerp3(cur->mins, after->mins, frac, out_mins);
            al_lerp3(cur->maxs, after->maxs, frac, out_maxs);
            return true;
        }
        after = cur;
    }

    /* Older than oldest buffered sample: clamp to oldest sample */
    memcpy(out_origin, after->origin, sizeof(after->origin));
    memcpy(out_mins, after->mins, sizeof(after->mins));
    memcpy(out_maxs, after->maxs, sizeof(after->maxs));
    return true;
}

unsigned SV_Antilag_ClampRewindMs(int ping_ms, int max_ms)
{
    if (ping_ms <= 0 || max_ms <= 0)
        return 0u;
    if (max_ms > 500)
        max_ms = 500;
    if (ping_ms > max_ms)
        return (unsigned)max_ms;
    return (unsigned)ping_ms;
}

unsigned SV_Antilag_ComputeRewindMs(int ping_ms, int nudge_ms, int max_ms)
{
    if (nudge_ms < -50) nudge_ms = -50;
    if (nudge_ms > 50)  nudge_ms = 50;
    int eff = ping_ms + nudge_ms;
    return SV_Antilag_ClampRewindMs(eff, max_ms);
}

#ifndef FNTECH2_ANTILAG_PURE_ONLY

#include "server.h"
#include "common/comp_policy.h"

static cvar_t *sv_antilag;
static cvar_t *sv_antilag_maxms;
static cvar_t *sv_antilag_nudge;
static cvar_t *sv_antilag_debug;
static cvar_t *sv_antilag_info;

static sv_antilag_history_t g_al_history[SV_ANTILAG_MAX_CLIENTS];

typedef struct {
    edict_t *edict;
    vec3_t   saved_origin;
    vec3_t   saved_mins;
    vec3_t   saved_maxs;
    vec3_t   rewound_origin;
    vec3_t   rewound_mins;
    vec3_t   rewound_maxs;
} sv_antilag_saved_t;

static sv_antilag_saved_t g_al_saved[SV_ANTILAG_MAX_CLIENTS];
static int                g_al_saved_count;
static uint64_t           g_al_rewind_calls;

static void sv_antilag_changed(cvar_t *self)
{
    (void)self;
    if (!sv_antilag_info)
        return;
    /* Emit \antilag\1 in serverinfo ONLY when enabled; omit when 0 for vanilla parity. */
    Cvar_SetByVar(sv_antilag_info, (sv_antilag && sv_antilag->integer) ? "1" : "", FROM_CODE);
}

static bool sv_client_wants_antilag(const client_t *cl)
{
    if (!cl)
        return false;
    const char *v = Info_ValueForKey(cl->userinfo, "cl_antilag");
    if (v && v[0] && Q_atoi(v) == 0)
        return false;
    return true;
}

static void SV_Antilag_Status_f(void)
{
    Com_Printf("sv_antilag=%d sv_antilag_maxms=%d sv_antilag_nudge=%d rewinds=%llu\n",
               sv_antilag ? sv_antilag->integer : 0,
               sv_antilag_maxms ? sv_antilag_maxms->integer : 200,
               sv_antilag_nudge ? sv_antilag_nudge->integer : 0,
               (unsigned long long)g_al_rewind_calls);
}

static void SV_CompStatus_f(void)
{
    cvar_t *cv_rs = Cvar_FindVar("sv_comp_ruleset");
    cvar_t *cv_crule = Cvar_FindVar("crule");
    cvar_t *cv_fps = Cvar_FindVar("sv_fps");
    Com_Printf("Competitive Server Status: ruleset=%s crule=\"%s\" sv_fps=%d sv_antilag=%d (max=%dms nudge=%dms rewinds=%llu)\n",
               cv_rs ? cv_rs->string : "open",
               (cv_crule && cv_crule->string[0]) ? cv_crule->string : "(none/open)",
               cv_fps ? cv_fps->integer : 10,
               sv_antilag ? sv_antilag->integer : 0,
               sv_antilag_maxms ? sv_antilag_maxms->integer : 200,
               sv_antilag_nudge ? sv_antilag_nudge->integer : 0,
               (unsigned long long)g_al_rewind_calls);
    if (sv.state != ss_game)
        return;
    client_t *cl;
    FOR_EACH_CLIENT(cl) {
        if (cl->state < cs_connected)
            continue;
        Com_Printf("  slot %-2d %-16.16s ping=%3dms antilag=%s\n",
                   cl->number, cl->name, cl->ping,
                   sv_client_wants_antilag(cl) ? "on" : "opt-out");
    }
}

void SV_Antilag_Init(void)
{
    sv_antilag = Cvar_Get("sv_antilag", "0", CVAR_ARCHIVE);
    sv_antilag_maxms = Cvar_Get("sv_antilag_maxms", "200", CVAR_ARCHIVE);
    sv_antilag_nudge = Cvar_Get("sv_antilag_nudge", "0", CVAR_ARCHIVE);
    sv_antilag_debug = Cvar_Get("sv_antilag_debug", "0", 0);
    sv_antilag_info = Cvar_Get("antilag", "", CVAR_SERVERINFO | CVAR_ROM);
    sv_antilag->changed = sv_antilag_changed;
    sv_antilag_changed(sv_antilag);
    Cmd_AddCommand("sv_antilag_status", SV_Antilag_Status_f);
    Cmd_AddCommand("sv_comp_status", SV_CompStatus_f);
    SV_Antilag_Reset();
}

void SV_Antilag_Reset(void)
{
    for (int i = 0; i < SV_ANTILAG_MAX_CLIENTS; i++) {
        SV_Antilag_HistoryReset(&g_al_history[i]);
    }
    g_al_saved_count = 0;
}

void SV_Antilag_ResetClient(int slot)
{
    if (slot >= 0 && slot < SV_ANTILAG_MAX_CLIENTS) {
        SV_Antilag_HistoryReset(&g_al_history[slot]);
    }
}

void SV_Antilag_RecordFrame(void)
{
    if (!sv_antilag || !sv_antilag->integer || sv.state != ss_game)
        return;

    client_t *cl;
    FOR_EACH_CLIENT(cl) {
        if (cl->state != cs_spawned || !cl->edict || !cl->edict->inuse)
            continue;
        int slot = cl->number;
        if (slot < 0 || slot >= SV_ANTILAG_MAX_CLIENTS)
            continue;
        if (cl->edict->solid != SOLID_BBOX) {
            SV_Antilag_HistoryReset(&g_al_history[slot]);
            continue;
        }
        SV_Antilag_HistoryPush(&g_al_history[slot], svs.realtime,
                               cl->edict->s.origin, cl->edict->mins, cl->edict->maxs);
    }
}

bool SV_Antilag_BeginRewind(const client_t *shooter, const edict_t *shooter_edict)
{
    g_al_saved_count = 0;
    if (!sv_antilag || !sv_antilag->integer || sv.state != ss_game)
        return false;
    if (!shooter || !shooter_edict || shooter->ping <= 0)
        return false;
    if (!sv_client_wants_antilag(shooter))
        return false;

    int max_ms = sv_antilag_maxms ? sv_antilag_maxms->integer : 200;
    int nudge_ms = sv_antilag_nudge ? sv_antilag_nudge->integer : 0;
    unsigned rewind_ms = SV_Antilag_ComputeRewindMs(shooter->ping, nudge_ms, max_ms);
    if (rewind_ms == 0u || svs.realtime <= rewind_ms)
        return false;

    unsigned target_ms = svs.realtime - rewind_ms;
    client_t *cl;
    FOR_EACH_CLIENT(cl) {
        if (cl == shooter || cl->state != cs_spawned || !cl->edict || !cl->edict->inuse)
            continue;
        if (cl->edict == shooter_edict || cl->edict->solid != SOLID_BBOX)
            continue;
        int slot = cl->number;
        if (slot < 0 || slot >= SV_ANTILAG_MAX_CLIENTS)
            continue;

        vec3_t rew_org, rew_mins, rew_maxs;
        if (!SV_Antilag_HistorySample(&g_al_history[slot], target_ms,
                                      rew_org, rew_mins, rew_maxs))
            continue;

        if (g_al_saved_count >= SV_ANTILAG_MAX_CLIENTS)
            break;

        sv_antilag_saved_t *sv_rec = &g_al_saved[g_al_saved_count++];
        sv_rec->edict = cl->edict;
        VectorCopy(cl->edict->s.origin, sv_rec->saved_origin);
        VectorCopy(cl->edict->mins, sv_rec->saved_mins);
        VectorCopy(cl->edict->maxs, sv_rec->saved_maxs);
        VectorCopy(rew_org, sv_rec->rewound_origin);
        VectorCopy(rew_mins, sv_rec->rewound_mins);
        VectorCopy(rew_maxs, sv_rec->rewound_maxs);

        VectorCopy(rew_org, cl->edict->s.origin);
        VectorCopy(rew_mins, cl->edict->mins);
        VectorCopy(rew_maxs, cl->edict->maxs);
        PF_LinkEdict(cl->edict);
    }

    if (g_al_saved_count > 0) {
        g_al_rewind_calls++;
        if (sv_antilag_debug && sv_antilag_debug->integer) {
            Com_DPrintf("sv_antilag: rewound %d targets by %ums for %s (ping=%d)\n",
                        g_al_saved_count, rewind_ms, shooter->name, shooter->ping);
        }
        return true;
    }
    return false;
}

void SV_Antilag_Restore(void)
{
    for (int i = 0; i < g_al_saved_count; i++) {
        const sv_antilag_saved_t *rec = &g_al_saved[i];
        edict_t *ent = rec->edict;
        if (!ent || !ent->inuse)
            continue;
        bool changed = false;
        /* Only restore components that ClientThink did not mutate (e.g. teleport or player_die) */
        if (VectorCompare(ent->s.origin, rec->rewound_origin)) {
            VectorCopy(rec->saved_origin, ent->s.origin);
            changed = true;
        }
        if (ent->solid == SOLID_BBOX && !(ent->svflags & SVF_DEADMONSTER)) {
            if (VectorCompare(ent->mins, rec->rewound_mins)) {
                VectorCopy(rec->saved_mins, ent->mins);
                changed = true;
            }
            if (VectorCompare(ent->maxs, rec->rewound_maxs)) {
                VectorCopy(rec->saved_maxs, ent->maxs);
                changed = true;
            }
        }
        if (changed)
            PF_LinkEdict(ent);
    }
    g_al_saved_count = 0;
}

#endif /* !FNTECH2_ANTILAG_PURE_ONLY */
