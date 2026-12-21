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

#include "q1/h2_defs.h"
#include "q1/qw_defs.h"
#include "q1/hw_defs.h"
#include "q1/q1_server.h"
#include "q1/q1_client.h"
#include "q1/q1_effectinfo.h"
#include "q1/q1_loc.h"
#include "common/cmd.h"
#include "common/common.h"
#include "common/cvar.h"
#include "common/files.h"
#include "common/game_profile.h"
#include "common/intreadwrite.h"
#include "common/math.h"
#include "common/online.h"
#include "common/prompt.h"
#include "common/zone.h"

#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

q1_server_t         q1_sv;
q1_server_static_t  q1_svs;
q1_client_t         *q1_host_client;
q1_edict_t          *q1_sv_player;
double              q1_host_frametime;

cvar_t *q1_skill;
cvar_t *q1_coop;
cvar_t *q1_deathmatch;
cvar_t *q1_teamplay;
cvar_t *q1_fraglimit;
cvar_t *q1_timelimit;
cvar_t *q1_samelevel;
cvar_t *q1_noexit;
cvar_t *q1_nomonsters;
cvar_t *q1_registered;
cvar_t *q1_temp1;
cvar_t *q1_saved1;
cvar_t *q1_saved2;
cvar_t *q1_saved3;
cvar_t *q1_saved4;
cvar_t *q1_savedgamecfg;
cvar_t *q1_scratch1;
cvar_t *q1_scratch2;
cvar_t *q1_scratch3;
cvar_t *q1_scratch4;
cvar_t *q1_sv_gravity;
cvar_t *q1_sv_friction;
cvar_t *q1_sv_edgefriction;
cvar_t *q1_sv_stopspeed;
cvar_t *q1_sv_maxspeed;
cvar_t *q1_sv_maxvelocity;
cvar_t *q1_sv_accelerate;
cvar_t *q1_sv_idealpitchscale;
cvar_t *q1_sv_aim;
cvar_t *q1_sv_nostep;
cvar_t *q1_sv_cheats;
cvar_t *q1_sv_protocol;
cvar_t *q1_sv_ticrate;
cvar_t *q1_max_edicts;
cvar_t *q1_hostname;
cvar_t *q1_pausable;
cvar_t *q1_hipnotic;
cvar_t *q1_rogue;

static int     q1_requested_maxplayers = 1;
static cvar_t *q1_port_cvar;
static bool    q1_sv_initialized;
static double  q1_sv_accum;

void Q1_SV_ResetSignon(void)
{
    if (q1_sv.signon_chunks) {
        for (int i = 0; i < q1_sv.num_signon_chunks; i++) {
            Z_Free(q1_sv.signon_chunks[i]);
        }
        Z_Freep(&q1_sv.signon_chunks);
    }
    q1_sv.num_signon_chunks = 0;
    q1_sv.max_signon_chunks = 0;
}

sizebuf_t *Q1_SV_SignonWriteBuf(size_t needed_bytes)
{
    if (needed_bytes > Q1_SIGNON_CHUNK_SIZE) {
        needed_bytes = Q1_SIGNON_CHUNK_SIZE;
    }
    if (q1_sv.num_signon_chunks == 0 ||
        q1_sv.signon_chunks[q1_sv.num_signon_chunks - 1]->msg.cursize + needed_bytes > Q1_SIGNON_CHUNK_SIZE) {
        if (q1_sv.num_signon_chunks >= q1_sv.max_signon_chunks) {
            int new_cap = q1_sv.max_signon_chunks ? (q1_sv.max_signon_chunks * 2) : 4;
            q1_sv.signon_chunks = Z_Realloc(q1_sv.signon_chunks,
                                            sizeof(*q1_sv.signon_chunks) * (size_t)new_cap);
            q1_sv.max_signon_chunks = new_cap;
        }
        q1_signon_chunk_t *chunk = Z_Mallocz(sizeof(*chunk));
        SZ_InitWrite(&chunk->msg, chunk->data, sizeof(chunk->data));
        q1_sv.signon_chunks[q1_sv.num_signon_chunks++] = chunk;
    }
    return &q1_sv.signon_chunks[q1_sv.num_signon_chunks - 1]->msg;
}

int Q1_SV_ChooseProtocol(const bsp_t *world, int requested_proto, int entity_blocks,
                         bool has_alpha_field, bool has_scale_field, uint32_t *out_flags)
{
    uint32_t flags = 0;
    if (Com_GameIsHexen2() ||
        requested_proto == H2_PROTOCOL_RAVEN_111 ||
        requested_proto == H2_PROTOCOL_RAVEN_112) {
        if (out_flags) *out_flags = 0;
        return (requested_proto == H2_PROTOCOL_RAVEN_111)
                   ? H2_PROTOCOL_RAVEN_111
                   : H2_PROTOCOL_RAVEN_112;
    }
    if (requested_proto == Q1_PROTOCOL_NETQUAKE) {
        if (out_flags) *out_flags = 0;
        return Q1_PROTOCOL_NETQUAKE;
    }
    if (requested_proto == Q1_PROTOCOL_FITZQUAKE) {
        if (out_flags) *out_flags = 0;
        return Q1_PROTOCOL_FITZQUAKE;
    }
    if (requested_proto == Q1_PROTOCOL_RMQ) {
        flags = Q1_PRFL_24BITCOORD | Q1_PRFL_SHORTANGLE | Q1_PRFL_EDICTSCALE;
        if (world && world->nummodels > 0) {
            float max_abs = 0.0f;
            for (int i = 0; i < 3; i++) {
                float a = fabsf(world->models[0].mins[i]);
                float b = fabsf(world->models[0].maxs[i]);
                if (a > max_abs) max_abs = a;
                if (b > max_abs) max_abs = b;
            }
            if (max_abs > 32700.0f) {
                flags = Q1_PRFL_FLOATCOORD | Q1_PRFL_SHORTANGLE | Q1_PRFL_EDICTSCALE;
            }
        }
        if (out_flags) *out_flags = flags;
        return Q1_PROTOCOL_RMQ;
    }

    // Auto-promoting selection (requested_proto == 0 or unrecognized):
    // Keep retail-sized BSP29 maps on NetQuake 15 for effortless WinQuake LAN interop;
    // promote automatically to FitzQuake 666 or RMQ 999 for mega-maps and extended mods.
    float max_abs = 0.0f;
    bool is_bsp2 = false;
    int num_sub = 0;
    if (world && world->nummodels > 0) {
        for (int i = 0; i < 3; i++) {
            float a = fabsf(world->models[0].mins[i]);
            float b = fabsf(world->models[0].maxs[i]);
            if (a > max_abs) max_abs = a;
            if (b > max_abs) max_abs = b;
        }
    }
    if (world && world->q1_data) {
        is_bsp2 = (world->q1_data->version != 0);
        num_sub = world->q1_data->num_submodels;
    }

    if (max_abs > 32700.0f) {
        if (out_flags) *out_flags = Q1_PRFL_FLOATCOORD | Q1_PRFL_SHORTANGLE | Q1_PRFL_EDICTSCALE;
        return Q1_PROTOCOL_RMQ;
    }
    if (max_abs > 4000.0f || has_scale_field) {
        if (out_flags) *out_flags = Q1_PRFL_24BITCOORD | Q1_PRFL_SHORTANGLE | Q1_PRFL_EDICTSCALE;
        return Q1_PROTOCOL_RMQ;
    }
    if (is_bsp2 || num_sub >= 200 || entity_blocks >= 500 || has_alpha_field) {
        if (out_flags) *out_flags = 0;
        return Q1_PROTOCOL_FITZQUAKE;
    }
    if (out_flags) *out_flags = 0;
    return Q1_PROTOCOL_NETQUAKE;
}

static int Q1_SV_CountEntityBlocks(const char *entitystring)
{
    if (!entitystring) return 0;
    int count = 0;
    bool in_quote = false;
    for (const char *p = entitystring; *p; p++) {
        if (*p == '"') {
            in_quote = !in_quote;
        } else if (!in_quote && *p == '{') {
            count++;
        }
    }
    return count;
}

bool Q1_IsHipnotic(void)
{
    if (q1_hipnotic && q1_hipnotic->integer) return true;
    if (fs_game && !Q_stricmp(fs_game->string, "hipnotic")) return true;
    return false;
}

bool Q1_IsRogue(void)
{
    if (q1_rogue && q1_rogue->integer) return true;
    if (fs_game && !Q_stricmp(fs_game->string, "rogue")) return true;
    return false;
}

void Q1_NET_GetServerInfoCallback(q1_net_server_info_t *out)
{
    if (!out) return;
    out->hostname = (q1_hostname && q1_hostname->string[0])
                        ? q1_hostname->string
                        : (Com_GameIsHexen2() ? "fnTech2 Hexen II" : "fnTech2 Quake");
    out->mapname = q1_sv.name;
    out->max_players = q1_svs.maxclients;
    out->server_active = q1_sv.active;
    int active = 0;
    for (int i = 0; i < q1_svs.maxclients; i++) {
        if (q1_svs.clients && q1_svs.clients[i].active) active++;
    }
    out->active_players = active;
}

void Q1_NET_GetPlayerInfoCallback(int active_index, char *name_out, size_t name_size,
                                  int *colors_out, int *frags_out, int *connect_time_out,
                                  char *addr_out, size_t addr_size, bool *found_out)
{
    if (found_out) *found_out = false;
    if (!q1_svs.clients || active_index < 0) return;
    int active = -1;
    for (int i = 0; i < q1_svs.maxclients; i++) {
        q1_client_t *cl = &q1_svs.clients[i];
        if (!cl->active) continue;
        active++;
        if (active == active_index) {
            if (name_out && name_size) Q_strlcpy(name_out, cl->name, name_size);
            if (colors_out) *colors_out = cl->colors;
            if (frags_out) *frags_out = cl->edict ? (int)cl->edict->v.frags : 0;
            if (connect_time_out) {
                double now = Sys_Milliseconds() * 0.001;
                double ct = cl->netconnection ? (now - cl->netconnection->connect_time) : 0.0;
                *connect_time_out = (ct > 0.0) ? (int)ct : 0;
            }
            if (addr_out && addr_size) {
                Q_strlcpy(addr_out, cl->netconnection ? cl->netconnection->address : "local", addr_size);
            }
            if (found_out) *found_out = true;
            return;
        }
    }
}

/* =========================================================================
 * Precache index helpers
 * ========================================================================= */

#define Q1_PRECACHE_HASH_BITS 13u
#define Q1_PRECACHE_HASH_SIZE (1u << Q1_PRECACHE_HASH_BITS) /* 8192 (> 2x Q1_MAX_MODELS/SOUNDS) */
#define Q1_PRECACHE_HASH_MASK (Q1_PRECACHE_HASH_SIZE - 1u)

typedef struct {
    int16_t slots[Q1_PRECACHE_HASH_SIZE];
    int     indexed_count;
    char    first_entry[MAX_QPATH];
} q1_precache_index_t;

static q1_precache_index_t q1_model_idx_cache;
static q1_precache_index_t q1_sound_idx_cache;

static uint32_t q1_precache_hash(const char *s)
{
    uint32_t h = 2166136261u;
    for (; *s; s++) {
        h ^= (unsigned char)*s;
        h *= 16777619u;
    }
    return h;
}

static void q1_precache_sync(q1_precache_index_t *cache,
                             const char table[][MAX_QPATH], int max_items)
{
    /* Detect map reset whenever slot 1 changes or shrinks */
    if (cache->indexed_count <= 0 ||
        strcmp(cache->first_entry, table[1]) != 0 ||
        (cache->indexed_count < max_items && !table[cache->indexed_count][0])) {
        memset(cache->slots, 0, sizeof(cache->slots));
        cache->indexed_count = 0;
        Q_strlcpy(cache->first_entry, table[1], sizeof(cache->first_entry));
    }

    int start = (cache->indexed_count > 0) ? (cache->indexed_count + 1) : 1;
    for (int i = start; i < max_items && table[i][0]; i++) {
        uint32_t pos = q1_precache_hash(table[i]) & Q1_PRECACHE_HASH_MASK;
        while (cache->slots[pos] != 0) {
            int existing = cache->slots[pos];
            if (!strcmp(table[existing], table[i]))
                goto next_item;
            pos = (pos + 1u) & Q1_PRECACHE_HASH_MASK;
        }
        cache->slots[pos] = (int16_t)i;
    next_item:
        cache->indexed_count = i;
    }
}

int Q1_SV_ModelIndex(const char *name)
{
    if (!name || !name[0] || !q1_sv.model_precache[1][0]) return 0;
    q1_precache_sync(&q1_model_idx_cache, q1_sv.model_precache, Q1_MAX_MODELS);
    uint32_t pos = q1_precache_hash(name) & Q1_PRECACHE_HASH_MASK;
    while (q1_model_idx_cache.slots[pos] != 0) {
        int idx = q1_model_idx_cache.slots[pos];
        if (!strcmp(q1_sv.model_precache[idx], name))
            return idx;
        pos = (pos + 1u) & Q1_PRECACHE_HASH_MASK;
    }
    return 0;
}

int Q1_SV_SoundIndex(const char *name)
{
    if (!name || !name[0] || !q1_sv.sound_precache[1][0]) return 0;
    q1_precache_sync(&q1_sound_idx_cache, q1_sv.sound_precache, Q1_MAX_SOUNDS);
    uint32_t pos = q1_precache_hash(name) & Q1_PRECACHE_HASH_MASK;
    while (q1_sound_idx_cache.slots[pos] != 0) {
        int idx = q1_sound_idx_cache.slots[pos];
        if (!strcmp(q1_sv.sound_precache[idx], name))
            return idx;
        pos = (pos + 1u) & Q1_PRECACHE_HASH_MASK;
    }
    return 0;
}

void Q1_SV_BroadcastPrintf(const char *fmt, ...)
{
    va_list args;
    char text[1024];
    va_start(args, fmt);
    Q_vsnprintf(text, sizeof(text), fmt, args);
    va_end(args);

    for (int i = 0; i < q1_svs.maxclients; i++) {
        q1_client_t *cl = &q1_svs.clients[i];
        if (cl->active && cl->spawned) {
            SZ_WriteByte(&cl->message, Q1_SVC_PRINT);
            SZ_WriteString(&cl->message, text);
        }
    }
    if (COM_DEDICATED) {
        Com_Printf("%s", text);
    }
}

void Q1_SV_ClientPrintf(const char *fmt, ...)
{
    if (!q1_host_client || !q1_host_client->active) return;
    va_list args;
    char text[1024];
    va_start(args, fmt);
    Q_vsnprintf(text, sizeof(text), fmt, args);
    va_end(args);

    SZ_WriteByte(&q1_host_client->message, Q1_SVC_PRINT);
    SZ_WriteString(&q1_host_client->message, text);
}

void Q1_SV_StartParticle(const vec3_t org, const vec3_t dir, int color, int count)
{
    if (q1_sv.datagram.cursize > (size_t)(Q1_MAX_DATAGRAM - 16)) return;
    SZ_WriteByte(&q1_sv.datagram, Q1_SVC_PARTICLE);
    for (int i = 0; i < 3; i++) {
        Q1_MSG_WriteCoord(&q1_sv.datagram, org[i], q1_sv.protocol_flags);
    }
    for (int i = 0; i < 3; i++) {
        int v = (int)(dir[i] * 16.0f);
        if (v > 127) v = 127;
        if (v < -128) v = -128;
        SZ_WriteByte(&q1_sv.datagram, v & 0xff);
    }
    SZ_WriteByte(&q1_sv.datagram, count & 0xff);
    SZ_WriteByte(&q1_sv.datagram, color & 0xff);
}

static void Q1_SV_WriteSoundToMsg(sizebuf_t *dst, int ent, int channel, int sound_num,
                                  int volume, float attenuation, const vec3_t origin)
{
    if (!dst || dst->cursize + 24 > dst->maxsize) return;

    uint32_t field_mask = 0;
    if (volume != 255) field_mask |= Q1_SND_VOLUME;
    if (attenuation != 1.0f) field_mask |= Q1_SND_ATTENUATION;

    if (q1_sv.protocol != Q1_PROTOCOL_NETQUAKE) {
        if (ent >= 8192) field_mask |= Q1_SND_LARGEENTITY;
        if (sound_num >= 256) field_mask |= Q1_SND_LARGESOUND;
    }

    SZ_WriteByte(dst, Q1_SVC_SOUND);
    SZ_WriteByte(dst, (int)field_mask);
    if (field_mask & Q1_SND_VOLUME) SZ_WriteByte(dst, volume);
    if (field_mask & Q1_SND_ATTENUATION) SZ_WriteByte(dst, (int)(attenuation * 64.0f));

    if (field_mask & Q1_SND_LARGEENTITY) {
        SZ_WriteShort(dst, ent);
        SZ_WriteByte(dst, channel);
    } else {
        SZ_WriteShort(dst, (ent << 3) | channel);
    }

    if (field_mask & Q1_SND_LARGESOUND) {
        SZ_WriteShort(dst, sound_num);
    } else {
        SZ_WriteByte(dst, sound_num & 255);
    }

    for (int i = 0; i < 3; i++) {
        Q1_MSG_WriteCoord(dst, origin[i], q1_sv.protocol_flags);
    }
}

void Q1_SV_StartSound(q1_edict_t *entity, int channel, const char *sample,
                      int volume, float attenuation)
{
    if (Com_GameIsQW()) {
        QW_SV_StartSound(entity, channel, sample, volume, attenuation);
        return;
    }
    if (Com_GameIsHexenWorld()) {
        HW_SV_StartSound(entity, channel, sample, volume, attenuation);
        return;
    }
    if (volume < 0 || volume > 255) volume = Q_clip(volume, 0, 255);
    if (attenuation < 0.0f || attenuation > 4.0f) attenuation = Q_clipf(attenuation, 0.0f, 4.0f);
    if (channel < 0 || channel > 7) channel &= 7;

    int sound_num = Q1_SV_SoundIndex(sample);
    if (sound_num <= 0) {
        Com_DPrintf("Q1_SV_StartSound: %s not precached\n", sample ? sample : "");
        return;
    }

    if (!entity) {
        return;
    }
    int ent = Q1_NUM_FOR_EDICT(entity);
    vec3_t origin;
    for (int i = 0; i < 3; i++) {
        origin[i] = entity->v.origin[i] + 0.5f * (entity->v.mins[i] + entity->v.maxs[i]);
    }

    if (q1_sv.num_pending_sounds < Q1_MAX_PENDING_SOUNDS) {
        q1_pending_sound_t *ps = &q1_sv.pending_sounds[q1_sv.num_pending_sounds++];
        ps->ent = ent;
        ps->channel = channel;
        ps->sound_num = sound_num;
        ps->volume = volume;
        ps->attenuation = attenuation;
        VectorCopy(origin, ps->origin);
        ps->cluster = -1;
        if (q1_sv.worldmodel && q1_sv.worldmodel->nodes) {
            const mleaf_t *leaf = BSP_PointLeaf(q1_sv.worldmodel->nodes, origin);
            if (leaf) {
                ps->cluster = leaf->cluster;
            }
        }
        return;
    }

    /* Queue saturated: fall back to shared datagram if space remains */
    Q1_SV_WriteSoundToMsg(&q1_sv.datagram, ent, channel, sound_num, volume, attenuation, origin);
}

/* =========================================================================
 * Client signon, spawn & drop
 * ========================================================================= */

static bool H2_SV_IsHexen2Protocol(int proto)
{
    return proto == H2_PROTOCOL_RAVEN_111 || proto == H2_PROTOCOL_RAVEN_112;
}

static void Q1_SV_SendServerinfo(q1_client_t *client)
{
    const bool is_h2 = H2_SV_IsHexen2Protocol(q1_sv.protocol);

    SZ_WriteByte(&client->message, Q1_SVC_PRINT);
    SZ_WriteString(&client->message,
                   va("\002\nfnTech2 %s server (protocol %d)\n",
                      is_h2 ? "Hexen II" : "Quake 1", q1_sv.protocol));

    SZ_WriteByte(&client->message, Q1_SVC_SERVERINFO);
    SZ_WriteLong(&client->message, q1_sv.protocol);
    if (q1_sv.protocol == Q1_PROTOCOL_RMQ) {
        SZ_WriteLong(&client->message, (int)q1_sv.protocol_flags);
    }
    SZ_WriteByte(&client->message, q1_svs.maxclients);
    SZ_WriteByte(&client->message, (!q1_coop->value && q1_deathmatch->value) ? Q1_GAME_DEATHMATCH : Q1_GAME_COOP);

    const char *level_msg = Q1_PR_GetString(Q1_EDICT_NUM(0)->v.message);
    SZ_WriteString(&client->message, level_msg ? level_msg : q1_sv.name);

    int max_m = (q1_sv.protocol == Q1_PROTOCOL_NETQUAKE) ? Q1_MAX_MODELS_NQ : Q1_MAX_MODELS;
    for (int i = 1; i < max_m && q1_sv.model_precache[i][0]; i++) {
        SZ_WriteString(&client->message, q1_sv.model_precache[i]);
    }
    SZ_WriteByte(&client->message, 0);

    int max_s = (q1_sv.protocol == Q1_PROTOCOL_NETQUAKE) ? Q1_MAX_SOUNDS_NQ : Q1_MAX_SOUNDS;
    for (int i = 1; i < max_s && q1_sv.sound_precache[i][0]; i++) {
        SZ_WriteString(&client->message, q1_sv.sound_precache[i]);
    }
    SZ_WriteByte(&client->message, 0);

    // Send CD / MIDI soundtrack metadata
    int cd_track = is_h2 && q1_sv.h2_cd_track > 0 ? q1_sv.h2_cd_track : (int)Q1_EDICT_NUM(0)->v.sounds;
    SZ_WriteByte(&client->message, Q1_SVC_CDTRACK);
    SZ_WriteByte(&client->message, cd_track);
    SZ_WriteByte(&client->message, cd_track);
    if (is_h2 && q1_sv.h2_midi_name[0]) {
        SZ_WriteByte(&client->message, H2_SVC_MIDI_NAME);
        SZ_WriteString(&client->message, q1_sv.h2_midi_name);
    }

    // Set view entity
    SZ_WriteByte(&client->message, Q1_SVC_SETVIEW);
    SZ_WriteShort(&client->message, Q1_NUM_FOR_EDICT(client->edict));

    SZ_WriteByte(&client->message, Q1_SVC_SIGNONNUM);
    SZ_WriteByte(&client->message, 1);

    client->sendsignon = true;
    client->spawned = false;
}

static void Q1_SV_ConnectClient(int clientnum)
{
    q1_client_t *client = &q1_svs.clients[clientnum];
    q1_qsocket_t *netconn = client->netconnection;
    float spawn_parms[Q1_NUM_SPAWN_PARMS];

    if (q1_sv.loadgame) {
        memcpy(spawn_parms, client->spawn_parms, sizeof(spawn_parms));
    }

    memset(client, 0, sizeof(*client));
    client->netconnection = netconn;
    Q_strlcpy(client->name, "unconnected", sizeof(client->name));
    client->active = true;
    client->spawned = false;
    client->edict = Q1_EDICT_NUM(clientnum + 1);
    SZ_InitWrite(&client->message, client->msgbuf, sizeof(client->msgbuf));

    if (q1_sv.loadgame) {
        memcpy(client->spawn_parms, spawn_parms, sizeof(spawn_parms));
    } else {
        Q1_PR_ExecuteProgram(q1_pr.global_struct->SetNewParms);
        for (int i = 0; i < Q1_NUM_SPAWN_PARMS; i++) {
            client->spawn_parms[i] = (&q1_pr.global_struct->parm1)[i];
        }
    }

    Q1_SV_SendServerinfo(client);
    Com_DPrintf("Q1 client %d connected (%s)\n", clientnum,
                netconn ? netconn->address : "local");
}

void Q1_SV_CheckForNewClients(void)
{
    while (1) {
        q1_qsocket_t *ret = Q1_NET_CheckNewConnections();
        if (!ret) break;

        int i;
        for (i = 0; i < q1_svs.maxclients; i++) {
            if (!q1_svs.clients[i].active) break;
        }
        if (i == q1_svs.maxclients) {
            Com_WPrintf("Q1_SV_CheckForNewClients: server full\n");
            Q1_NET_Close(ret);
            continue;
        }

        q1_svs.clients[i].netconnection = ret;
        Q1_SV_ConnectClient(i);
    }
}

void Q1_SV_DropClient(bool crash)
{
    if (!q1_host_client) return;

    if (!crash && q1_host_client->netconnection) {
        if (Q1_NET_CanSendMessage(q1_host_client->netconnection)) {
            SZ_WriteByte(&q1_host_client->message, Q1_SVC_DISCONNECT);
            Q1_NET_SendMessage(q1_host_client->netconnection, &q1_host_client->message);
        }
    }
    if (!crash && q1_host_client->edict && q1_host_client->spawned && q1_pr.progs) {
        int32_t save_self = q1_pr.global_struct->self;
        q1_pr.global_struct->self = Q1_EDICT_TO_PROG(q1_host_client->edict);
        Q1_PR_ExecuteProgram(q1_pr.global_struct->ClientDisconnect);
        q1_pr.global_struct->self = save_self;
    }

    if (q1_host_client->netconnection) {
        Q1_NET_Close(q1_host_client->netconnection);
        q1_host_client->netconnection = NULL;
    }

    q1_host_client->active = false;
    q1_host_client->spawned = false;
    q1_host_client->is_bot = false;
    q1_host_client->name[0] = '\0';
    q1_host_client->old_frags = -999999;

    int client_idx = (int)(q1_host_client - q1_svs.clients);
    for (int i = 0; i < q1_svs.maxclients; i++) {
        q1_client_t *cl = &q1_svs.clients[i];
        if (!cl->active) continue;
        SZ_WriteByte(&cl->message, Q1_SVC_UPDATENAME);
        SZ_WriteByte(&cl->message, client_idx);
        SZ_WriteString(&cl->message, "");
        SZ_WriteByte(&cl->message, Q1_SVC_UPDATEFRAGS);
        SZ_WriteByte(&cl->message, client_idx);
        SZ_WriteShort(&cl->message, 0);
        SZ_WriteByte(&cl->message, Q1_SVC_UPDATECOLORS);
        SZ_WriteByte(&cl->message, client_idx);
        SZ_WriteByte(&cl->message, 0);
    }
}

/* =========================================================================
 * Entity baselines & delta serialization (Protocol 15 & FitzQuake 666)
 * ========================================================================= */

static void Q1_SV_CreateBaseline(void)
{
    for (int entnum = 0; entnum < q1_sv.num_edicts; entnum++) {
        q1_edict_t *svent = Q1_EDICT_NUM(entnum);
        if (svent->free) continue;
        if (entnum > q1_svs.maxclients && !svent->v.modelindex) continue;

        VectorCopy(svent->v.origin, svent->baseline.origin);
        VectorCopy(svent->v.angles, svent->baseline.angles);
        svent->baseline.frame = (uint16_t)svent->v.frame;
        svent->baseline.skin = (byte)svent->v.skin;
        if (entnum > 0 && entnum <= q1_svs.maxclients) {
            svent->baseline.colormap = (byte)entnum;
            svent->baseline.modelindex = (uint16_t)Q1_SV_ModelIndex("progs/player.mdl");
        } else {
            svent->baseline.colormap = 0;
            svent->baseline.modelindex = (uint16_t)Q1_SV_ModelIndex(Q1_PR_GetString(svent->v.model));
        }

        const bool is_h2 = H2_SV_IsHexen2Protocol(q1_sv.protocol);
        if (is_h2) {
            byte h2_scale = 0;
            byte h2_df = (byte)Q_clip((int)H2_E_GetFloat(svent, q1_pr.h2_f.drawflags, 0.0f), 0, 255);
            byte h2_al = (byte)Q_clip((int)H2_E_GetFloat(svent, q1_pr.h2_f.abslight, 0.0f), 0, 255);
            if (q1_pr.ofs_scale >= 0) {
                float scf = H2_E_GetFloat(svent, q1_pr.ofs_scale, 0.0f);
                if (scf > 0.0f && fabsf(scf - 1.0f) > 0.01f) {
                    h2_scale = (byte)Q_clip((int)roundf(scf * 100.0f), 1, 255);
                }
            }
            svent->baseline.scale = h2_scale;
            svent->baseline.drawflags = h2_df;
            svent->baseline.abslight = h2_al;

            sizebuf_t *sb = Q1_SV_SignonWriteBuf(48);
            SZ_WriteByte(sb, Q1_SVC_SPAWNBASELINE);
            SZ_WriteShort(sb, entnum);
            SZ_WriteShort(sb, svent->baseline.modelindex);
            SZ_WriteByte(sb, svent->baseline.frame & 255);
            SZ_WriteByte(sb, svent->baseline.colormap);
            SZ_WriteByte(sb, svent->baseline.skin);
            SZ_WriteByte(sb, svent->baseline.scale);
            SZ_WriteByte(sb, svent->baseline.drawflags);
            SZ_WriteByte(sb, svent->baseline.abslight);
            for (int i = 0; i < 3; i++) {
                Q1_MSG_WriteCoord(sb, svent->baseline.origin[i], q1_sv.protocol_flags);
                Q1_MSG_WriteAngle(sb, svent->baseline.angles[i], q1_sv.protocol_flags);
            }
            continue;
        }

        byte alpha = svent->alpha;
        if (q1_pr.ofs_alpha >= 0) {
            q1_eval_t *va = Q1_GetEdictFieldValue(svent, q1_pr.ofs_alpha);
            if (va && va->_float > 0.0f && va->_float < 1.0f) {
                alpha = (byte)Q_clip((int)(va->_float * 254.0f + 1.0f), 1, 255);
            }
        }
        byte scale = svent->scale;
        if (q1_pr.ofs_scale >= 0) {
            q1_eval_t *vs = Q1_GetEdictFieldValue(svent, q1_pr.ofs_scale);
            if (vs && vs->_float > 0.0f && fabsf(vs->_float - 1.0f) > 0.01f) {
                scale = (byte)Q_clip((int)roundf(vs->_float * 16.0f), 1, 255);
            }
        }
        svent->baseline.alpha = alpha;
        svent->baseline.scale = scale;

        uint32_t bits = 0;
        if (q1_sv.protocol != Q1_PROTOCOL_NETQUAKE) {
            if (svent->baseline.modelindex & 0xff00) bits |= Q1_B_LARGEMODEL;
            if (svent->baseline.frame & 0xff00)      bits |= Q1_B_LARGEFRAME;
            if (svent->baseline.alpha && svent->baseline.alpha != Q1_ENTALPHA_OPAQUE) bits |= Q1_B_ALPHA;
            if (q1_sv.protocol == Q1_PROTOCOL_RMQ &&
                (q1_sv.protocol_flags & Q1_PRFL_EDICTSCALE) &&
                svent->baseline.scale && svent->baseline.scale != Q1_ENTSCALE_DEFAULT) {
                bits |= Q1_B_SCALE;
            }
        }

        sizebuf_t *sb = Q1_SV_SignonWriteBuf(48);
        if (bits) {
            SZ_WriteByte(sb, Q1_SVC_SPAWNBASELINE2);
            SZ_WriteShort(sb, entnum);
            SZ_WriteByte(sb, (int)bits);
        } else {
            SZ_WriteByte(sb, Q1_SVC_SPAWNBASELINE);
            SZ_WriteShort(sb, entnum);
        }

        if (bits & Q1_B_LARGEMODEL) SZ_WriteShort(sb, svent->baseline.modelindex);
        else                        SZ_WriteByte(sb, svent->baseline.modelindex & 255);

        if (bits & Q1_B_LARGEFRAME) SZ_WriteShort(sb, svent->baseline.frame);
        else                        SZ_WriteByte(sb, svent->baseline.frame & 255);

        SZ_WriteByte(sb, svent->baseline.colormap);
        SZ_WriteByte(sb, svent->baseline.skin);
        for (int i = 0; i < 3; i++) {
            Q1_MSG_WriteCoord(sb, svent->baseline.origin[i], q1_sv.protocol_flags);
            Q1_MSG_WriteAngle(sb, svent->baseline.angles[i], q1_sv.protocol_flags);
        }
        if (bits & Q1_B_ALPHA) {
            SZ_WriteByte(sb, svent->baseline.alpha);
        }
        if (bits & Q1_B_SCALE) {
            SZ_WriteByte(sb, svent->baseline.scale);
        }
    }
}

static void Q1_SV_WriteClientdataToMessage(q1_edict_t *ent, sizebuf_t *msg)
{
    // Damage flash
    if (ent->v.dmg_take || ent->v.dmg_save) {
        q1_edict_t *other = Q1_PROG_TO_EDICT(ent->v.dmg_inflictor);
        SZ_WriteByte(msg, Q1_SVC_DAMAGE);
        SZ_WriteByte(msg, Q_clip((int)ent->v.dmg_save, 0, 255));
        SZ_WriteByte(msg, Q_clip((int)ent->v.dmg_take, 0, 255));
        for (int i = 0; i < 3; i++) {
            float o = other->v.origin[i] + 0.5f * (other->v.mins[i] + other->v.maxs[i]);
            Q1_MSG_WriteCoord(msg, o, q1_sv.protocol_flags);
        }
        ent->v.dmg_take = 0.0f;
        ent->v.dmg_save = 0.0f;
    }

    // Forced view angle update
    if (ent->v.fixangle) {
        SZ_WriteByte(msg, Q1_SVC_SETANGLE);
        for (int i = 0; i < 3; i++) {
            Q1_MSG_WriteAngle(msg, ent->v.angles[i], q1_sv.protocol_flags);
        }
        ent->v.fixangle = 0.0f;
    }

    if (H2_SV_IsHexen2Protocol(q1_sv.protocol)) {
        uint32_t h2_bits = 0;
        if (ent->v.view_ofs[2] != Q1_DEFAULT_VIEWHEIGHT) h2_bits |= Q1_SU_VIEWHEIGHT;
        if (ent->v.idealpitch)                           h2_bits |= Q1_SU_IDEALPITCH;
        float idealroll = H2_E_GetFloat(ent, q1_pr.h2_f.idealroll, 0.0f);
        if (idealroll != 0.0f)                           h2_bits |= H2_SU_IDEALROLL;

        h2_bits |= Q1_SU_ITEMS;
        if ((int)ent->v.flags & Q1_FL_ONGROUND) h2_bits |= Q1_SU_ONGROUND;
        if (ent->v.waterlevel >= 2.0f)          h2_bits |= Q1_SU_INWATER;
        for (int i = 0; i < 3; i++) {
            if (ent->v.punchangle[i]) h2_bits |= (Q1_SU_PUNCH1 << i);
            if (ent->v.velocity[i])   h2_bits |= (Q1_SU_VELOCITY1 << i);
        }
        int weaponframe = (int)ent->v.weaponframe;
        int armorvalue  = (int)ent->v.armorvalue;
        int weaponmodel = Q1_SV_ModelIndex(Q1_PR_GetString(ent->v.weaponmodel));
        h2_bits |= Q1_SU_WEAPONFRAME | Q1_SU_ARMOR | Q1_SU_WEAPON;

        SZ_WriteByte(msg, Q1_SVC_CLIENTDATA);
        SZ_WriteShort(msg, (int)(h2_bits & 0xffffu));
        if (h2_bits & Q1_SU_VIEWHEIGHT) SZ_WriteByte(msg, (int)ent->v.view_ofs[2] & 0xff);
        if (h2_bits & Q1_SU_IDEALPITCH) SZ_WriteByte(msg, (int)ent->v.idealpitch & 0xff);
        if (h2_bits & H2_SU_IDEALROLL)  SZ_WriteByte(msg, (int)idealroll & 0xff);
        for (int i = 0; i < 3; i++) {
            if (h2_bits & (Q1_SU_PUNCH1 << i))    SZ_WriteByte(msg, (int)ent->v.punchangle[i] & 0xff);
            if (h2_bits & (Q1_SU_VELOCITY1 << i)) SZ_WriteByte(msg, (int)(ent->v.velocity[i] / 16.0f) & 0xff);
        }
        SZ_WriteLong(msg, (int32_t)ent->v.items);
        if (h2_bits & Q1_SU_WEAPONFRAME) SZ_WriteByte(msg, weaponframe & 0xff);
        if (h2_bits & Q1_SU_ARMOR)       SZ_WriteByte(msg, armorvalue & 0xff);
        if (h2_bits & Q1_SU_WEAPON)      SZ_WriteShort(msg, weaponmodel & 0xffff);
        return;
    }

    uint32_t bits = 0;
    if (ent->v.view_ofs[2] != Q1_DEFAULT_VIEWHEIGHT) bits |= Q1_SU_VIEWHEIGHT;
    if (ent->v.idealpitch)                           bits |= Q1_SU_IDEALPITCH;

    // Combine items + Hipnotic/Rogue items2 or serverflags into 32-bit items word
    uint32_t items = (uint32_t)(int32_t)ent->v.items;
    if (q1_pr.ofs_items2 >= 0) {
        q1_eval_t *v2 = Q1_GetEdictFieldValue(ent, q1_pr.ofs_items2);
        if (v2) {
            items |= ((uint32_t)(int32_t)v2->_float) << 23;
        }
    } else {
        items |= ((uint32_t)(int32_t)q1_pr.global_struct->serverflags) << 28;
    }
    bits |= Q1_SU_ITEMS;

    if ((int)ent->v.flags & Q1_FL_ONGROUND) bits |= Q1_SU_ONGROUND;
    if (ent->v.waterlevel >= 2.0f)          bits |= Q1_SU_INWATER;

    for (int i = 0; i < 3; i++) {
        if (ent->v.punchangle[i]) bits |= (Q1_SU_PUNCH1 << i);
        if (ent->v.velocity[i])   bits |= (Q1_SU_VELOCITY1 << i);
    }

    int weaponframe = (int)ent->v.weaponframe;
    int armorvalue  = (int)ent->v.armorvalue;
    int weaponmodel = Q1_SV_ModelIndex(Q1_PR_GetString(ent->v.weaponmodel));

    if (weaponframe) bits |= Q1_SU_WEAPONFRAME;
    if (armorvalue)  bits |= Q1_SU_ARMOR;
    bits |= Q1_SU_WEAPON;

    byte weaponalpha = Q1_ENTALPHA_DEFAULT;
    if (q1_sv.protocol != Q1_PROTOCOL_NETQUAKE) {
        if (q1_pr.ofs_alpha >= 0) {
            q1_eval_t *va = Q1_GetEdictFieldValue(ent, q1_pr.ofs_alpha);
            if (va && va->_float > 0.0f && va->_float < 1.0f) {
                weaponalpha = (byte)Q_clip((int)(va->_float * 254.0f + 1.0f), 1, 255);
            }
        }
        if (weaponmodel & 0xff00) bits |= Q1_SU_WEAPON2;
        if (weaponframe & 0xff00) bits |= Q1_SU_WEAPONFRAME2;
        if (weaponalpha != Q1_ENTALPHA_DEFAULT && weaponalpha != Q1_ENTALPHA_OPAQUE) {
            bits |= Q1_SU_WEAPONALPHA;
        }
        if (bits >= 65536u)       bits |= Q1_SU_EXTEND1;
        if (bits >= 16777216u)    bits |= Q1_SU_EXTEND2;
    }

    SZ_WriteByte(msg, Q1_SVC_CLIENTDATA);
    SZ_WriteShort(msg, (int)(bits & 0xffffu));
    if (bits & Q1_SU_EXTEND1) SZ_WriteByte(msg, (int)((bits >> 16) & 0xffu));
    if (bits & Q1_SU_EXTEND2) SZ_WriteByte(msg, (int)((bits >> 24) & 0xffu));

    if (bits & Q1_SU_VIEWHEIGHT) SZ_WriteByte(msg, (int)ent->v.view_ofs[2] & 0xff);
    if (bits & Q1_SU_IDEALPITCH) SZ_WriteByte(msg, (int)ent->v.idealpitch & 0xff);

    for (int i = 0; i < 3; i++) {
        if (bits & (Q1_SU_PUNCH1 << i))    SZ_WriteByte(msg, (int)ent->v.punchangle[i] & 0xff);
        if (bits & (Q1_SU_VELOCITY1 << i)) SZ_WriteByte(msg, (int)(ent->v.velocity[i] / 16.0f) & 0xff);
    }

    SZ_WriteLong(msg, (int32_t)items);

    if (bits & Q1_SU_WEAPONFRAME) SZ_WriteByte(msg, weaponframe & 0xff);
    if (bits & Q1_SU_ARMOR)       SZ_WriteByte(msg, armorvalue & 0xff);
    if (bits & Q1_SU_WEAPON)      SZ_WriteByte(msg, weaponmodel & 0xff);

    SZ_WriteShort(msg, (int)ent->v.health);
    SZ_WriteByte(msg, Q_clip((int)ent->v.currentammo, 0, 255));
    SZ_WriteByte(msg, Q_clip((int)ent->v.ammo_shells, 0, 255));
    SZ_WriteByte(msg, Q_clip((int)ent->v.ammo_nails, 0, 255));
    SZ_WriteByte(msg, Q_clip((int)ent->v.ammo_rockets, 0, 255));
    SZ_WriteByte(msg, Q_clip((int)ent->v.ammo_cells, 0, 255));

    if (Q1_IsHipnotic() || Q1_IsRogue()) {
        int active_bit = 0;
        for (int i = 0; i < 32; i++) {
            if (((uint32_t)(int32_t)ent->v.weapon) & (1u << i)) {
                active_bit = i;
                break;
            }
        }
        SZ_WriteByte(msg, active_bit);
    } else {
        SZ_WriteByte(msg, (int)ent->v.weapon & 0xff);
    }

    if (bits & Q1_SU_WEAPON2)      SZ_WriteByte(msg, (weaponmodel >> 8) & 0xff);
    if (bits & Q1_SU_WEAPONFRAME2) SZ_WriteByte(msg, (weaponframe >> 8) & 0xff);
    if (bits & Q1_SU_WEAPONALPHA)  SZ_WriteByte(msg, weaponalpha);

    /* Propagate optional QuakeC weaponskin field via standard Q1_SVC_UPDATESTAT (#99) */
    if (q1_pr.ofs_weaponskin >= 0 && q1_host_client) {
        q1_eval_t *ws = Q1_GetEdictFieldValue(ent, q1_pr.ofs_weaponskin);
        int wskin = ws ? max(0, (int)ws->_float) : 0;
        if (wskin != q1_host_client->last_weaponskin) {
            q1_host_client->last_weaponskin = wskin;
            SZ_WriteByte(msg, Q1_SVC_UPDATESTAT);
            SZ_WriteByte(msg, Q1_STAT_WEAPONSKIN);
            SZ_WriteLong(msg, wskin);
        }
    }
}

void H2_SV_WriteInventoryUpdate(q1_client_t *cl, sizebuf_t *msg, bool force_all)
{
    if (!cl || !cl->edict || !msg) return;
    const q1_edict_t *ent = cl->edict;

    int cur[46];
    memset(cur, 0, sizeof(cur));
    cur[0]  = (int)ent->v.health;
    cur[1]  = (int)H2_E_GetFloat(ent, q1_pr.h2_f.level, 1.0f);
    cur[2]  = (int)H2_E_GetFloat(ent, q1_pr.h2_f.intelligence, 0.0f);
    cur[3]  = (int)H2_E_GetFloat(ent, q1_pr.h2_f.wisdom, 0.0f);
    cur[4]  = (int)H2_E_GetFloat(ent, q1_pr.h2_f.strength, 0.0f);
    cur[5]  = (int)H2_E_GetFloat(ent, q1_pr.h2_f.dexterity, 0.0f);
    cur[6]  = (int)ent->v.weapon;
    cur[7]  = (int)H2_E_GetFloat(ent, q1_pr.h2_f.bluemana, 0.0f);
    cur[8]  = (int)H2_E_GetFloat(ent, q1_pr.h2_f.greenmana, 0.0f);
    cur[9]  = (int)H2_E_GetFloat(ent, q1_pr.h2_f.experience, 0.0f);
    for (int i = 0; i < H2_NUM_ARTIFACTS; i++) {
        cur[10 + i] = (int)H2_E_GetFloat(ent, q1_pr.h2_f.cnt_artifacts[i], 0.0f);
    }
    cur[25] = (int)H2_E_GetFloat(ent, q1_pr.h2_f.artifact_active, 0.0f);
    cur[26] = (int)H2_E_GetFloat(ent, q1_pr.h2_f.artifact_low, 0.0f);
    cur[27] = (int)ent->v.movetype;
    cur[28] = (int)H2_E_GetFloat(ent, q1_pr.h2_f.cameramode, 0.0f);
    cur[29] = (int)(H2_E_GetFloat(ent, q1_pr.h2_f.hasted, 1.0f) * 100.0f);
    cur[30] = (int)H2_E_GetFloat(ent, q1_pr.h2_f.inventory, 0.0f);
    cur[31] = (int)H2_E_GetFloat(ent, q1_pr.h2_f.rings_active, 0.0f);

    cur[32] = (int)H2_E_GetFloat(ent, q1_pr.h2_f.rings_low, 0.0f);
    for (int i = 0; i < 4; i++) {
        cur[33 + i] = (int)H2_E_GetFloat(ent, q1_pr.h2_f.armor[i], 0.0f);
        cur[37 + i] = (int)H2_E_GetFloat(ent, q1_pr.h2_f.ring_t[i], 0.0f);
    }
    cur[41] = (int)ent->v.max_health;
    cur[42] = (int)H2_E_GetFloat(ent, q1_pr.h2_f.max_mana, 100.0f);
    cur[43] = (int)ent->v.flags;
    cur[44] = (int)q1_pr.h2_info_plaque[0];
    cur[45] = (int)q1_pr.h2_info_plaque[1];

    uint32_t sc1 = 0, sc2 = 0;
    for (int i = 0; i < 32; i++) {
        if (force_all || !cl->h2_inv_init || cl->h2_last_inv[i] != cur[i]) {
            sc1 |= (1u << i);
        }
    }
    for (int i = 0; i < 9; i++) { /* rings_low + 4 armor + 4 ring_t */
        if (force_all || !cl->h2_inv_init || cl->h2_last_inv[32 + i] != cur[32 + i]) {
            sc2 |= (1u << i);
        }
    }
    const char *puz_str[8];
    for (int i = 0; i < 8; i++) {
        puz_str[i] = H2_E_GetString(ent, q1_pr.h2_f.puzzle_inv[i]);
        if (!puz_str[i]) puz_str[i] = "";
        if (force_all || !cl->h2_inv_init || strcmp(cl->h2_last_puzzles[i], puz_str[i]) != 0) {
            sc2 |= (1u << (11 + i));
        }
    }
    if (force_all || !cl->h2_inv_init || cl->h2_last_inv[41] != cur[41]) sc2 |= (1u << 19);
    if (force_all || !cl->h2_inv_init || cl->h2_last_inv[42] != cur[42]) sc2 |= (1u << 20);
    if (force_all || !cl->h2_inv_init || cl->h2_last_inv[43] != cur[43]) sc2 |= (1u << 21);
    if (force_all || !cl->h2_inv_init || cl->h2_last_inv[44] != cur[44]) sc2 |= (1u << 22);
    if (force_all || !cl->h2_inv_init || cl->h2_last_inv[45] != cur[45]) sc2 |= (1u << 23);

    if (!sc1 && !sc2) {
        return;
    }

    byte test = 0;
    if (sc1 & 0x000000ffu) test |= (1u << 0);
    if (sc1 & 0x0000ff00u) test |= (1u << 1);
    if (sc1 & 0x00ff0000u) test |= (1u << 2);
    if (sc1 & 0xff000000u) test |= (1u << 3);
    if (sc2 & 0x000000ffu) test |= (1u << 4);
    if (sc2 & 0x0000ff00u) test |= (1u << 5);
    if (sc2 & 0x00ff0000u) test |= (1u << 6);
    if (sc2 & 0xff000000u) test |= (1u << 7);

    SZ_WriteByte(msg, H2_SVC_UPDATE_INV);
    SZ_WriteByte(msg, test);
    if (test & (1u << 0)) SZ_WriteByte(msg, (int)((sc1 >> 0) & 0xffu));
    if (test & (1u << 1)) SZ_WriteByte(msg, (int)((sc1 >> 8) & 0xffu));
    if (test & (1u << 2)) SZ_WriteByte(msg, (int)((sc1 >> 16) & 0xffu));
    if (test & (1u << 3)) SZ_WriteByte(msg, (int)((sc1 >> 24) & 0xffu));
    if (test & (1u << 4)) SZ_WriteByte(msg, (int)((sc2 >> 0) & 0xffu));
    if (test & (1u << 5)) SZ_WriteByte(msg, (int)((sc2 >> 8) & 0xffu));
    if (test & (1u << 6)) SZ_WriteByte(msg, (int)((sc2 >> 16) & 0xffu));
    if (test & (1u << 7)) SZ_WriteByte(msg, (int)((sc2 >> 24) & 0xffu));

    if (sc1 & (1u <<  0)) SZ_WriteShort(msg, cur[0]);
    for (int i = 1; i <= 8; i++) {
        if (sc1 & (1u << i)) SZ_WriteByte(msg, cur[i] & 0xff);
    }
    if (sc1 & (1u <<  9)) SZ_WriteLong(msg, cur[9]);
    for (int i = 10; i <= 24; i++) {
        if (sc1 & (1u << i)) SZ_WriteByte(msg, cur[i] & 0xff);
    }
    if (sc1 & (1u << 25)) Q1_MSG_WriteFloat(msg, (float)cur[25]);
    if (sc1 & (1u << 26)) Q1_MSG_WriteFloat(msg, (float)cur[26]);
    if (sc1 & (1u << 27)) SZ_WriteByte(msg, cur[27] & 0xff);
    if (sc1 & (1u << 28)) SZ_WriteByte(msg, cur[28] & 0xff);
    if (sc1 & (1u << 29)) Q1_MSG_WriteFloat(msg, (float)cur[29] * 0.01f);
    if (sc1 & (1u << 30)) SZ_WriteByte(msg, cur[30] & 0xff);
    if (sc1 & (1u << 31)) Q1_MSG_WriteFloat(msg, (float)cur[31]);

    if (sc2 & (1u <<  0)) Q1_MSG_WriteFloat(msg, (float)cur[32]);
    for (int i = 1; i <= 8; i++) {
        if (sc2 & (1u << i)) SZ_WriteByte(msg, cur[32 + i] & 0xff);
    }
    for (int i = 0; i < 8; i++) {
        if (sc2 & (1u << (11 + i))) {
            SZ_WriteString(msg, puz_str[i]);
            Q_strlcpy(cl->h2_last_puzzles[i], puz_str[i], sizeof(cl->h2_last_puzzles[i]));
        }
    }
    if (sc2 & (1u << 19)) SZ_WriteShort(msg, cur[41]);
    if (sc2 & (1u << 20)) SZ_WriteByte(msg, cur[42] & 0xff);
    if (sc2 & (1u << 21)) Q1_MSG_WriteFloat(msg, (float)cur[43]);
    if (sc2 & (1u << 22)) SZ_WriteLong(msg, cur[44]);
    if (sc2 & (1u << 23)) SZ_WriteLong(msg, cur[45]);

    memcpy(cl->h2_last_inv, cur, sizeof(cur));
    cl->h2_inv_init = true;
}

static void H2_SV_WriteEntitiesToClient(q1_edict_t *clent, sizebuf_t *msg,
                                        const byte *pvs, size_t max_entity_bytes)
{
    static byte h2_frame_seq = 0;
    SZ_WriteByte(msg, H2_SVC_REFERENCE);
    SZ_WriteByte(msg, 0);
    SZ_WriteByte(msg, ++h2_frame_seq);

    const size_t max_datagram_sz = (max_entity_bytes > 0 && max_entity_bytes < (Q1_MAX_DATAGRAM - 64))
                                       ? max_entity_bytes
                                       : (Q1_MAX_DATAGRAM - 64);
    for (int e = 1; e < q1_sv.num_edicts; e++) {
        q1_edict_t *ent = Q1_EDICT_NUM(e);
        if (ent->free) continue;
        if (ent != clent && (!ent->v.modelindex || !*Q1_PR_GetString(ent->v.model))) continue;
        int effects = (int)ent->v.effects;
        if (ent != clent && (effects & H2_EF_NODRAW)) continue;

        if (ent != clent && pvs && ent->num_leafs > 0 && ent->num_leafs < Q1_MAX_ENT_LEAFS) {
            bool visible = false;
            for (int i = 0; i < ent->num_leafs; i++) {
                if (Q_IsBitSet(pvs, ent->leafnums[i])) {
                    visible = true;
                    break;
                }
            }
            if (!visible) continue;
        }
        if (msg->cursize >= max_datagram_sz) break;

        int modelidx = (int)ent->v.modelindex;
        int frame    = (int)ent->v.frame;
        int colormap = (int)ent->v.colormap;
        int skin     = (int)ent->v.skin;
        byte drawflags = (byte)Q_clip((int)H2_E_GetFloat(ent, q1_pr.h2_f.drawflags, 0.0f), 0, 255);
        byte abslight  = (byte)Q_clip((int)H2_E_GetFloat(ent, q1_pr.h2_f.abslight, 0.0f), 0, 255);
        byte h2_scale  = 0;
        if (q1_pr.ofs_scale >= 0) {
            float scf = H2_E_GetFloat(ent, q1_pr.ofs_scale, 0.0f);
            if (scf > 0.0f && fabsf(scf - 1.0f) > 0.01f) {
                h2_scale = (byte)Q_clip((int)roundf(scf * 100.0f), 1, 255);
            }
        }

        uint32_t bits = 0;
        for (int i = 0; i < 3; i++) {
            float miss = ent->v.origin[i] - ent->baseline.origin[i];
            if (miss < -0.1f || miss > 0.1f) bits |= (H2_U_ORIGIN1 << i);
        }
        if (ent->v.angles[0] != ent->baseline.angles[0]) bits |= H2_U_ANGLE1;
        if (ent->v.angles[1] != ent->baseline.angles[1]) bits |= H2_U_ANGLE2;
        if (ent->v.angles[2] != ent->baseline.angles[2]) bits |= H2_U_ANGLE3;
        if (ent->v.movetype == Q1_MOVETYPE_STEP)         bits |= H2_U_NOLERP;
        if (ent->baseline.modelindex != modelidx)        bits |= H2_U_MODEL;
        if (ent->baseline.frame != frame)                bits |= H2_U_FRAME;
        if (ent->baseline.colormap != colormap)          bits |= H2_U_COLORMAP;
        if (ent->baseline.skin != skin || ent->baseline.drawflags != drawflags) bits |= H2_U_SKIN;
        if ((ent->baseline.effects & 0xff) != (effects & 0xff)) bits |= H2_U_EFFECTS;
        if (ent->baseline.scale != h2_scale || ent->baseline.abslight != abslight) bits |= H2_U_SCALE;
        if (e >= 256) bits |= H2_U_LONGENTITY;

        if (bits >= 65536u) bits |= H2_U_EVENMORE;
        if (bits >= 256u)   bits |= H2_U_MOREBITS;

        SZ_WriteByte(msg, (int)(bits | H2_U_SIGNAL));
        if (bits & H2_U_MOREBITS) SZ_WriteByte(msg, (int)((bits >> 8) & 0xffu));
        if (bits & H2_U_EVENMORE) SZ_WriteByte(msg, (int)((bits >> 16) & 0xffu));
        if (bits & H2_U_LONGENTITY) SZ_WriteShort(msg, e);
        else                        SZ_WriteByte(msg, e & 0xff);

        if (bits & H2_U_MODEL)    SZ_WriteShort(msg, modelidx & 0xffff);
        if (bits & H2_U_FRAME)    SZ_WriteByte(msg, frame & 0xff);
        if (bits & H2_U_COLORMAP) SZ_WriteByte(msg, colormap & 0xff);
        if (bits & H2_U_SKIN) {
            SZ_WriteByte(msg, skin & 0xff);
            SZ_WriteByte(msg, drawflags);
        }
        if (bits & H2_U_EFFECTS)  SZ_WriteByte(msg, effects & 0xff);
        if (bits & H2_U_ORIGIN1)  Q1_MSG_WriteCoord(msg, ent->v.origin[0], q1_sv.protocol_flags);
        if (bits & H2_U_ANGLE1)   Q1_MSG_WriteAngle(msg, ent->v.angles[0], q1_sv.protocol_flags);
        if (bits & H2_U_ORIGIN2)  Q1_MSG_WriteCoord(msg, ent->v.origin[1], q1_sv.protocol_flags);
        if (bits & H2_U_ANGLE2)   Q1_MSG_WriteAngle(msg, ent->v.angles[1], q1_sv.protocol_flags);
        if (bits & H2_U_ORIGIN3)  Q1_MSG_WriteCoord(msg, ent->v.origin[2], q1_sv.protocol_flags);
        if (bits & H2_U_ANGLE3)   Q1_MSG_WriteAngle(msg, ent->v.angles[2], q1_sv.protocol_flags);
        if (bits & H2_U_SCALE) {
            SZ_WriteByte(msg, h2_scale);
            SZ_WriteByte(msg, abslight);
        }
    }

    SZ_WriteByte(msg, H2_SVC_CLEAR_EDICTS);
    SZ_WriteByte(msg, 0);
}

static void Q1_SV_WriteEntityUpdate(int e, q1_edict_t *ent, sizebuf_t *msg)
{
    uint32_t bits = 0;
    for (int i = 0; i < 3; i++) {
        float miss = ent->v.origin[i] - ent->baseline.origin[i];
        if (miss < -0.1f || miss > 0.1f) bits |= (Q1_U_ORIGIN1 << i);
    }

    if (ent->v.angles[0] != ent->baseline.angles[0]) bits |= Q1_U_ANGLE1;
    if (ent->v.angles[1] != ent->baseline.angles[1]) bits |= Q1_U_ANGLE2;
    if (ent->v.angles[2] != ent->baseline.angles[2]) bits |= Q1_U_ANGLE3;
    if (ent->v.movetype == Q1_MOVETYPE_STEP)         bits |= Q1_U_NOLERP;

    int modelidx = (int)ent->v.modelindex;
    int frame    = (int)ent->v.frame;
    int colormap = (int)ent->v.colormap;
    int skin     = (int)ent->v.skin;
    int effects  = (int)ent->v.effects;
    if (effects & Q1_EF_NODRAW) {
        return;
    }

    // Check optional progs.dat alpha, scale, colormod, and glow fields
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
    byte colormod[3] = { 0, 0, 0 };
    if (q1_pr.ofs_colormod >= 0 && q1_pr.ofs_colormod + 2 < q1_pr.progs->entityfields) {
        q1_eval_t *vc = Q1_GetEdictFieldValue(ent, q1_pr.ofs_colormod);
        if (vc && (vc->vector[0] > 0.0f || vc->vector[1] > 0.0f || vc->vector[2] > 0.0f)) {
            for (int k = 0; k < 3; k++) {
                colormod[k] = (byte)Q_clip((int)roundf(vc->vector[k] * 128.0f), 1, 255);
            }
        }
    }
    byte glow_size = 0, glow_color = 0;
    if (q1_pr.ofs_glow_size >= 0) {
        q1_eval_t *vg = Q1_GetEdictFieldValue(ent, q1_pr.ofs_glow_size);
        if (vg && vg->_float > 0.0f) {
            glow_size = (byte)Q_clip((int)roundf(vg->_float * 0.25f), 1, 255);
            if (q1_pr.ofs_glow_color >= 0) {
                q1_eval_t *vgc = Q1_GetEdictFieldValue(ent, q1_pr.ofs_glow_color);
                if (vgc) glow_color = (byte)Q_clip((int)vgc->_float, 0, 255);
            }
        }
    }

    if (ent->baseline.colormap != colormap)   bits |= Q1_U_COLORMAP;
    if (ent->baseline.skin != skin)           bits |= Q1_U_SKIN;
    if (ent->baseline.frame != frame)         bits |= Q1_U_FRAME;
    if ((ent->baseline.effects & 0xff) != (effects & 0xff)) bits |= Q1_U_EFFECTS;
    if (ent->baseline.modelindex != modelidx) bits |= Q1_U_MODEL;

    if (e >= 256) bits |= Q1_U_LONGENTITY;

    byte lerpfinish_byte = 0;
    if (q1_sv.protocol != Q1_PROTOCOL_NETQUAKE) {
        if (ent->baseline.alpha != alpha) bits |= Q1_U_ALPHA;
        if (ent->v.nextthink > 0.0f) {
            float lf_dt = ent->v.nextthink - (float)q1_sv.time;
            if (lf_dt > 0.0f && lf_dt < 1.0f &&
                (ent->v.movetype == Q1_MOVETYPE_STEP || fabsf(lf_dt - 0.1f) > 0.005f)) {
                int lf_enc = (int)roundf(lf_dt * 255.0f);
                if (lf_enc > 0 && lf_enc < 255) {
                    lerpfinish_byte = (byte)lf_enc;
                    bits |= Q1_U_LERPFINISH;
                }
            }
        }
        if (q1_sv.protocol == Q1_PROTOCOL_RMQ) {
            if ((q1_sv.protocol_flags & Q1_PRFL_EDICTSCALE) &&
                ent->baseline.scale != scale) {
                bits |= Q1_U_SCALE;
            }
            if ((effects >> 8) & 0xff) {
                bits |= Q1_U_EFFECTS2;
            }
            if (colormod[0] || colormod[1] || colormod[2]) {
                bits |= Q1_U_COLORMOD;
            }
            if (glow_size) {
                bits |= Q1_U_GLOW;
            }
        }
        if ((bits & Q1_U_FRAME) && (frame & 0xff00)) bits |= Q1_U_FRAME2;
        if ((bits & Q1_U_MODEL) && (modelidx & 0xff00)) bits |= Q1_U_MODEL2;
        if (bits >= (1u << 24)) bits |= Q1_U_EXTEND2;
        if (bits >= 65536u) bits |= Q1_U_EXTEND1;
    }

    if (bits >= 256u) bits |= Q1_U_MOREBITS;

    SZ_WriteByte(msg, (int)(bits | Q1_U_SIGNAL));
    if (bits & Q1_U_MOREBITS) SZ_WriteByte(msg, (int)((bits >> 8) & 0xffu));
    if (bits & Q1_U_EXTEND1)  SZ_WriteByte(msg, (int)((bits >> 16) & 0xffu));
    if (bits & Q1_U_EXTEND2)  SZ_WriteByte(msg, (int)((bits >> 24) & 0xffu));

    if (bits & Q1_U_LONGENTITY) SZ_WriteShort(msg, e);
    else                        SZ_WriteByte(msg, e & 0xff);

    if (bits & Q1_U_MODEL)    SZ_WriteByte(msg, modelidx & 0xff);
    if (bits & Q1_U_FRAME)    SZ_WriteByte(msg, frame & 0xff);
    if (bits & Q1_U_COLORMAP) SZ_WriteByte(msg, colormap & 0xff);
    if (bits & Q1_U_SKIN)     SZ_WriteByte(msg, skin & 0xff);
    if (bits & Q1_U_EFFECTS)  SZ_WriteByte(msg, effects & 0xff);

    if (bits & Q1_U_ORIGIN1) Q1_MSG_WriteCoord(msg, ent->v.origin[0], q1_sv.protocol_flags);
    if (bits & Q1_U_ANGLE1)  Q1_MSG_WriteAngle(msg, ent->v.angles[0], q1_sv.protocol_flags);
    if (bits & Q1_U_ORIGIN2) Q1_MSG_WriteCoord(msg, ent->v.origin[1], q1_sv.protocol_flags);
    if (bits & Q1_U_ANGLE2)  Q1_MSG_WriteAngle(msg, ent->v.angles[1], q1_sv.protocol_flags);
    if (bits & Q1_U_ORIGIN3) Q1_MSG_WriteCoord(msg, ent->v.origin[2], q1_sv.protocol_flags);
    if (bits & Q1_U_ANGLE3)  Q1_MSG_WriteAngle(msg, ent->v.angles[2], q1_sv.protocol_flags);

    if (bits & Q1_U_ALPHA)      SZ_WriteByte(msg, alpha);
    if (bits & Q1_U_SCALE)      SZ_WriteByte(msg, scale);
    if (bits & Q1_U_FRAME2)     SZ_WriteByte(msg, (frame >> 8) & 0xff);
    if (bits & Q1_U_MODEL2)     SZ_WriteByte(msg, (modelidx >> 8) & 0xff);
    if (bits & Q1_U_LERPFINISH) SZ_WriteByte(msg, lerpfinish_byte);
    if (bits & Q1_U_EFFECTS2)   SZ_WriteByte(msg, (effects >> 8) & 0xff);
    if (bits & Q1_U_COLORMOD) {
        SZ_WriteByte(msg, colormod[0]);
        SZ_WriteByte(msg, colormod[1]);
        SZ_WriteByte(msg, colormod[2]);
    }
    if (bits & Q1_U_GLOW) {
        SZ_WriteByte(msg, glow_size);
        SZ_WriteByte(msg, glow_color);
    }
}

static bool Q1_SV_EntityInPVS(const q1_edict_t *ent, const q1_edict_t *clent, const byte *pvs)
{
    if (ent == clent || !pvs || ent->num_leafs <= 0 || ent->num_leafs >= Q1_MAX_ENT_LEAFS) {
        return true;
    }
    for (int i = 0; i < ent->num_leafs; i++) {
        if (Q_IsBitSet(pvs, ent->leafnums[i])) {
            return true;
        }
    }
    return false;
}

static void Q1_SV_WriteEntitiesToClient(q1_client_t *client, sizebuf_t *msg,
                                        const byte *pvs, size_t max_entity_bytes)
{
    q1_edict_t *clent = client->edict;
    if (H2_SV_IsHexen2Protocol(q1_sv.protocol)) {
        H2_SV_WriteEntitiesToClient(clent, msg, pvs, max_entity_bytes);
        return;
    }
    const size_t max_ent_record = 48;

    /* Pass 1: always prioritize active player entities (1..maxclients) */
    int first_world = q1_svs.maxclients + 1;
    int player_limit = min(q1_svs.maxclients, q1_sv.num_edicts - 1);
    for (int e = 1; e <= player_limit; e++) {
        q1_edict_t *ent = Q1_EDICT_NUM(e);
        if (ent->free) continue;
        if (!ent->v.modelindex || !*Q1_PR_GetString(ent->v.model)) continue;
        if (!Q1_SV_EntityInPVS(ent, clent, pvs)) continue;
        if (msg->cursize + max_ent_record > max_entity_bytes) {
            return;
        }
        Q1_SV_WriteEntityUpdate(e, ent, msg);
    }

    /* Pass 2: round-robin world entities so dense maps never permanently starve high-index edicts */
    int world_count = q1_sv.num_edicts - first_world;
    if (world_count <= 0) {
        client->last_ent_cursor = 0;
        return;
    }

    int start_off = client->last_ent_cursor;
    if (start_off < 0 || start_off >= world_count) {
        start_off = 0;
    }

    for (int step = 0; step < world_count; step++) {
        int off = (start_off + step) % world_count;
        int e = first_world + off;
        q1_edict_t *ent = Q1_EDICT_NUM(e);
        if (ent->free) continue;
        if (!ent->v.modelindex || !*Q1_PR_GetString(ent->v.model)) continue;
        if (!Q1_SV_EntityInPVS(ent, clent, pvs)) continue;

        if (msg->cursize + max_ent_record > max_entity_bytes) {
            client->last_ent_cursor = off;
            return;
        }
        Q1_SV_WriteEntityUpdate(e, ent, msg);
    }

    client->last_ent_cursor = 0;
}

static void Q1_SV_BuildClientSounds(q1_edict_t *clent, const vec3_t vieworg,
                                    const byte *pvs, sizebuf_t *out_sounds)
{
    int client_ent = clent ? Q1_NUM_FOR_EDICT(clent) : -1;
    for (int i = 0; i < q1_sv.num_pending_sounds; i++) {
        const q1_pending_sound_t *ps = &q1_sv.pending_sounds[i];
        bool keep = (ps->attenuation <= 0.0f) || (ps->ent == client_ent);
        if (!keep) {
            float dist = VectorDistance(vieworg, ps->origin);
            float max_audible = (1000.0f / ps->attenuation) + 512.0f;
            if (dist <= max_audible) {
                if (!pvs || ps->cluster < 0 || dist <= 512.0f || Q_IsBitSet(pvs, ps->cluster)) {
                    keep = true;
                }
            }
        }
        if (keep) {
            Q1_SV_WriteSoundToMsg(out_sounds, ps->ent, ps->channel, ps->sound_num,
                                  ps->volume, ps->attenuation, ps->origin);
        }
    }
}

static bool Q1_SV_SendClientDatagram(q1_client_t *client)
{
    static byte buf[Q1_MAX_DATAGRAM];
    sizebuf_t msg;
    size_t maxsz = (q1_sv.protocol == Q1_PROTOCOL_NETQUAKE) ? Q1_NQ_MAX_DATAGRAM : sizeof(buf);
    SZ_InitWrite(&msg, buf, maxsz);

    SZ_WriteByte(&msg, Q1_SVC_TIME);
    Q1_MSG_WriteFloat(&msg, (float)q1_sv.time);

    Q1_SV_WriteClientdataToMessage(client->edict, &msg);

    if (H2_SV_IsHexen2Protocol(q1_sv.protocol)) {
        H2_SV_WriteInventoryUpdate(client, &msg, false);
    }

    /* Emit custom CSQC stats (addstat #232) on FitzQuake 666 / RMQ 999 */
    if (!H2_SV_IsHexen2Protocol(q1_sv.protocol) && q1_sv.protocol != Q1_PROTOCOL_NETQUAKE && client->edict && q1_pr.progs) {
        const float *ef = (const float *)&client->edict->v;
        for (int s = 32; s < Q1_MAX_CL_STATS; s++) {
            const q1_custom_stat_t *cs = &q1_sv.custom_stats[s];
            if (cs->type != 2 && cs->type != 8) continue;
            if (cs->field_ofs < 0 || cs->field_ofs >= q1_pr.progs->entityfields) continue;
            int val = (int)ef[cs->field_ofs];
            if (!client->custom_stats_init || client->last_custom_stats[s] != val) {
                if (msg.cursize + 6 < msg.maxsize) {
                    SZ_WriteByte(&msg, Q1_SVC_UPDATESTAT);
                    SZ_WriteByte(&msg, s);
                    SZ_WriteLong(&msg, val);
                    client->last_custom_stats[s] = val;
                }
            }
        }
        client->custom_stats_init = true;
    }

    vec3_t vieworg;
    VectorAdd(client->edict->v.origin, client->edict->v.view_ofs, vieworg);
    const byte *pvs = NULL;
    if (q1_sv.worldmodel && q1_sv.worldmodel->nodes) {
        const mleaf_t *leaf = BSP_PointLeaf(q1_sv.worldmodel->nodes, vieworg);
        if (leaf && leaf->cluster >= 0) {
            pvs = BSP_GetPvs(q1_sv.worldmodel, leaf->cluster);
        }
    }

    /* Filter per-client sounds by PVS/distance and reserve datagram headroom so
     * dense maps never silently drop svc_sound / svc_temp_entity / svc_particle. */
    static byte snd_buf[4096];
    sizebuf_t client_sounds;
    size_t snd_cap = min(sizeof(snd_buf), maxsz / 2);
    SZ_InitWrite(&client_sounds, snd_buf, snd_cap);
    Q1_SV_BuildClientSounds(client->edict, vieworg, pvs, &client_sounds);

    size_t desired_reserved = client_sounds.cursize + q1_sv.datagram.cursize;
    size_t max_reserved = maxsz / 2;
    size_t reserved = min(desired_reserved, max_reserved);
    size_t entity_budget = (maxsz > reserved) ? (maxsz - reserved) : msg.cursize;
    if (entity_budget < msg.cursize) {
        entity_budget = msg.cursize;
    }

    Q1_SV_WriteEntitiesToClient(client, &msg, pvs, entity_budget);

    if (client_sounds.cursize > 0 && msg.cursize + client_sounds.cursize <= msg.maxsize) {
        SZ_Write(&msg, client_sounds.data, client_sounds.cursize);
    }
    if (q1_sv.datagram.cursize > 0 && msg.cursize + q1_sv.datagram.cursize <= msg.maxsize) {
        SZ_Write(&msg, q1_sv.datagram.data, q1_sv.datagram.cursize);
    }

    if (Q1_NET_SendUnreliableMessage(client->netconnection, &msg) == -1) {
        Q1_SV_DropClient(true);
        return false;
    }
    return true;
}

static void Q1_SV_UpdateToReliableMessages(void)
{
    for (int i = 0; i < q1_svs.maxclients; i++) {
        q1_client_t *cl = &q1_svs.clients[i];
        if (!cl->active || !cl->edict) continue;
        int frags = (int)cl->edict->v.frags;
        if (cl->old_frags != frags) {
            for (int j = 0; j < q1_svs.maxclients; j++) {
                q1_client_t *dst = &q1_svs.clients[j];
                if (!dst->active) continue;
                SZ_WriteByte(&dst->message, Q1_SVC_UPDATEFRAGS);
                SZ_WriteByte(&dst->message, i);
                SZ_WriteShort(&dst->message, frags);
            }
            cl->old_frags = frags;
        }
    }

    for (int j = 0; j < q1_svs.maxclients; j++) {
        q1_client_t *cl = &q1_svs.clients[j];
        if (cl->active && q1_sv.reliable_datagram.cursize > 0) {
            SZ_Write(&cl->message, q1_sv.reliable_datagram.data, q1_sv.reliable_datagram.cursize);
        }
    }
    SZ_Clear(&q1_sv.reliable_datagram);
}

void Q1_SV_SendClientMessages(void)
{
    Q1_SV_UpdateToReliableMessages();

    for (int i = 0; i < q1_svs.maxclients; i++) {
        q1_host_client = &q1_svs.clients[i];
        if (!q1_host_client->active) continue;
        if (q1_host_client->is_bot) {
            SZ_Clear(&q1_host_client->message);
            continue;
        }

        if (q1_host_client->spawned) {
            if (!Q1_SV_SendClientDatagram(q1_host_client)) continue;
        } else if (!q1_host_client->sendsignon) {
            continue;
        } else {
            // Wait until signon can be sent
        }

        if (q1_host_client->message.overflowed) {
            Q1_SV_DropClient(true);
            continue;
        }

        if (q1_host_client->dropasap) {
            Q1_SV_DropClient(false);
            continue;
        }

        if (q1_host_client->sending_signon && q1_host_client->message.cursize == 0) {
            if (q1_host_client->signon_chunk < q1_sv.num_signon_chunks) {
                const q1_signon_chunk_t *ch = q1_sv.signon_chunks[q1_host_client->signon_chunk++];
                SZ_Write(&q1_host_client->message, ch->data, ch->msg.cursize);
            }
            if (q1_host_client->signon_chunk >= q1_sv.num_signon_chunks) {
                SZ_WriteByte(&q1_host_client->message, Q1_SVC_SIGNONNUM);
                SZ_WriteByte(&q1_host_client->message, 2);
                q1_host_client->sending_signon = false;
            }
            q1_host_client->sendsignon = true;
        }

        if (q1_host_client->message.cursize > 0 || q1_host_client->sendsignon) {
            if (!Q1_NET_CanSendMessage(q1_host_client->netconnection)) {
                continue;
            }
            if (q1_host_client->message.cursize > 0) {
                if (Q1_NET_SendMessage(q1_host_client->netconnection, &q1_host_client->message) == -1) {
                    Q1_SV_DropClient(true);
                    continue;
                }
                SZ_Clear(&q1_host_client->message);
            }
            q1_host_client->sendsignon = q1_host_client->sending_signon;
        }
    }

    // Clear one-frame muzzleflash flags after sending frame
    for (int i = 1; i < q1_sv.num_edicts; i++) {
        q1_edict_t *ent = Q1_EDICT_NUM(i);
        ent->v.effects = (float)((int)ent->v.effects & ~Q1_EF_MUZZLEFLASH);
    }

    Q1_SV_ClearDatagram();
}

void Q1_SV_ClearDatagram(void)
{
    SZ_Clear(&q1_sv.datagram);
    q1_sv.num_pending_sounds = 0;
}

/* =========================================================================
 * Client -> Server command execution
 * ========================================================================= */

const bsp_t *Q1_SV_GetEntityBspModel(const q1_edict_t *ent, int *out_submodel)
{
    if (out_submodel) *out_submodel = 0;
    if (!ent) return NULL;
    int m_idx = (int)ent->v.modelindex;
    if (m_idx <= 0) {
        if (ent == Q1_EDICT_NUM(0) && q1_sv.worldmodel) {
            return q1_sv.worldmodel;
        }
        return NULL;
    }
    if (m_idx >= Q1_MAX_MODELS) return NULL;
    const char *mname = q1_sv.model_precache[m_idx];
    if (mname[0] == '*' && q1_sv.worldmodel) {
        int sub = atoi(mname + 1);
        if (sub >= 0 && sub < q1_sv.worldmodel->nummodels) {
            if (out_submodel) *out_submodel = sub;
            return q1_sv.worldmodel;
        }
        return NULL;
    }
    if (m_idx == 1 && q1_sv.worldmodel) {
        return q1_sv.worldmodel;
    }
    if (q1_sv.models[m_idx]) {
        return q1_sv.models[m_idx];
    }
    return NULL;
}

bool Q1_SV_GetPlayerWeaponInfo(int entnum, const char **out_weaponmodel, uint32_t *out_weapon_bits)
{
    if (out_weaponmodel) *out_weaponmodel = NULL;
    if (out_weapon_bits) *out_weapon_bits = 0;

    if (!q1_sv.active || !q1_pr.progs || entnum < 1 ||
        entnum > q1_svs.maxclients || entnum >= q1_sv.num_edicts) {
        return false;
    }

    const q1_edict_t *ed = Q1_EDICT_NUM(entnum);
    if (!ed || ed->free || ed->v.health <= 0.0f) {
        return false;
    }

    if (out_weaponmodel) {
        *out_weaponmodel = Q1_PR_GetString(ed->v.weaponmodel);
    }
    if (out_weapon_bits) {
        *out_weapon_bits = (ed->v.weapon > 0.0f) ? (uint32_t)ed->v.weapon : 0u;
    }
    return true;
}

static bool Q1_SV_CheatsAllowed(void)
{
    if (q1_sv_cheats) {
        if (q1_sv_cheats->integer > 0) {
            return true;
        }
        if (q1_sv_cheats->integer < 0) {
            return false;
        }
    }
    return !q1_deathmatch || !q1_deathmatch->integer;
}

void Q1_SV_ExecuteClientStringCmdDefault(const char *s)
{
    if (!s || !s[0] || !q1_host_client) return;

    Cmd_TokenizeString(s, false);
    const char *cmd = Cmd_Argv(0);

    if (!Q_stricmp(cmd, "prespawn")) {
        if (q1_host_client->spawned) return;
        if (q1_sv.num_signon_chunks <= 0) {
            SZ_WriteByte(&q1_host_client->message, Q1_SVC_SIGNONNUM);
            SZ_WriteByte(&q1_host_client->message, 2);
            q1_host_client->sending_signon = false;
            q1_host_client->sendsignon = true;
        } else if (q1_sv.num_signon_chunks == 1) {
            const q1_signon_chunk_t *ch = q1_sv.signon_chunks[0];
            SZ_Write(&q1_host_client->message, ch->data, ch->msg.cursize);
            SZ_WriteByte(&q1_host_client->message, Q1_SVC_SIGNONNUM);
            SZ_WriteByte(&q1_host_client->message, 2);
            q1_host_client->sending_signon = false;
            q1_host_client->sendsignon = true;
        } else {
            q1_host_client->signon_chunk = 0;
            q1_host_client->sending_signon = true;
            q1_host_client->sendsignon = true;
        }
        return;
    }

    if (!Q_stricmp(cmd, "spawn")) {
        if (q1_host_client->spawned) return;

        // Send all active players' names, frags, and colors
        for (int i = 0; i < q1_svs.maxclients; i++) {
            q1_client_t *cl = &q1_svs.clients[i];
            SZ_WriteByte(&q1_host_client->message, Q1_SVC_UPDATENAME);
            SZ_WriteByte(&q1_host_client->message, i);
            SZ_WriteString(&q1_host_client->message, cl->name);
            SZ_WriteByte(&q1_host_client->message, Q1_SVC_UPDATEFRAGS);
            SZ_WriteByte(&q1_host_client->message, i);
            SZ_WriteShort(&q1_host_client->message, cl->old_frags);
            SZ_WriteByte(&q1_host_client->message, Q1_SVC_UPDATECOLORS);
            SZ_WriteByte(&q1_host_client->message, i);
            SZ_WriteByte(&q1_host_client->message, cl->colors);
            if (H2_SV_IsHexen2Protocol(q1_sv.protocol)) {
                SZ_WriteByte(&q1_host_client->message, H2_SVC_UPDATECLASS);
                SZ_WriteByte(&q1_host_client->message, i);
                SZ_WriteByte(&q1_host_client->message, cl->h2_playerclass ? cl->h2_playerclass : H2_CLASS_PALADIN);
            }
        }

        // Send all 64 lightstyles
        for (int i = 0; i < Q1_MAX_LIGHTSTYLES; i++) {
            SZ_WriteByte(&q1_host_client->message, Q1_SVC_LIGHTSTYLE);
            SZ_WriteByte(&q1_host_client->message, i);
            SZ_WriteString(&q1_host_client->message, q1_sv.lightstyles[i]);
        }

        // Send initial stats (total secrets/monsters)
        SZ_WriteByte(&q1_host_client->message, Q1_SVC_UPDATESTAT);
        SZ_WriteByte(&q1_host_client->message, Q1_STAT_TOTALSECRETS);
        SZ_WriteLong(&q1_host_client->message, (int)q1_pr.global_struct->total_secrets);

        SZ_WriteByte(&q1_host_client->message, Q1_SVC_UPDATESTAT);
        SZ_WriteByte(&q1_host_client->message, Q1_STAT_TOTALMONSTERS);
        SZ_WriteLong(&q1_host_client->message, (int)q1_pr.global_struct->total_monsters);

        SZ_WriteByte(&q1_host_client->message, Q1_SVC_UPDATESTAT);
        SZ_WriteByte(&q1_host_client->message, Q1_STAT_SECRETS);
        SZ_WriteLong(&q1_host_client->message, (int)q1_pr.global_struct->found_secrets);

        SZ_WriteByte(&q1_host_client->message, Q1_SVC_UPDATESTAT);
        SZ_WriteByte(&q1_host_client->message, Q1_STAT_MONSTERS);
        SZ_WriteLong(&q1_host_client->message, (int)q1_pr.global_struct->killed_monsters);

        // Spawn player entity via QuakeC (unless loading a saved game)
        q1_edict_t *ent = q1_host_client->edict;
        if (!q1_sv.loadgame) {
            Q1_ED_ClearEdict(ent);
            ent->v.colormap = (float)Q1_NUM_FOR_EDICT(ent);
            ent->v.team = (float)((q1_host_client->colors & 15) + 1);
            ent->v.netname = Q1_PR_SetEngineString(q1_host_client->name);
            if (q1_pr.is_hexen2) {
                int pcls = q1_host_client->h2_playerclass;
                if (pcls < H2_CLASS_PALADIN || pcls > H2_CLASS_DEMONESS) {
                    cvar_t *pc = Cvar_FindVar("cl_playerclass");
                    pcls = (pc && pc->integer >= H2_CLASS_PALADIN && pc->integer <= H2_CLASS_DEMONESS)
                               ? pc->integer : H2_CLASS_PALADIN;
                    q1_host_client->h2_playerclass = pcls;
                }
                H2_E_SetFloat(ent, q1_pr.h2_f.playerclass, (float)pcls);
                if (q1_pr.h2_g.cl_playerclass > 0) {
                    q1_pr.globals[q1_pr.h2_g.cl_playerclass] = (float)pcls;
                }
            }

            for (int i = 0; i < Q1_NUM_SPAWN_PARMS; i++) {
                (&q1_pr.global_struct->parm1)[i] = q1_host_client->spawn_parms[i];
            }

            q1_pr.global_struct->time = (float)q1_sv.time;
            q1_pr.global_struct->self = Q1_EDICT_TO_PROG(ent);
            Q1_PR_ExecuteProgram(q1_pr.global_struct->ClientConnect);
            Q1_PR_ExecuteProgram(q1_pr.global_struct->PutClientInServer);
        } else {
            ent->v.netname = Q1_PR_SetEngineString(q1_host_client->name);
            int loadpaused = Cvar_VariableInteger("cl_loadpaused");
            if (loadpaused <= 0) {
                q1_sv.paused = false;
            }
        }

        // Send initial view angle
        SZ_WriteByte(&q1_host_client->message, Q1_SVC_SETANGLE);
        for (int i = 0; i < 3; i++) {
            Q1_MSG_WriteAngle(&q1_host_client->message, ent->v.angles[i], q1_sv.protocol_flags);
        }

        Q1_SV_WriteClientdataToMessage(ent, &q1_host_client->message);
        if (H2_SV_IsHexen2Protocol(q1_sv.protocol)) {
            q1_host_client->h2_inv_init = false;
            H2_SV_WriteInventoryUpdate(q1_host_client, &q1_host_client->message, true);
        }

        SZ_WriteByte(&q1_host_client->message, Q1_SVC_SIGNONNUM);
        SZ_WriteByte(&q1_host_client->message, 3);
        q1_host_client->sendsignon = true;
        return;
    }

    if (!Q_stricmp(cmd, "begin")) {
        q1_host_client->spawned = true;
        return;
    }

    if (!Q_stricmp(cmd, "name")) {
        const char *newname = Cmd_Args();
        if (!newname || !newname[0]) return;
        char clean[Q1_MAX_SCOREBOARDNAME];
        Q_strlcpy(clean, newname, sizeof(clean));
        // Strip surrounding quotes if present
        size_t len = strlen(clean);
        if (len >= 2 && clean[0] == '"' && clean[len - 1] == '"') {
            clean[len - 1] = '\0';
            memmove(clean, clean + 1, len - 1);
        }
        if (q1_host_client->name[0] && strcmp(q1_host_client->name, "unconnected") &&
            strcmp(q1_host_client->name, clean)) {
            Q1_SV_BroadcastPrintf("%s renamed to %s\n", q1_host_client->name, clean);
        }
        Q_strlcpy(q1_host_client->name, clean, sizeof(q1_host_client->name));
        if (q1_host_client->edict && q1_pr.progs) {
            q1_host_client->edict->v.netname = Q1_PR_SetEngineString(q1_host_client->name);
        }
        int cidx = (int)(q1_host_client - q1_svs.clients);
        SZ_WriteByte(&q1_sv.reliable_datagram, Q1_SVC_UPDATENAME);
        SZ_WriteByte(&q1_sv.reliable_datagram, cidx);
        SZ_WriteString(&q1_sv.reliable_datagram, q1_host_client->name);
        return;
    }

    if (!Q_stricmp(cmd, "playerclass") && q1_pr.is_hexen2) {
        int cls = (Cmd_Argc() >= 2) ? atoi(Cmd_Argv(1)) : H2_CLASS_PALADIN;
        cls = Q_clip(cls, H2_CLASS_PALADIN, H2_CLASS_DEMONESS);
        q1_host_client->h2_playerclass = cls;
        if (q1_host_client->edict) {
            H2_E_SetFloat(q1_host_client->edict, q1_pr.h2_f.playerclass, (float)cls);
            if (q1_host_client->spawned && q1_pr.h2_g.fn_ClassChangeWeapon > 0) {
                int32_t save_self = q1_pr.global_struct->self;
                q1_pr.global_struct->self = Q1_EDICT_TO_PROG(q1_host_client->edict);
                Q1_PR_ExecuteProgram(q1_pr.h2_g.fn_ClassChangeWeapon);
                q1_pr.global_struct->self = save_self;
            }
        }
        int cidx = (int)(q1_host_client - q1_svs.clients);
        SZ_WriteByte(&q1_sv.reliable_datagram, H2_SVC_UPDATECLASS);
        SZ_WriteByte(&q1_sv.reliable_datagram, cidx);
        SZ_WriteByte(&q1_sv.reliable_datagram, cls);
        return;
    }

    if (!Q_stricmp(cmd, "color")) {
        int top = (Cmd_Argc() >= 2) ? atoi(Cmd_Argv(1)) : 0;
        int bottom = (Cmd_Argc() >= 3) ? atoi(Cmd_Argv(2)) : top;
        top &= 15;
        if (top > 13) top = 13;
        bottom &= 15;
        if (bottom > 13) bottom = 13;
        int pcol = (top << 4) | bottom;
        q1_host_client->colors = pcol;
        if (q1_host_client->edict) {
            q1_host_client->edict->v.team = (float)(bottom + 1);
        }
        int cidx = (int)(q1_host_client - q1_svs.clients);
        SZ_WriteByte(&q1_sv.reliable_datagram, Q1_SVC_UPDATECOLORS);
        SZ_WriteByte(&q1_sv.reliable_datagram, cidx);
        SZ_WriteByte(&q1_sv.reliable_datagram, pcol);
        return;
    }

    if (!Q_stricmp(cmd, "say") || !Q_stricmp(cmd, "say_team")) {
        bool teamonly = !Q_stricmp(cmd, "say_team");
        const char *text = Cmd_Args();
        if (!text || !text[0]) return;
        char msg[256];
        Q_snprintf(msg, sizeof(msg), "\001%s: %s\n", q1_host_client->name, text);
        for (int i = 0; i < q1_svs.maxclients; i++) {
            q1_client_t *cl = &q1_svs.clients[i];
            if (!cl->active || !cl->spawned) continue;
            if (teamonly && q1_teamplay && q1_teamplay->value &&
                cl->edict->v.team != q1_host_client->edict->v.team) {
                continue;
            }
            SZ_WriteByte(&cl->message, Q1_SVC_PRINT);
            SZ_WriteString(&cl->message, msg);
        }
        if (COM_DEDICATED) {
            Com_Printf("%s", msg + 1);
        }
        if (Com_GameIsQ1RE() && Online_HasServiceCapability(FNTECH2_ONLINE_CAP_TEXT_CHAT)) {
            (void)Online_SendLobbyChat(text, teamonly);
        }
        return;
    }

    if (!Q_stricmp(cmd, "kill")) {
        if (q1_sv_player && q1_sv_player->v.health > 0.0f) {
            q1_pr.global_struct->time = (float)q1_sv.time;
            q1_pr.global_struct->self = Q1_EDICT_TO_PROG(q1_sv_player);
            Q1_PR_ExecuteProgram(q1_pr.global_struct->ClientKill);
        }
        return;
    }

    if (!Q_stricmp(cmd, "pause")) {
        if (q1_pausable && !q1_pausable->integer) {
            Q1_SV_ClientPrintf("Pause not allowed.\n");
            return;
        }
        q1_sv.paused = !q1_sv.paused;
        Q1_SV_BroadcastPrintf("%s %s the game\n", q1_host_client->name,
                              q1_sv.paused ? "paused" : "unpaused");
        SZ_WriteByte(&q1_sv.reliable_datagram, Q1_SVC_SETPAUSE);
        SZ_WriteByte(&q1_sv.reliable_datagram, q1_sv.paused ? 1 : 0);
        return;
    }

    if (!Q_stricmp(cmd, "god")) {
        if (q1_sv_player) {
            if (!Q1_SV_CheatsAllowed()) {
                Q1_SV_ClientPrintf("Cheats are disabled on this server (set sv_cheats 1 to enable).\n");
                return;
            }
            int f = (int)q1_sv_player->v.flags ^ Q1_FL_GODMODE;
            q1_sv_player->v.flags = (float)f;
            Q1_SV_ClientPrintf((f & Q1_FL_GODMODE) ? "godmode ON\n" : "godmode OFF\n");
        }
        return;
    }

    if (!Q_stricmp(cmd, "notarget")) {
        if (q1_sv_player) {
            if (!Q1_SV_CheatsAllowed()) {
                Q1_SV_ClientPrintf("Cheats are disabled on this server (set sv_cheats 1 to enable).\n");
                return;
            }
            int f = (int)q1_sv_player->v.flags ^ Q1_FL_NOTARGET;
            q1_sv_player->v.flags = (float)f;
            Q1_SV_ClientPrintf((f & Q1_FL_NOTARGET) ? "notarget ON\n" : "notarget OFF\n");
        }
        return;
    }

    if (!Q_stricmp(cmd, "noclip")) {
        if (q1_sv_player) {
            if (!Q1_SV_CheatsAllowed()) {
                Q1_SV_ClientPrintf("Cheats are disabled on this server (set sv_cheats 1 to enable).\n");
                return;
            }
            if (q1_sv_player->v.movetype != Q1_MOVETYPE_NOCLIP) {
                q1_sv_player->v.movetype = Q1_MOVETYPE_NOCLIP;
                Q1_SV_ClientPrintf("noclip ON\n");
            } else {
                q1_sv_player->v.movetype = Q1_MOVETYPE_WALK;
                Q1_SV_ClientPrintf("noclip OFF\n");
            }
        }
        return;
    }

    if (!Q_stricmp(cmd, "fly")) {
        if (q1_sv_player) {
            if (!Q1_SV_CheatsAllowed()) {
                Q1_SV_ClientPrintf("Cheats are disabled on this server (set sv_cheats 1 to enable).\n");
                return;
            }
            if (q1_sv_player->v.movetype != Q1_MOVETYPE_FLY) {
                q1_sv_player->v.movetype = Q1_MOVETYPE_FLY;
                Q1_SV_ClientPrintf("flymode ON\n");
            } else {
                q1_sv_player->v.movetype = Q1_MOVETYPE_WALK;
                Q1_SV_ClientPrintf("flymode OFF\n");
            }
        }
        return;
    }

    if (!Q_stricmp(cmd, "give")) {
        if (!q1_sv_player) return;
        if (!Q1_SV_CheatsAllowed()) {
            Q1_SV_ClientPrintf("Cheats are disabled on this server (set sv_cheats 1 to enable).\n");
            return;
        }
        const char *t = Cmd_Argv(1);
        int v = atoi(Cmd_Argv(2));
        if (!t || !t[0]) return;
        switch (t[0]) {
        case '2': q1_sv_player->v.items = (float)((int)q1_sv_player->v.items | Q1_IT_SHOTGUN); break;
        case '3': q1_sv_player->v.items = (float)((int)q1_sv_player->v.items | Q1_IT_SUPER_SHOTGUN); break;
        case '4': q1_sv_player->v.items = (float)((int)q1_sv_player->v.items | Q1_IT_NAILGUN); break;
        case '5': q1_sv_player->v.items = (float)((int)q1_sv_player->v.items | Q1_IT_SUPER_NAILGUN); break;
        case '6': q1_sv_player->v.items = (float)((int)q1_sv_player->v.items | Q1_IT_GRENADE_LAUNCHER); break;
        case '7': q1_sv_player->v.items = (float)((int)q1_sv_player->v.items | Q1_IT_ROCKET_LAUNCHER); break;
        case '8': q1_sv_player->v.items = (float)((int)q1_sv_player->v.items | Q1_IT_LIGHTNING); break;
        case 's': q1_sv_player->v.ammo_shells = (float)v; break;
        case 'n': q1_sv_player->v.ammo_nails = (float)v; break;
        case 'r': q1_sv_player->v.ammo_rockets = (float)v; break;
        case 'c': q1_sv_player->v.ammo_cells = (float)v; break;
        case 'h': q1_sv_player->v.health = (float)v; break;
        case 'a':
            q1_sv_player->v.armorvalue = (float)v;
            q1_sv_player->v.armortype = 0.8f;
            q1_sv_player->v.items = (float)(((int)q1_sv_player->v.items & ~(Q1_IT_ARMOR1 | Q1_IT_ARMOR2 | Q1_IT_ARMOR3)) | Q1_IT_ARMOR3);
            break;
        default: break;
        }
        return;
    }

    if (!Q_stricmp(cmd, "status")) {
        Q1_SV_ClientPrintf("host:    %s\nmap:     %s\nplayers: %d active (%d max)\n",
                           q1_hostname ? q1_hostname->string : "fnTech2",
                           q1_sv.name, 1, q1_svs.maxclients);
        return;
    }

    if (!Q_stricmp(cmd, "ping")) {
        Q1_SV_ClientPrintf("Client ping times:\n");
        for (int i = 0; i < q1_svs.maxclients; i++) {
            if (!q1_svs.clients[i].active) continue;
            Q1_SV_ClientPrintf("%4i %s\n", 0, q1_svs.clients[i].name);
        }
        return;
    }
}

static void Q1_SV_ExecuteClientStringCmd(const char *s)
{
    if (!s || !s[0] || !q1_host_client) return;

    /* KRIMZON_SV_PARSECLIENTCOMMAND: let QuakeC intercept spawned client commands */
    if (q1_host_client->spawned && q1_pr.progs && q1_pr.fn_SV_ParseClientCommand > 0 && q1_sv_player) {
        int32_t save_self = q1_pr.global_struct->self;
        q1_pr.global_struct->time = (float)q1_sv.time;
        q1_pr.global_struct->self = Q1_EDICT_TO_PROG(q1_sv_player);
        Q1_G_INT(Q1_OFS_PARM0) = Q1_PR_TempString(s);
        Q1_PR_ExecuteProgram(q1_pr.fn_SV_ParseClientCommand);
        q1_pr.global_struct->self = save_self;
        return;
    }

    Q1_SV_ExecuteClientStringCmdDefault(s);
}

static bool Q1_SV_ReadClientMessage(void)
{
    static byte msg_buf[Q1_MAX_MSGLEN];
    sizebuf_t msg;

    while (1) {
        SZ_InitWrite(&msg, msg_buf, sizeof(msg_buf));
        int ret = Q1_NET_GetMessage(q1_host_client->netconnection, &msg);
        if (ret == -1) {
            return false;
        }
        if (ret == 0) {
            return true;
        }

        sizebuf_t r;
        SZ_InitRead(&r, msg.data, msg.cursize);

        while (r.readcount < r.cursize) {
            int cmd = SZ_ReadByte(&r);
            if (cmd < 0) break;

            switch (cmd) {
            case Q1_CLC_NOP:
                break;

            case Q1_CLC_DISCONNECT:
                return false;

            case Q1_CLC_MOVE: {
                q1_host_client->last_message = Q1_MSG_ReadFloat(&r);
                vec3_t angle;
                const bool use_8bit_angles = (q1_sv.protocol == Q1_PROTOCOL_NETQUAKE ||
                                              H2_SV_IsHexen2Protocol(q1_sv.protocol));
                for (int i = 0; i < 3; i++) {
                    if (use_8bit_angles) {
                        angle[i] = Q1_MSG_ReadAngle(&r, q1_sv.protocol_flags);
                    } else {
                        angle[i] = Q1_MSG_ReadAngle16(&r, q1_sv.protocol_flags);
                    }
                }
                VectorCopy(angle, q1_host_client->edict->v.v_angle);
                q1_host_client->cmd.forwardmove = (float)SZ_ReadShort(&r);
                q1_host_client->cmd.sidemove    = (float)SZ_ReadShort(&r);
                q1_host_client->cmd.upmove      = (float)SZ_ReadShort(&r);

                int bits = SZ_ReadByte(&r);
                int impulse = SZ_ReadByte(&r);
                if (bits < 0 || impulse < 0) return false;

                if (H2_SV_IsHexen2Protocol(q1_sv.protocol)) {
                    int light_lvl = SZ_ReadByte(&r);
                    if (light_lvl >= 0 && q1_pr.is_hexen2) {
                        H2_E_SetFloat(q1_host_client->edict, q1_pr.h2_f.light_level, (float)light_lvl);
                    }
                }

                q1_host_client->edict->v.button0 = (bits & 1) ? 1.0f : 0.0f;
                q1_host_client->edict->v.button2 = (bits & 2) ? 1.0f : 0.0f;
                if (impulse) {
                    q1_host_client->edict->v.impulse = (float)impulse;
                }
                break;
            }

            case H2_CLC_INV_SELECT: {
                int inv_slot = SZ_ReadByte(&r);
                if (inv_slot >= 0 && q1_pr.is_hexen2 && q1_host_client->edict) {
                    H2_E_SetFloat(q1_host_client->edict, q1_pr.h2_f.inventory, (float)inv_slot);
                }
                break;
            }

            case H2_CLC_GET_EFFECT:
            case H2_CLC_FRAME:
                (void)SZ_ReadByte(&r);
                break;

            case Q1_CLC_STRINGCMD: {
                char str[1024];
                Q1_MSG_ReadString(&r, str, sizeof(str));
                Q1_SV_ExecuteClientStringCmd(str);
                break;
            }

            default:
                Com_WPrintf("Q1_SV_ReadClientMessage: unknown clc command %d\n", cmd);
                return false;
            }
        }

        if (ret == 1) {
            // Reliable message processed; break so signon messages flush promptly
            break;
        }
    }

    return true;
}

static const char *const q1_bot_names[] = {
    "Ranger", "Vortex", "Omicron", "Klesk", "Nyx", "Slash", "Sarge", "Bitterman",
    "Brimstone", "Valkyrie", "Cinder", "Goliath", "Torque", "Spectre", "Wrath", "Fury"
};

static void Q1_SV_BotThink(q1_client_t *cl)
{
    q1_edict_t *self = cl->edict;
    if (!self || self->free) {
        return;
    }

    memset(&cl->cmd, 0, sizeof(cl->cmd));
    self->v.button0 = 0.0f;
    self->v.button2 = 0.0f;

    /* Respawn automatically when killed */
    if (self->v.health <= 0.0f || self->v.deadflag > 0.0f) {
        if (q1_sv.time >= cl->bot_next_fire) {
            self->v.button0 = 1.0f;
            cl->bot_next_fire = q1_sv.time + 0.35;
        }
        return;
    }

    /* Acquire nearest visible enemy player/bot or fall back to nearest pickup/item */
    q1_edict_t *enemy = NULL;
    float enemy_dist = 1600.0f;
    vec3_t eye;
    VectorCopy(self->v.origin, eye);
    eye[2] += 22.0f;

    for (int i = 0; i < q1_svs.maxclients; i++) {
        q1_client_t *other = &q1_svs.clients[i];
        if (other == cl || !other->active || !other->spawned || !other->edict) continue;
        q1_edict_t *oe = other->edict;
        if (oe->free || oe->v.health <= 0.0f || oe->v.deadflag > 0.0f) continue;
        if (q1_teamplay && q1_teamplay->integer && oe->v.team == self->v.team) continue;

        vec3_t oeye, delta;
        VectorCopy(oe->v.origin, oeye);
        oeye[2] += 22.0f;
        VectorSubtract(oeye, eye, delta);
        float d = VectorLength(delta);
        if (d >= enemy_dist) continue;

        q1_trace_t tr = Q1_SV_Move(eye, vec3_origin, vec3_origin, oeye, Q1_MOVE_NOMONSTERS, self);
        if (tr.fraction >= 0.99f) {
            enemy = oe;
            enemy_dist = d;
        }
    }

    /* Choose best weapon owned by bot */
    int items = (int)self->v.items;
    int best_imp = 2;
    if ((items & Q1_IT_LIGHTNING) && self->v.ammo_cells >= 2.0f && enemy_dist < 620.0f) best_imp = 8;
    else if ((items & Q1_IT_ROCKET_LAUNCHER) && self->v.ammo_rockets >= 1.0f && enemy_dist > 140.0f) best_imp = 7;
    else if ((items & Q1_IT_SUPER_NAILGUN) && self->v.ammo_nails >= 2.0f) best_imp = 5;
    else if ((items & Q1_IT_SUPER_SHOTGUN) && self->v.ammo_shells >= 2.0f) best_imp = 3;
    else if ((items & Q1_IT_NAILGUN) && self->v.ammo_nails >= 1.0f) best_imp = 4;
    else if ((items & Q1_IT_SHOTGUN) && self->v.ammo_shells >= 1.0f) best_imp = 2;
    else best_imp = 1;

    if (enemy && (int)self->v.weapon != (1 << (best_imp - 1))) {
        self->v.impulse = (float)best_imp;
    }

    vec3_t aim_dir;
    bool have_goal = false;
    if (enemy) {
        VectorSubtract(enemy->v.origin, self->v.origin, aim_dir);
        have_goal = true;
    } else {
        /* Pursue nearest reachable pickup item/weapon/health */
        float best_item_d = 900.0f;
        for (int e = q1_svs.maxclients + 1; e < q1_sv.num_edicts; e++) {
            q1_edict_t *it = Q1_EDICT_NUM(e);
            if (it->free || it->v.solid != Q1_SOLID_TRIGGER || it->v.modelindex <= 0.0f) continue;
            const char *cn = Q1_PR_GetString(it->v.classname);
            if (!cn || (Q_strncasecmp(cn, "item_", 5) != 0 && Q_strncasecmp(cn, "weapon_", 7) != 0)) {
                continue;
            }
            vec3_t d;
            VectorSubtract(it->v.origin, self->v.origin, d);
            float dist = VectorLength(d);
            if (dist > 32.0f && dist < best_item_d) {
                q1_trace_t tr = Q1_SV_Move(eye, vec3_origin, vec3_origin, it->v.origin, Q1_MOVE_NOMONSTERS, self);
                if (tr.fraction >= 0.9f) {
                    VectorCopy(d, aim_dir);
                    best_item_d = dist;
                    have_goal = true;
                }
            }
        }
    }

    if (!have_goal) {
        if (VectorLength(cl->bot_wander_dir) < 0.1f || q1_sv.time >= cl->bot_next_strafe) {
            float ang = (float)(rand() % 360) * (float)(M_PI / 180.0);
            cl->bot_wander_dir[0] = cosf(ang);
            cl->bot_wander_dir[1] = sinf(ang);
            cl->bot_wander_dir[2] = 0.0f;
            cl->bot_next_strafe = q1_sv.time + 1.5 + (double)(rand() % 20) * 0.1;
        }
        /* Wall avoidance probe */
        vec3_t ahead;
        VectorMA(eye, 72.0f, cl->bot_wander_dir, ahead);
        q1_trace_t wtr = Q1_SV_Move(eye, vec3_origin, vec3_origin, ahead, Q1_MOVE_NOMONSTERS, self);
        if (wtr.fraction < 1.0f) {
            float yaw = atan2f(wtr.plane.normal[1], wtr.plane.normal[0]) + (((rand() & 1) ? 0.8f : -0.8f));
            cl->bot_wander_dir[0] = cosf(yaw);
            cl->bot_wander_dir[1] = sinf(yaw);
            cl->bot_wander_dir[2] = 0.0f;
        }
        VectorCopy(cl->bot_wander_dir, aim_dir);
    }

    float yaw = atan2f(aim_dir[1], aim_dir[0]) * (float)(180.0 / M_PI);
    float horiz = sqrtf(aim_dir[0] * aim_dir[0] + aim_dir[1] * aim_dir[1]);
    float pitch = -atan2f(aim_dir[2], max(horiz, 1.0f)) * (float)(180.0 / M_PI);
    pitch = Q_clipf(pitch, -70.0f, 70.0f);

    /* Smooth turn rate scaled by bot_skill (0..3) */
    float turn_rate = 180.0f + Q_clipf(cl->bot_skill, 0.0f, 3.0f) * 120.0f;
    float max_turn = turn_rate * (float)q1_host_frametime;
    float dyaw = anglemod(yaw - self->v.v_angle[YAW]);
    if (dyaw > 180.0f) dyaw -= 360.0f;
    self->v.v_angle[YAW] = anglemod(self->v.v_angle[YAW] + Q_clipf(dyaw, -max_turn, max_turn));
    self->v.v_angle[PITCH] = pitch;
    self->v.v_angle[ROLL] = 0.0f;
    self->v.angles[YAW] = self->v.v_angle[YAW];
    self->v.angles[PITCH] = -pitch / 3.0f;
    self->v.angles[ROLL] = 0.0f;

    /* Movement & combat strafing */
    if (enemy) {
        if (q1_sv.time >= cl->bot_next_strafe) {
            cl->bot_strafe_dir = (rand() & 1) ? 1.0f : -1.0f;
            cl->bot_next_strafe = q1_sv.time + 0.6 + (double)(rand() % 10) * 0.1;
        }
        cl->cmd.forwardmove = (enemy_dist > 260.0f) ? 320.0f : ((enemy_dist < 140.0f) ? -220.0f : 60.0f);
        cl->cmd.sidemove = cl->bot_strafe_dir * 260.0f;
        if (fabsf(dyaw) < (24.0f - Q_clipf(cl->bot_skill, 0.0f, 3.0f) * 4.0f)) {
            self->v.button0 = 1.0f;
        }
    } else {
        cl->cmd.forwardmove = 320.0f;
        cl->cmd.sidemove = 0.0f;
    }

    if ((int)self->v.waterlevel >= 2) {
        cl->cmd.upmove = 200.0f;
    } else if (VectorLength(self->v.velocity) < 30.0f && q1_sv.time >= cl->bot_next_jump) {
        self->v.button2 = 1.0f;
        cl->bot_next_jump = q1_sv.time + 0.8;
    }
}

int Q1_SV_AddBot(const char *name, float skill)
{
    if (!q1_sv.active || !q1_pr.progs || !q1_svs.clients) {
        Com_Printf("No Quake 1 server running.\n");
        return -1;
    }
    if (q1_svs.maxclients < 2) {
        Com_Printf("Cannot add Q1 bot with maxplayers %d (run 'maxplayers 8; deathmatch 1; map <map>' first).\n",
                   q1_svs.maxclients);
        return -1;
    }

    int slot = -1;
    for (int i = 0; i < q1_svs.maxclients; i++) {
        if (!q1_svs.clients[i].active) {
            slot = i;
            break;
        }
    }
    if (slot < 0) {
        Com_Printf("Server is full (%d/%d slots occupied).\n", q1_svs.maxclients, q1_svs.maxclients);
        return -1;
    }

    q1_client_t *cl = &q1_svs.clients[slot];
    memset(cl, 0, sizeof(*cl));
    cl->active = true;
    cl->spawned = true;
    cl->is_bot = true;
    cl->bot_skill = (skill >= 0.0f) ? Q_clipf(skill, 0.0f, 3.0f) : 1.5f;
    cl->bot_strafe_dir = (slot & 1) ? 1.0f : -1.0f;
    cl->edict = Q1_EDICT_NUM(slot + 1);
    cl->old_frags = -999999;
    SZ_InitWrite(&cl->message, cl->msgbuf, sizeof(cl->msgbuf));

    if (name && name[0]) {
        Q_strlcpy(cl->name, name, sizeof(cl->name));
    } else {
        Q_strlcpy(cl->name, q1_bot_names[slot % (int)q_countof(q1_bot_names)], sizeof(cl->name));
    }
    int top = (slot * 3 + 1) % 14;
    int bot = (slot * 5 + 4) % 14;
    cl->colors = (top << 4) | bot;

    q1_edict_t *ent = cl->edict;
    memset(&ent->v, 0, (size_t)q1_pr.progs->entityfields * 4);
    ent->free = false;
    ent->v.colormap = (float)(slot + 1);
    ent->v.team = (float)(bot + 1);
    ent->v.netname = Q1_PR_SetEngineString(cl->name);

    q1_client_t *old_hc = q1_host_client;
    q1_edict_t  *old_pl = q1_sv_player;
    q1_host_client = cl;
    q1_sv_player = ent;

    q1_pr.global_struct->time = (float)q1_sv.time;
    q1_pr.global_struct->self = Q1_EDICT_TO_PROG(ent);
    Q1_PR_ExecuteProgram(q1_pr.global_struct->SetNewParms);
    for (int j = 0; j < Q1_NUM_SPAWN_PARMS; j++) {
        cl->spawn_parms[j] = (&q1_pr.global_struct->parm1)[j];
    }
    Q1_PR_ExecuteProgram(q1_pr.global_struct->ClientConnect);
    Q1_PR_ExecuteProgram(q1_pr.global_struct->PutClientInServer);

    SZ_WriteByte(&q1_sv.reliable_datagram, Q1_SVC_UPDATENAME);
    SZ_WriteByte(&q1_sv.reliable_datagram, slot);
    SZ_WriteString(&q1_sv.reliable_datagram, cl->name);
    SZ_WriteByte(&q1_sv.reliable_datagram, Q1_SVC_UPDATECOLORS);
    SZ_WriteByte(&q1_sv.reliable_datagram, slot);
    SZ_WriteByte(&q1_sv.reliable_datagram, cl->colors);
    SZ_WriteByte(&q1_sv.reliable_datagram, Q1_SVC_UPDATEFRAGS);
    SZ_WriteByte(&q1_sv.reliable_datagram, slot);
    SZ_WriteShort(&q1_sv.reliable_datagram, 0);

    q1_host_client = old_hc;
    q1_sv_player = old_pl;

    Com_Printf("Added Quake 1 bot '%s' (slot %d, skill %.1f).\n", cl->name, slot, cl->bot_skill);
    return slot;
}

bool Q1_SV_RemoveBot(const char *name)
{
    if (!q1_sv.active || !q1_svs.clients) {
        return false;
    }
    q1_client_t *old_hc = q1_host_client;
    q1_edict_t  *old_pl = q1_sv_player;
    for (int i = q1_svs.maxclients - 1; i >= 0; i--) {
        q1_client_t *cl = &q1_svs.clients[i];
        if (!cl->active || !cl->is_bot) continue;
        if (name && name[0] && Q_stricmp(cl->name, name) != 0) continue;
        q1_host_client = cl;
        q1_sv_player = cl->edict;
        Com_Printf("Removed Quake 1 bot '%s'.\n", cl->name);
        Q1_SV_DropClient(false);
        q1_host_client = old_hc;
        q1_sv_player = old_pl;
        return true;
    }
    return false;
}

int Q1_SV_KickBots(void)
{
    int removed = 0;
    while (Q1_SV_RemoveBot("")) {
        removed++;
    }
    return removed;
}

int Q1_SV_CountBots(void)
{
    if (!q1_sv.active || !q1_svs.clients) return 0;
    int n = 0;
    for (int i = 0; i < q1_svs.maxclients; i++) {
        if (q1_svs.clients[i].active && q1_svs.clients[i].is_bot) n++;
    }
    return n;
}

void Q1_SV_PrintBotStatus(void)
{
    if (!q1_sv.active || !q1_svs.clients) {
        Com_Printf("No Quake 1 server running.\n");
        return;
    }
    int count = 0;
    for (int i = 0; i < q1_svs.maxclients; i++) {
        const q1_client_t *cl = &q1_svs.clients[i];
        if (!cl->active || !cl->is_bot) continue;
        int frags = cl->edict ? (int)cl->edict->v.frags : 0;
        int hp = cl->edict ? (int)cl->edict->v.health : 0;
        Com_Printf("  slot %2d: %-16s skill=%.1f frags=%d hp=%d\n",
                   i, cl->name, cl->bot_skill, frags, hp);
        count++;
    }
    Com_Printf("Quake 1 bots active: %d / %d slots.\n", count, q1_svs.maxclients);
}

void Q1_SV_RunClients(void)
{
    for (int i = 0; i < q1_svs.maxclients; i++) {
        q1_host_client = &q1_svs.clients[i];
        if (!q1_host_client->active) continue;

        q1_sv_player = q1_host_client->edict;
        if (q1_host_client->is_bot) {
            if (!q1_sv.paused && q1_host_client->spawned) {
                Q1_SV_BotThink(q1_host_client);
                Q1_SV_ClientThink();
            }
            continue;
        }
        if (!Q1_SV_ReadClientMessage()) {
            Q1_SV_DropClient(false);
            continue;
        }

        if (!q1_host_client->spawned) {
            memset(&q1_host_client->cmd, 0, sizeof(q1_host_client->cmd));
            continue;
        }

        if (!q1_sv.paused) {
            Q1_SV_ClientThink();
        }
    }
}

/* =========================================================================
 * SpawnServer / SaveSpawnparms / Shutdown
 * ========================================================================= */

void Q1_SV_SaveSpawnparms(void)
{
    q1_client_t *old_host_client = q1_host_client;
    q1_edict_t  *old_sv_player = q1_sv_player;

    q1_svs.serverflags = q1_pr.global_struct ? (int)q1_pr.global_struct->serverflags : 0;
    for (int i = 0; i < q1_svs.maxclients; i++) {
        q1_client_t *cl = &q1_svs.clients[i];
        if (!cl->active || !cl->edict || !q1_pr.progs) continue;
        q1_host_client = cl;
        q1_sv_player = cl->edict;
        q1_pr.global_struct->self = Q1_EDICT_TO_PROG(cl->edict);
        Q1_PR_ExecuteProgram(q1_pr.global_struct->SetChangeParms);
        for (int j = 0; j < Q1_NUM_SPAWN_PARMS; j++) {
            cl->spawn_parms[j] = (&q1_pr.global_struct->parm1)[j];
        }
    }

    q1_host_client = old_host_client;
    q1_sv_player = old_sv_player;
}

static void Q1_SV_FreeModels(void)
{
    for (int i = 1; i < Q1_MAX_MODELS; i++) {
        if (q1_sv.models[i] && q1_sv.models[i] != q1_sv.worldmodel) {
            BSP_Free(q1_sv.models[i]);
        }
        q1_sv.models[i] = NULL;
    }
    if (q1_sv.worldmodel) {
        BSP_Free(q1_sv.worldmodel);
        q1_sv.worldmodel = NULL;
    }
}

bool Q1_SV_SpawnServer(const char *mapname)
{
    if (Com_GameIsQW()) {
        return QW_SV_SpawnServer(mapname);
    }
    if (Com_GameIsHexenWorld()) {
        return HW_SV_SpawnServer(mapname);
    }
    if (!mapname || !mapname[0]) {
        return false;
    }

    // Drop any remote clients when maxclients changes; preserve active clients on changelevel
    if (q1_svs.maxclients < 1) {
        q1_svs.maxclients = 1;
    }
    if (q1_svs.maxclients > Q1_MAX_SCOREBOARD) {
        q1_svs.maxclients = Q1_MAX_SCOREBOARD;
    }

    if (!q1_svs.clients) {
        q1_svs.maxclientslimit = Q1_MAX_SCOREBOARD;
        q1_svs.clients = Z_Mallocz(sizeof(q1_client_t) * (size_t)q1_svs.maxclientslimit);
    }

    // Mark inactive and detach client edict pointers before freeing edicts so
    // any map/progs load failure never leaves dangling edict pointers.
    q1_sv.active = false;
    if (q1_svs.clients) {
        for (int i = 0; i < q1_svs.maxclientslimit; i++) {
            q1_svs.clients[i].edict = NULL;
        }
    }
    // Free previous map, edicts & chunked signon buffers
    Q1_SV_FreeModels();
    Q1_SV_ResetSignon();
    Z_Freep(&q1_sv.edicts);

    char bsp_path[MAX_QPATH];
    Q_snprintf(bsp_path, sizeof(bsp_path), "maps/%s.bsp", mapname);

    bsp_t *world = NULL;
    int ret = BSP_Load(bsp_path, &world);
    if (ret != Q_ERR_SUCCESS || !world || !world->q1_data) {
        Com_EPrintf("Q1_SV_SpawnServer: couldn't load %s (%s)\n", bsp_path, BSP_ErrorString(ret));
        if (world) BSP_Free(world);
        return false;
    }

    char saved_startspot[64];
    Q_strlcpy(saved_startspot, q1_sv.h2_startspot, sizeof(saved_startspot));

    if (Com_GameIsHexen2()) {
        H2_Strings_Init();
    }

    const char *progs_file = Com_GameIsHexen2() ? H2_MapList_ProgsForMap(mapname) : "progs.dat";
    if (!Q1_PR_LoadProgs(progs_file)) {
        if (Com_GameIsHexen2() && Q_stricmp(progs_file, "progs.dat") != 0) {
            if (!Q1_PR_LoadProgs("progs.dat")) {
                BSP_Free(world);
                return false;
            }
        } else {
            BSP_Free(world);
            return false;
        }
    }

    memset(&q1_sv, 0, sizeof(q1_sv));
    Q_strlcpy(q1_sv.name, mapname, sizeof(q1_sv.name));
    Q_strlcpy(q1_sv.modelname, bsp_path, sizeof(q1_sv.modelname));
    Q_strlcpy(q1_sv.h2_startspot, saved_startspot, sizeof(q1_sv.h2_startspot));
    if (world->q1_data) {
        Q_strlcpy(q1_sv.h2_midi_name, world->q1_data->worldspawn.midi, sizeof(q1_sv.h2_midi_name));
        q1_sv.h2_cd_track = world->q1_data->worldspawn.cd_track;
    }
    q1_sv.worldmodel = world;
    q1_sv.models[1] = world;
    q1_sv.state = Q1_SS_LOADING;
    q1_sv.time = 1.0;
    q1_sv.pending_level_autosave = (q1_svs.maxclients == 1);
    {
        cvar_t *iv = Cvar_FindVar("sv_q1_autosave_interval");
        q1_sv.next_autosave_time = (iv && iv->integer >= 15) ? (1.0 + (double)iv->integer) : 0.0;
    }

    // Count map entity blocks to size edict pool dynamically & choose protocol before spawn
    int entity_blocks = Q1_SV_CountEntityBlocks(world->entitystring);
    int req_proto = q1_sv_protocol ? q1_sv_protocol->integer : 0;
    q1_sv.protocol = Q1_SV_ChooseProtocol(world, req_proto, entity_blocks,
                                          q1_pr.ofs_alpha >= 0, q1_pr.ofs_scale >= 0,
                                          &q1_sv.protocol_flags);

    SZ_InitWrite(&q1_sv.datagram, q1_sv.datagram_buf, sizeof(q1_sv.datagram_buf));
    SZ_InitWrite(&q1_sv.reliable_datagram, q1_sv.reliable_datagram_buf, sizeof(q1_sv.reliable_datagram_buf));

    // Allocate edict table (honoring max_edicts cvar and auto-scaling up for mega-maps)
    int want_edicts = q1_max_edicts ? Q_clip(q1_max_edicts->integer, Q1_MIN_EDICTS, Q1_MAX_EDICTS)
                                    : Q1_DEFAULT_EDICTS;
    int min_needed = entity_blocks * 2 + 1024;
    if (min_needed > want_edicts) {
        want_edicts = min(min_needed, Q1_MAX_EDICTS);
    }
    q1_sv.max_edicts = want_edicts;
    q1_sv.edicts = Z_Mallocz((size_t)q1_sv.max_edicts * (size_t)q1_pr.edict_size);
    q1_sv.num_edicts = q1_svs.maxclients + 1;

    for (int i = 0; i < q1_svs.maxclients; i++) {
        q1_svs.clients[i].edict = Q1_EDICT_NUM(i + 1);
    }

    // Clear collision world and set world precache slots
    Q1_EffectInfo_LoadFromVFS();
    Q1_Loc_LoadFromVFS();
    Q1_SV_ClearWorld();
    Q_strlcpy(q1_sv.model_precache[0], "", sizeof(q1_sv.model_precache[0]));
    Q_strlcpy(q1_sv.sound_precache[0], "", sizeof(q1_sv.sound_precache[0]));
    Q_strlcpy(q1_sv.model_precache[1], bsp_path, sizeof(q1_sv.model_precache[1]));

    int num_sub = world->q1_data->num_submodels;
    for (int i = 1; i < num_sub && (i + 1) < Q1_MAX_MODELS; i++) {
        Q_snprintf(q1_sv.model_precache[i + 1], sizeof(q1_sv.model_precache[i + 1]), "*%d", i);
    }

    // Configure world entity (edict 0)
    q1_edict_t *worldent = Q1_EDICT_NUM(0);
    memset(&worldent->v, 0, (size_t)q1_pr.progs->entityfields * 4);
    worldent->free = false;
    worldent->v.model = Q1_PR_SetEngineString(q1_sv.modelname);
    worldent->v.modelindex = 1.0f;
    worldent->v.solid = Q1_SOLID_BSP;
    worldent->v.movetype = Q1_MOVETYPE_PUSH;

    // Apply any latched server cvars (coop, deathmatch, skill, maxclients) before reading globals (#65)
    Cvar_GetLatchedVars();

    // Latch per-level skill matching WinQuake current_skill semantics (#111)
    int latched_skill = 1;
    if (q1_skill) {
        latched_skill = (q1_skill->value >= 0.0f) ? (int)(q1_skill->value + 0.5f) : 0;
        if (q1_skill->value < 0.0f || fabsf(q1_skill->value - (float)latched_skill) > 0.001f) {
            Cvar_SetByVar(q1_skill, va("%d", latched_skill), FROM_CODE);
        }
    }
    q1_sv.current_skill = latched_skill;
    q1_sv.current_skill_latched = true;

    if (q1_coop && q1_coop->value) {
        q1_pr.global_struct->coop = q1_coop->value;
    } else {
        q1_pr.global_struct->deathmatch = q1_deathmatch ? q1_deathmatch->value : 0.0f;
    }
    q1_pr.global_struct->teamplay = q1_teamplay ? q1_teamplay->value : 0.0f;
    q1_pr.global_struct->mapname = Q1_PR_SetEngineString(q1_sv.name);
    q1_pr.global_struct->serverflags = (float)q1_svs.serverflags;
    if (q1_pr.is_hexen2 && q1_pr.h2_g.startspot > 0) {
        ((int32_t *)q1_pr.globals)[q1_pr.h2_g.startspot] = Q1_PR_SetEngineString(q1_sv.h2_startspot);
    }

    // Spawn all map entities via progs.dat
    Q1_ED_LoadFromFile(world->entitystring);

    // Auto-upgrade to FitzQuake 666 if an auto-selected Protocol 15 map exceeded NQ limits during spawn
    int model_count = 0, sound_count = 0;
    for (int i = 1; i < Q1_MAX_MODELS && q1_sv.model_precache[i][0]; i++) model_count = i;
    for (int i = 1; i < Q1_MAX_SOUNDS && q1_sv.sound_precache[i][0]; i++) sound_count = i;
    if (req_proto == 0 && q1_sv.protocol == Q1_PROTOCOL_NETQUAKE &&
        (model_count >= Q1_MAX_MODELS_NQ || sound_count >= Q1_MAX_SOUNDS_NQ || q1_sv.num_edicts >= 600)) {
        Com_Printf("Q1_SV_SpawnServer: map requires >255 precaches or >=600 edicts; upgrading to protocol 666\n");
        q1_sv.protocol = Q1_PROTOCOL_FITZQUAKE;
    }

    q1_sv.active = true;
    q1_sv.state = Q1_SS_ACTIVE;

    // Run two 0.1s warmup physics frames so monsters/items settle on floor (exact retail Q1)
    q1_host_frametime = 0.1;
    Q1_SV_Physics();
    Q1_SV_Physics();

    // Create entity baselines into signon buffer
    Q1_SV_CreateBaseline();

    // Send serverinfo to any already-connected clients (e.g. changelevel)
    for (int i = 0; i < q1_svs.maxclients; i++) {
        q1_client_t *cl = &q1_svs.clients[i];
        if (!cl->active) continue;
        SZ_Clear(&cl->message);
        Q1_SV_SendServerinfo(cl);
    }

    q1_svs.changelevel_issued = false;
    Cvar_Set("sv_running", "1");

    // Ensure UDP listening socket is open when multiplayer/dedicated
    if (COM_DEDICATED || q1_svs.maxclients > 1) {
        int port = q1_port_cvar ? q1_port_cvar->integer : Q1_DEFAULT_PORT;
        if (!Q1_NET_IsListening()) {
            Q1_NET_Listen(true, port);
        }
    }

    Com_Printf("%s server spawned '%s' (protocol %d, flags 0x%x, %d/%d edicts, %d models, %d sounds, %d signon chunks).\n",
               Com_GameIsHexen2() ? "Hexen II" : "Quake 1",
               q1_sv.name, q1_sv.protocol, q1_sv.protocol_flags,
               q1_sv.num_edicts, q1_sv.max_edicts, model_count, sound_count, q1_sv.num_signon_chunks);
    return true;
}

void Q1_SV_Shutdown(bool crash)
{
    if (!q1_sv_initialized) return;
    if (Com_GameIsQW()) {
        QW_SV_Shutdown(crash);
        Cvar_Set("sv_running", "0");
        return;
    }
    if (Com_GameIsHexenWorld()) {
        HW_SV_Shutdown(crash);
        Cvar_Set("sv_running", "0");
        return;
    }

    if (q1_sv.active && q1_svs.clients) {
        for (int i = 0; i < q1_svs.maxclients; i++) {
            if (q1_svs.clients[i].active) {
                q1_host_client = &q1_svs.clients[i];
                Q1_SV_DropClient(crash);
            }
        }
    }

    Q1_SV_FreeModels();
    Q1_SV_ResetSignon();
    Z_Freep(&q1_sv.edicts);
    Q1_PR_Shutdown();
    if (Com_GameIsHexen2()) {
        H2_Strings_Shutdown();
    }
    Q1_EffectInfo_Clear();
    Q1_Loc_Clear();
    memset(&q1_sv, 0, sizeof(q1_sv));

    if (q1_svs.clients) {
        Z_Freep(&q1_svs.clients);
    }
    memset(&q1_svs, 0, sizeof(q1_svs));

    Q1_NET_Listen(false, 0);
    Cvar_Set("sv_running", "0");
}

static double Q1_SV_FixedStep(void)
{
    return (q1_sv_ticrate && q1_sv_ticrate->value > 0.001f)
               ? Q_clipf(q1_sv_ticrate->value, 1.0f / 144.0f, 0.05f)
               : (1.0 / 72.0);
}

bool Q1_SV_GetInterpolationPhase(double *out_accum, double *out_step)
{
    if (!q1_sv.active || q1_sv.paused) {
        return false;
    }
    double step = Q1_SV_FixedStep();
    if (out_accum) {
        *out_accum = q1_sv_accum;
    }
    if (out_step) {
        *out_step = step;
    }
    return true;
}

unsigned Q1_SV_Frame(unsigned msec)
{
    if (Com_GameIsQW()) {
        return QW_SV_Frame(msec);
    }
    if (Com_GameIsHexenWorld()) {
        return HW_SV_Frame(msec);
    }
    Q1_NET_Poll();

    if (!q1_sv.active) {
        return 100;
    }

    // Decoupled fixed-step QuakeC physics (default exact 72 Hz = 1/72s) while client
    // rendering interpolates smoothly at arbitrary refresh rates (30..360+ Hz).
    double fixed_step = Q1_SV_FixedStep();
    double dt = (double)msec * 0.001;
    if (dt > 0.1) dt = 0.1;
    if (dt < 0.0) dt = 0.0;
    q1_sv_accum += dt;

    // Cap accumulator to avoid spiral-of-death on low-spec CPUs
    if (q1_sv_accum > fixed_step * 4.0) {
        q1_sv_accum = fixed_step * 4.0;
    }

    if (q1_sv_accum < fixed_step) {
        Q1_SV_CheckForNewClients();
        unsigned wait_ms = (unsigned)((fixed_step - q1_sv_accum) * 1000.0);
        return wait_ms > 0 ? wait_ms : 1;
    }

    int steps = 0;
    while (q1_sv_accum >= fixed_step && steps < 3) {
        q1_sv_accum -= fixed_step;
        q1_host_frametime = fixed_step;
        q1_pr.global_struct->frametime = (float)fixed_step;

        Q1_SV_CheckForNewClients();
        Q1_SV_RunClients();

        if (!q1_sv.paused) {
            Q1_SV_Physics();
            Q1_SV_CheckAutosave();
        }
        /* Emit one snapshot per physics step so client mtime[0] - mtime[1]
         * remains uniform (fixed_step) instead of wobbling across 1..3 ticks (#107). */
        Q1_SV_SendClientMessages();
        steps++;
    }

    return (unsigned)(fixed_step * 1000.0);
}

/* =========================================================================
 * Console commands (registered when Com_GameIsQ1() is active)
 * ========================================================================= */

static void Q1_Cmd_Map_f(void)
{
    if (Cmd_Argc() < 2) {
        Com_Printf("Usage: map <mapname>\n");
        return;
    }
    const char *mapname = Cmd_Argv(1);

    // Strip optional .bsp suffix
    char clean[64];
    Q_strlcpy(clean, mapname, sizeof(clean));
    char *dot = strrchr(clean, '.');
    if (dot && !Q_stricmp(dot, ".bsp")) {
        *dot = '\0';
    }

    q1_svs.serverflags = 0;
    if (Com_GameIsHexen2()) {
        q1_sv.h2_startspot[0] = '\0';
        H2_Hub_ClearTempSaves();
    }

    // Disconnect active remote/local client and clear server client slots first
#if USE_CLIENT
    if (!COM_DEDICATED) {
        Q1_CL_Disconnect();
    }
#endif
    if (q1_sv.active && q1_svs.clients) {
        for (int i = 0; i < q1_svs.maxclients; i++) {
            if (q1_svs.clients[i].active) {
                q1_host_client = &q1_svs.clients[i];
                Q1_SV_DropClient(false);
            }
        }
    }

    // Apply maxplayers if configured
    int mp = q1_requested_maxplayers;
    if (mp < 1) mp = 1;
    if (mp > Q1_MAX_SCOREBOARD) mp = Q1_MAX_SCOREBOARD;
    q1_svs.maxclients = mp;

    if (!Q1_SV_SpawnServer(clean)) {
        return;
    }

#if USE_CLIENT
    if (!COM_DEDICATED) {
        Q1_CL_EstablishConnection("local");
    }
#endif
}

static void Q1_Cmd_Changelevel_f(void)
{
    if (Cmd_Argc() < 2) {
        Com_Printf("Usage: changelevel <mapname> [startspot]\n");
        return;
    }
    if (!q1_sv.active) {
        Q1_Cmd_Map_f();
        return;
    }

    char clean[64];
    Q_strlcpy(clean, Cmd_Argv(1), sizeof(clean));
    char *dot = strrchr(clean, '.');
    if (dot && !Q_stricmp(dot, ".bsp")) *dot = '\0';

    if (Com_GameIsHexen2()) {
        const char *spot = (Cmd_Argc() >= 3) ? Cmd_Argv(2) : "";
        Q_strlcpy(q1_sv.h2_startspot, spot, sizeof(q1_sv.h2_startspot));
        Q1_SV_SaveSpawnparms();
        if (spot[0]) {
            /* Hub transition: persist current level state and restore target if visited */
            H2_Hub_SaveCurrentLevel();
            if (H2_Hub_LoadLevelIfExists(clean)) {
                return;
            }
        } else {
            H2_Hub_ClearTempSaves();
        }
        Q1_SV_SpawnServer(clean);
        return;
    }

    Q1_SV_SaveSpawnparms();
    Q1_SV_SpawnServer(clean);
}

static void Q1_Cmd_Restart_f(void)
{
    if (!q1_sv.active || !q1_sv.name[0]) {
        Com_Printf("No active Quake 1 level to restart.\n");
        return;
    }
    char map[64];
    Q_strlcpy(map, q1_sv.name, sizeof(map));
    Q1_SV_SpawnServer(map);
}

static void Q1_Cmd_Save_f(void)
{
    if (Cmd_Argc() < 2) {
        Com_Printf("Usage: save <savename>\n");
        return;
    }
    if (!Q_stricmp(Cmd_Argv(1), "quick")) {
        Q1_SV_Quicksave();
        return;
    }
    Q1_SV_SaveGame(Cmd_Argv(1));
}

static void Q1_Cmd_Quicksave_f(void)
{
    Q1_SV_Quicksave();
}

static void Q1_Cmd_Quickload_f(void)
{
    int idx = (Cmd_Argc() >= 2) ? Q_clip(atoi(Cmd_Argv(1)), 0, 9) : 0;
#if USE_CLIENT
    if (!COM_DEDICATED) {
        Q1_CL_Disconnect();
    }
#endif
    if (q1_sv.active && q1_svs.clients) {
        for (int i = 0; i < q1_svs.maxclients; i++) {
            if (q1_svs.clients[i].active) {
                q1_host_client = &q1_svs.clients[i];
                Q1_SV_DropClient(false);
            }
        }
    }
    if (Q1_SV_Quickload(idx)) {
#if USE_CLIENT
        if (!COM_DEDICATED) {
            Q1_CL_EstablishConnection("local");
        }
#endif
    }
}

static void Q1_Cmd_DeleteSave_f(void)
{
    if (Cmd_Argc() < 2) {
        Com_Printf("Usage: deletesave <savename>\n");
        return;
    }
    if (Q1_SV_DeleteSave(Cmd_Argv(1)))
        Com_Printf("Deleted Quake 1 save '%s'.\n", Cmd_Argv(1));
    else
        Com_Printf("Couldn't delete Quake 1 save '%s'.\n", Cmd_Argv(1));
}

static void Q1_Cmd_Load_f(void)
{
    if (Cmd_Argc() < 2) {
        Com_Printf("Usage: load <savename>\n");
        return;
    }
#if USE_CLIENT
    if (!COM_DEDICATED) {
        Q1_CL_Disconnect();
    }
#endif
    if (q1_sv.active && q1_svs.clients) {
        for (int i = 0; i < q1_svs.maxclients; i++) {
            if (q1_svs.clients[i].active) {
                q1_host_client = &q1_svs.clients[i];
                Q1_SV_DropClient(false);
            }
        }
    }
    if (Q1_SV_LoadGame(Cmd_Argv(1))) {
#if USE_CLIENT
        if (!COM_DEDICATED) {
            Q1_CL_EstablishConnection("local");
        }
#endif
    }
}

static void Q1_Cmd_Maxplayers_f(void)
{
    if (Cmd_Argc() < 2) {
        Com_Printf("maxplayers is %d\n", q1_svs.maxclients ? q1_svs.maxclients : 1);
        return;
    }
    if (q1_sv.active) {
        Com_Printf("maxplayers cannot be changed while a server is running.\n");
        return;
    }
    int n = Q_clip(atoi(Cmd_Argv(1)), 1, Q1_MAX_SCOREBOARD);
    q1_requested_maxplayers = n;
    q1_svs.maxclients = n;
    Com_Printf("maxplayers set to %d\n", n);
}

static void Q1_Cmd_Listen_f(void)
{
    int port = q1_port_cvar ? q1_port_cvar->integer : Q1_DEFAULT_PORT;
    if (Cmd_Argc() >= 2) {
        int val = atoi(Cmd_Argv(1));
        if (val <= 0) {
            Q1_NET_Listen(false, 0);
            Com_Printf("Quake 1 UDP listening disabled.\n");
            return;
        }
        if (val >= 1 && val <= Q1_MAX_SCOREBOARD && !q1_sv.active) {
            q1_requested_maxplayers = val;
            q1_svs.maxclients = val;
        }
    }
    Q1_NET_Listen(true, port);
}

static void Q1_Cmd_ForwardOrLocal_f(void)
{
#if USE_CLIENT
    if (!COM_DEDICATED && Q1_CL_IsConnected()) {
        Q1_Cmd_ForwardToServer();
        return;
    }
#endif
    if (q1_sv.active && q1_svs.clients && q1_svs.clients[0].active) {
        q1_host_client = &q1_svs.clients[0];
        q1_sv_player = q1_host_client->edict;
        char full[512];
        Q_snprintf(full, sizeof(full), "%s %s", Cmd_Argv(0), Cmd_Args());
        Q1_SV_ExecuteClientStringCmd(full);
    }
}

static void Q1_Cmd_Status_f(void)
{
    if (!q1_sv.active) {
        Com_Printf("Quake 1 server is not running.\n");
        return;
    }
    int active = 0;
    for (int i = 0; i < q1_svs.maxclients; i++) {
        if (q1_svs.clients[i].active) active++;
    }
    Com_Printf("host:     %s\n", q1_hostname ? q1_hostname->string : "fnTech2");
    Com_Printf("protocol: %d\n", q1_sv.protocol);
    Com_Printf("map:      %s\n", q1_sv.name);
    Com_Printf("players:  %d active (%d max)\n", active, q1_svs.maxclients);
    for (int i = 0; i < q1_svs.maxclients; i++) {
        q1_client_t *cl = &q1_svs.clients[i];
        if (!cl->active) continue;
        Com_Printf("  #%2d %-16s frags=%3d (%s)\n",
                   i + 1, cl->name, cl->edict ? (int)cl->edict->v.frags : 0,
                   cl->netconnection ? cl->netconnection->address : "local");
    }
}

static void Q1_Cmd_EdictCount_f(void)
{
    if (!q1_sv.active) return;
    int active = 0, models = 0, solid = 0, step = 0;
    for (int i = 0; i < q1_sv.num_edicts; i++) {
        q1_edict_t *e = Q1_EDICT_NUM(i);
        if (e->free) continue;
        active++;
        if (e->v.solid) solid++;
        if (e->v.model) models++;
        if (e->v.movetype == Q1_MOVETYPE_STEP) step++;
    }
    Com_Printf("num_edicts:%3i active:%3i view:%3i touch:%3i step:%3i\n",
               q1_sv.num_edicts, active, models, solid, step);
}

bool Q1_BSP_ReadTitleFromVFS(const char *map_bare, char *out_title, size_t out_sz)
{
    if (!out_title || !out_sz) return false;
    out_title[0] = '\0';
    if (!map_bare || !map_bare[0]) return false;

    char path[MAX_QPATH];
    Q_snprintf(path, sizeof(path), "maps/%s.bsp", map_bare);
    qhandle_t f = 0;
    int64_t flen = FS_OpenFile(path, &f, FS_MODE_READ);
    if (flen < 12 || !f) {
        if (f) FS_CloseFile(f);
        return false;
    }

    byte hdr[12];
    if (FS_Read(hdr, sizeof(hdr), f) != (int)sizeof(hdr)) {
        FS_CloseFile(f);
        return false;
    }
    uint32_t ver = RL32(hdr + 0);
    uint32_t ent_ofs = RL32(hdr + 4);
    uint32_t ent_len = RL32(hdr + 8);
    if ((ver != Q1_BSPVERSION && ver != Q1_BSP2VERSION_2PSB && ver != Q1_BSP2VERSION_BSP2) ||
        ent_len == 0 || (int64_t)ent_ofs + (int64_t)ent_len > flen) {
        FS_CloseFile(f);
        return false;
    }

    size_t read_sz = min((size_t)ent_len, (size_t)4095);
    char *ebuf = Z_Malloc(read_sz + 1);
    if (FS_Seek(f, (int64_t)ent_ofs, SEEK_SET) != 0 || FS_Read(ebuf, read_sz, f) != (int)read_sz) {
        Z_Free(ebuf);
        FS_CloseFile(f);
        return false;
    }
    ebuf[read_sz] = '\0';
    FS_CloseFile(f);

    /* Extract "message" value from first (worldspawn) entity block */
    char *end_brace = strchr(ebuf, '}');
    if (end_brace) *end_brace = '\0';
    const char *p = ebuf;
    bool found = false;
    while (*p) {
        while (*p && *p != '"') p++;
        if (!*p) break;
        p++;
        const char *ks = p;
        while (*p && *p != '"') p++;
        size_t kl = (size_t)(p - ks);
        if (*p == '"') p++;
        while (*p && *p != '"') p++;
        if (!*p) break;
        p++;
        const char *vs = p;
        while (*p && *p != '"') p++;
        size_t vl = (size_t)(p - vs);
        if (*p == '"') p++;

        if (kl == 7 && !Q_strncasecmp(ks, "message", 7)) {
            char raw[256];
            size_t copy_n = min(vl, sizeof(raw) - 1);
            memcpy(raw, vs, copy_n);
            raw[copy_n] = '\0';
            Q1_Loc_Expand(raw, out_title, out_sz);
            /* Trim trailing newlines/spaces */
            size_t ol = strlen(out_title);
            while (ol > 0 && (out_title[ol - 1] == '\n' || out_title[ol - 1] == '\r' || out_title[ol - 1] == ' ')) {
                out_title[--ol] = '\0';
            }
            found = (ol > 0);
            break;
        }
    }

    Z_Free(ebuf);
    return found;
}

void Q1_SV_PrepareGameSwitch(void)
{
#if USE_CLIENT
    if (!COM_DEDICATED) {
        Q1_CL_Disconnect();
        Q1_Wad_ShutdownDefault();
    }
#endif
    Q1_SV_Shutdown(false);
    Q1_EffectInfo_Clear();
    Q1_Loc_Clear();
}

void Q1_SV_FinishGameSwitch(const char *mod_name)
{
    const char *m = (mod_name && mod_name[0]) ? mod_name : (Com_GameIsHexen2() ? "data1" : "id1");
    if (Com_GameIsHexen2()) {
        H2_Strings_Shutdown();
        H2_Strings_Init();
    }
    if (q1_hipnotic) {
        Cvar_SetByVar(q1_hipnotic, !Q_stricmp(m, "hipnotic") ? "1" : "0", FROM_CODE);
    }
    if (q1_rogue) {
        Cvar_SetByVar(q1_rogue, !Q_stricmp(m, "rogue") ? "1" : "0", FROM_CODE);
    }
    Q1_EffectInfo_LoadFromVFS();
    Q1_Loc_LoadFromVFS();
#if USE_CLIENT
    if (!COM_DEDICATED) {
        Q1_CL_OnGameChanged();
    }
#endif
    Com_Printf("Quake 1 active mod switched to '%s'.\n", m);
}

static void Q1_Map_c(genctx_t *ctx, int argnum)
{
    if (argnum == 1) {
        FS_File_g("maps", ".bsp", FS_SEARCH_STRIPEXT | FS_SEARCH_RECURSIVE, ctx);
    }
}

static void Q1_Cmd_Maps_f(void)
{
    int count = 0;
    void **list = FS_ListFiles("maps", ".bsp", FS_SEARCH_STRIPEXT | FS_SEARCH_RECURSIVE, &count);
    if (!list || count <= 0) {
        Com_Printf("No maps found in mounted search paths.\n");
        if (list) FS_FreeList(list);
        return;
    }

    const char *filter = (Cmd_Argc() >= 2) ? Cmd_Argv(1) : NULL;
    int shown = 0;
    Com_Printf("Mounted Quake 1 maps (active mod: %s):\n",
               (fs_game && fs_game->string[0]) ? fs_game->string : "id1");
    for (int i = 0; i < count; i++) {
        const char *name = (const char *)list[i];
        if (!name || !Q_strncasecmp(COM_SkipPath(name), "b_", 2)) continue;
        if (filter && filter[0] && !Q_stristr(name, filter)) continue;
        char title[128];
        if (Q1_BSP_ReadTitleFromVFS(name, title, sizeof(title))) {
            Com_Printf("  %-24s %s\n", name, title);
        } else {
            Com_Printf("  %s\n", name);
        }
        shown++;
    }
    Com_Printf("(%d maps listed)\n", shown);
    FS_FreeList(list);
}

static void Q1_Cmd_Autosave_f(void)
{
    Q1_SV_Autosave();
}

static void Q1_Cmd_FindMonsters_f(void)
{
    if (!q1_sv.active || !q1_pr.progs) {
        Com_Printf("No Quake 1 server active.\n");
        return;
    }
    if (!Q1_SV_CheatsAllowed()) {
        Com_Printf("Cheats are disabled on this server (set sv_cheats 1 to enable).\n");
        return;
    }
    vec3_t ref_org = { 0.0f, 0.0f, 0.0f };
    if (q1_svs.clients && q1_svs.clients[0].active && q1_svs.clients[0].edict) {
        VectorCopy(q1_svs.clients[0].edict->v.origin, ref_org);
    }
    int found = 0, stuck = 0;
    for (int i = 1; i < q1_sv.num_edicts; i++) {
        const q1_edict_t *e = Q1_EDICT_NUM(i);
        if (e->free) continue;
        if (((int)e->v.flags & Q1_FL_MONSTER) == 0 || e->v.health <= 0.0f) continue;
        vec3_t delta;
        VectorSubtract(e->v.origin, ref_org, delta);
        float dist = VectorLength(delta);
        bool in_solid = (Q1_SV_PointContents(e->v.origin) == Q1_CONTENTS_SOLID);
        if (in_solid) stuck++;
        Com_Printf("  edict %4d: %-22s hp=%4.0f pos=(%.0f %.0f %.0f) dist=%.0f%s\n",
                   i, Q1_PR_GetString(e->v.classname), e->v.health,
                   e->v.origin[0], e->v.origin[1], e->v.origin[2], dist,
                   in_solid ? " [STUCK/SOLID]" : "");
        found++;
    }
    Com_Printf("Found %d live monster%s (%d in solid).\n",
               found, found == 1 ? "" : "s", stuck);
}

static void Q1_Cmd_KillMonsters_f(void)
{
    if (!q1_sv.active || !q1_pr.progs) {
        Com_Printf("No Quake 1 server active.\n");
        return;
    }
    if (!Q1_SV_CheatsAllowed()) {
        Com_Printf("Cheats are disabled on this server (set sv_cheats 1 to enable).\n");
        return;
    }
    const bool stuck_only = (Cmd_Argc() > 1 && !Q_stricmp(Cmd_Argv(1), "stuck"));
    int cleared = 0;
    for (int i = 1; i < q1_sv.num_edicts; i++) {
        q1_edict_t *e = Q1_EDICT_NUM(i);
        if (e->free) continue;
        if (((int)e->v.flags & Q1_FL_MONSTER) == 0 || e->v.health <= 0.0f) continue;
        if (stuck_only && Q1_SV_PointContents(e->v.origin) != Q1_CONTENTS_SOLID) continue;
        e->v.health = 0.0f;
        Q1_ED_Free(e);
        if (q1_pr.global_struct) {
            q1_pr.global_struct->killed_monsters += 1.0f;
        }
        cleared++;
    }
    Com_Printf("Cleared %d %smonster%s.\n", cleared,
               stuck_only ? "stuck " : "", cleared == 1 ? "" : "s");
}

static const cmdreg_t q1_sv_cmds[] = {
    { "map",        Q1_Cmd_Map_f,         Q1_Map_c },
    { "changelevel", Q1_Cmd_Changelevel_f, Q1_Map_c },
    { "maps",       Q1_Cmd_Maps_f },
    { "restart",    Q1_Cmd_Restart_f },
    { "save",       Q1_Cmd_Save_f },
    { "load",       Q1_Cmd_Load_f },
    { "quicksave",  Q1_Cmd_Quicksave_f },
    { "quickload",  Q1_Cmd_Quickload_f },
    { "autosave",   Q1_Cmd_Autosave_f },
    { "deletesave", Q1_Cmd_DeleteSave_f },
    { "q1_findmonsters", Q1_Cmd_FindMonsters_f },
    { "q1_killmonsters", Q1_Cmd_KillMonsters_f },
    { "maxplayers", Q1_Cmd_Maxplayers_f },
    { "listen",     Q1_Cmd_Listen_f },
    { "status",     Q1_Cmd_Status_f },
    { "edictcount", Q1_Cmd_EdictCount_f },
    { "kill",       Q1_Cmd_ForwardOrLocal_f },
    { "god",        Q1_Cmd_ForwardOrLocal_f },
    { "notarget",   Q1_Cmd_ForwardOrLocal_f },
    { "noclip",     Q1_Cmd_ForwardOrLocal_f },
    { "fly",        Q1_Cmd_ForwardOrLocal_f },
    { "give",       Q1_Cmd_ForwardOrLocal_f },
    { "pause",      Q1_Cmd_ForwardOrLocal_f },
    { "say",        Q1_Cmd_ForwardOrLocal_f },
    { "say_team",   Q1_Cmd_ForwardOrLocal_f },
    { "color",      Q1_Cmd_ForwardOrLocal_f },
    { "ping",       Q1_Cmd_ForwardOrLocal_f },
    { NULL }
};

static char  *q1_rcon_capture_buf;
static size_t q1_rcon_capture_sz;
static size_t q1_rcon_capture_len;

static void Q1_SV_RconFlushRedirect(int target, const char *buffer, size_t len)
{
    (void)target;
    if (!q1_rcon_capture_buf || !q1_rcon_capture_sz || !buffer || !len) {
        return;
    }
    size_t avail = (q1_rcon_capture_len < q1_rcon_capture_sz - 1u)
                       ? (q1_rcon_capture_sz - 1u - q1_rcon_capture_len)
                       : 0u;
    size_t copy = (len < avail) ? len : avail;
    if (copy > 0) {
        memcpy(q1_rcon_capture_buf + q1_rcon_capture_len, buffer, copy);
        q1_rcon_capture_len += copy;
        q1_rcon_capture_buf[q1_rcon_capture_len] = '\0';
    }
}

static void Q1_SV_ExecuteRconCommand(const char *command, char *reply_buf, size_t reply_sz)
{
    if (!command || !command[0]) {
        return;
    }
    char redirect_buf[2048];
    q1_rcon_capture_buf = reply_buf;
    q1_rcon_capture_sz = reply_sz;
    q1_rcon_capture_len = 0;
    if (reply_buf && reply_sz > 0) {
        reply_buf[0] = '\0';
    }

    /* RD_PACKET (2) redirects console output into redirect_buf and flushes via callback */
    Com_BeginRedirect(2, redirect_buf, sizeof(redirect_buf) - 1u, Q1_SV_RconFlushRedirect);
    Cmd_TokenizeString(command, true);
    Cmd_ExecuteCommand(&cmd_buffer);
    Com_EndRedirect();

    q1_rcon_capture_buf = NULL;
    q1_rcon_capture_sz = 0;
    q1_rcon_capture_len = 0;
}

void Q1_SV_Init(void)
{
    if (q1_sv_initialized) return;
    if (Com_GameIsQW() || Com_GameIsHexenWorld()) {
        static const char *const mp_override_cmds[] = {
            "map", "changelevel", "status", "kick", "serverinfo", "localinfo"
        };
        for (size_t i = 0; i < q_countof(mp_override_cmds); i++) {
            if (Cmd_Exists(mp_override_cmds[i])) {
                Cmd_RemoveCommand(mp_override_cmds[i]);
            }
        }
        if (COM_DEDICATED && Cmd_Exists("say")) {
            Cmd_RemoveCommand("say");
        }
        if (Com_GameIsHexenWorld()) {
            HW_SV_Init();
        } else {
            QW_SV_Init();
        }
        q1_sv_initialized = true;
        return;
    }

    q1_skill            = Cvar_Get("skill", "1", 0);
    q1_coop             = Cvar_Get("coop", "0", 0);
    q1_deathmatch       = Cvar_Get("deathmatch", "0", 0);
    q1_teamplay         = Cvar_Get("teamplay", "0", 0);
    q1_fraglimit        = Cvar_Get("fraglimit", "0", 0);
    q1_timelimit        = Cvar_Get("timelimit", "0", 0);
    q1_samelevel        = Cvar_Get("samelevel", "0", 0);
    q1_noexit           = Cvar_Get("noexit", "0", 0);
    q1_nomonsters       = Cvar_Get("nomonsters", "0", 0);
    q1_registered       = Cvar_Get("registered",
                                   (FS_FileExists("gfx/pop.lmp") ||
                                    (Com_GameIsHexen2() && (FS_FileExists("maps/meso1.bsp") || FS_FileExists("maps/keep1.bsp"))))
                                       ? "1" : "0",
                                   CVAR_ROM);
    q1_temp1            = Cvar_Get("temp1", "0", 0);
    q1_saved1           = Cvar_Get("saved1", "0", CVAR_ARCHIVE);
    q1_saved2           = Cvar_Get("saved2", "0", CVAR_ARCHIVE);
    q1_saved3           = Cvar_Get("saved3", "0", CVAR_ARCHIVE);
    q1_saved4           = Cvar_Get("saved4", "0", CVAR_ARCHIVE);
    q1_savedgamecfg     = Cvar_Get("savedgamecfg", "0", CVAR_ARCHIVE);
    q1_scratch1         = Cvar_Get("scratch1", "0", 0);
    q1_scratch2         = Cvar_Get("scratch2", "0", 0);
    q1_scratch3         = Cvar_Get("scratch3", "0", 0);
    q1_scratch4         = Cvar_Get("scratch4", "0", 0);
    q1_sv_gravity       = Cvar_Get("sv_gravity", "800", 0);
    q1_sv_friction      = Cvar_Get("sv_friction", "4", 0);
    q1_sv_edgefriction  = Cvar_Get("edgefriction", "2", 0);
    q1_sv_stopspeed     = Cvar_Get("sv_stopspeed", "100", 0);
    q1_sv_maxspeed      = Cvar_Get("sv_maxspeed", "320", 0);
    q1_sv_maxvelocity   = Cvar_Get("sv_maxvelocity", "2000", 0);
    q1_sv_accelerate    = Cvar_Get("sv_accelerate", "10", 0);
    q1_sv_idealpitchscale = Cvar_Get("sv_idealpitchscale", "0.8", 0);
    q1_sv_aim           = Cvar_Get("sv_aim", "0.93", CVAR_ARCHIVE);
    q1_sv_nostep        = Cvar_Get("sv_nostep", "0", 0);
    q1_sv_cheats        = Cvar_Get("sv_cheats", "0", 0);
    Cvar_Get("external_ents", "1", CVAR_ARCHIVE);
    q1_sv_protocol      = Cvar_Get("sv_protocol", "0", 0);
    q1_sv_ticrate       = Cvar_Get("sv_ticrate", "0.0138889", CVAR_ARCHIVE);
    q1_max_edicts       = Cvar_Get("max_edicts", "8192", CVAR_ARCHIVE);
    q1_hostname         = Cvar_Get("hostname", "fnTech2 Quake", CVAR_ARCHIVE);
    q1_pausable         = Cvar_Get("pausable", "1", 0);
    if (!Com_GameIsHexen2Family()) {
        q1_hipnotic     = Cvar_Get("q1_hipnotic", "0", 0);
        q1_rogue        = Cvar_Get("q1_rogue", "0", 0);
    } else {
        q1_hipnotic     = NULL;
        q1_rogue        = NULL;
    }
    q1_port_cvar        = Cvar_Get("port", "26000", 0);
    Cvar_Get("pr_checkextension", "1", CVAR_ROM);
    q1_requested_maxplayers = COM_DEDICATED ? 8 : 1;
    cvar_t *cmdline_mp  = Cvar_FindVar("maxplayers");
    if (cmdline_mp && cmdline_mp->integer >= 1) {
        q1_requested_maxplayers = Q_clip(cmdline_mp->integer, 1, Q1_MAX_SCOREBOARD);
    }

    // Override Q2 server commands cleanly with Q1 commands when q1 profile is active
    for (const cmdreg_t *r = q1_sv_cmds; r->name; r++) {
        if (Cmd_Exists(r->name)) {
            Cmd_RemoveCommand(r->name);
        }
    }
    Cmd_Register(q1_sv_cmds);

    Q1_NET_Init();
    Q1_NET_SetRconExecutor(Q1_SV_ExecuteRconCommand);
    q1_svs.maxclients = q1_requested_maxplayers;
    q1_sv_initialized = true;
}
