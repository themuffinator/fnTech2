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
#include "common/bsp.h"
#include "common/cmd.h"
#include "common/common.h"
#include "common/console_privacy.h"
#include "common/cvar.h"
#include "common/files.h"
#include "common/game_profile.h"
#include "common/intreadwrite.h"
#include "common/math.h"
#include "common/sizebuf.h"
#include "common/zone.h"
#include "system/system.h"

#include <ctype.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define QW_STAT_ITEMS           15
#define QW_MAX_CHALLENGES       1024
#define QW_MAX_SIGNON_BUFFERS   64
#define QW_SIGNON_BUF_SIZE      512
#define QW_MAX_BACK_BUFFERS     16
#define QW_MAX_NAIL_PER_FRAME   32

typedef enum {
    QW_CS_FREE      = 0,
    QW_CS_ZOMBIE    = 1,
    QW_CS_CONNECTED = 2,
    QW_CS_SPAWNED   = 3,
} qw_client_state_t;

typedef struct {
    double                  senttime;
    float                   ping_time;
    int                     sent_seq;
    bool                    valid;
    qw_packet_entities_t    entities;
} qw_sv_frame_t;

typedef struct {
    qw_client_state_t   state;
    int                 userid;
    char                userinfo[QW_MAX_INFO_STRING];
    char                name[QW_MAX_SCOREBOARDNAME];
    int                 messagelevel;
    bool                spectator;
    int                 spec_track;

    qw_netchan_t        netchan;
    bool                send_message;
    bool                drop;
    bool                sendinfo;
    double              connection_started;
    double              localtime;
    int                 chokecount;
    int                 delta_sequence;
    int                 lossage;
    int                 old_frags;
    int                 oldbuttons;
    float               entgravity;
    float               maxspeed;
    uint32_t            checksum;

    qw_usercmd_t        lastcmd;
    q1_edict_t          *edict;
    float               spawn_parms[Q1_NUM_SPAWN_PARMS];
    int                 stats[32];

    sizebuf_t           datagram;
    byte                datagram_buf[QW_MAX_DATAGRAM];

    int                 num_backbuf;
    int                 backbuf_size[QW_MAX_BACK_BUFFERS];
    byte                backbuf_data[QW_MAX_BACK_BUFFERS][QW_MAX_MSGLEN];

    qw_sv_frame_t       frames[QW_UPDATE_BACKUP];

    /* Download state */
    byte                *download;
    int                 downloadsize;
    int                 downloadcount;
} qw_sv_client_t;

typedef struct {
    qw_netadr_t         adr;
    int                 challenge;
    double              time;
} qw_challenge_t;

static struct {
    bool                inited;
    int                 spawncount;
    int                 next_userid;
    double              realtime;
    double              next_physics_time;
    double              next_ping_update;
    double              next_heartbeat;

    char                info[QW_MAX_SERVERINFO_STRING];
    char                localinfo[QW_MAX_LOCALINFO_STRING];

    qw_sv_client_t      clients[QW_MAX_CLIENTS];
    qw_challenge_t      challenges[QW_MAX_CHALLENGES];

    qw_movevars_t       movevars;
    sizebuf_t           multicast;
    byte                multicast_buf[QW_MAX_DATAGRAM];
    sizebuf_t           reliable_datagram;
    byte                reliable_datagram_buf[QW_MAX_DATAGRAM];

    byte                signon_buffers[QW_MAX_SIGNON_BUFFERS][QW_SIGNON_BUF_SIZE];
    int                 signon_buffer_size[QW_MAX_SIGNON_BUFFERS];
    int                 num_signon_buffers;
    sizebuf_t           signon;

    qw_entity_state_t   baselines[QW_MAX_WIRE_EDICTS];
    int                 sv_playermodel;
    int                 sv_nailmodel;
    int                 sv_supernailmodel;

    /* Rcon capture */
    bool                rcon_redirect;
    char                rcon_out[1200];
    size_t              rcon_out_len;
} qw_sv;

static qw_sv_client_t  *qw_host_client;
static q1_edict_t      *qw_sv_player;
static qw_netadr_t      qw_net_from;
static byte             qw_playertouch[(Q1_MAX_EDICTS + 7) / 8];

/* Server cvars */
static cvar_t *qw_maxclients;
static cvar_t *qw_maxspectators;
static cvar_t *qw_sv_mapcheck;
static cvar_t *qw_sv_phs;
static cvar_t *qw_sv_spectalk;
static cvar_t *qw_sv_highchars;
static cvar_t *qw_sv_watervis;
static cvar_t *qw_sv_mintic;
static cvar_t *qw_sv_maxtic;
static cvar_t *qw_sv_password;
static cvar_t *qw_sv_spectator_password;
static cvar_t *qw_rcon_password;
static cvar_t *qw_allow_download;
static cvar_t *qw_allow_download_skins;
static cvar_t *qw_allow_download_models;
static cvar_t *qw_allow_download_sounds;
static cvar_t *qw_allow_download_maps;
static cvar_t *qw_sv_airaccelerate;
static cvar_t *qw_sv_wateraccelerate;
static cvar_t *qw_sv_waterfriction;
static cvar_t *qw_sv_spectatormaxspeed;
static cvar_t *qw_timeout;

/* Forward declarations */
static void QW_SV_DropClient(qw_sv_client_t *cl);
static void QW_SV_New_f(void);
static void QW_SV_UpdateServerInfo(void);

/* =========================================================================
 * Reliable write helpers with per-client backbuf overflow queue
 * ========================================================================= */

static void QW_ClientReliableCheckBlock(qw_sv_client_t *cl, int maxsize)
{
    if (!cl) {
        return;
    }
    if (cl->num_backbuf) {
        if (cl->backbuf_size[cl->num_backbuf - 1] + maxsize > QW_MAX_MSGLEN) {
            if (cl->num_backbuf < QW_MAX_BACK_BUFFERS) {
                cl->backbuf_size[cl->num_backbuf] = 0;
                cl->num_backbuf++;
            } else {
                cl->drop = true;
            }
        }
        return;
    }

    if ((int)cl->netchan.message.cursize + maxsize > (int)cl->netchan.message.maxsize) {
        cl->backbuf_size[0] = 0;
        cl->num_backbuf = 1;
    }
}

static void QW_ClientReliableWrite(qw_sv_client_t *cl, const void *data, size_t len)
{
    if (!cl || !data || !len || cl->drop) {
        return;
    }
    QW_ClientReliableCheckBlock(cl, (int)len);
    if (cl->drop) {
        return;
    }
    if (cl->num_backbuf > 0) {
        int idx = cl->num_backbuf - 1;
        if (cl->backbuf_size[idx] + (int)len <= QW_MAX_MSGLEN) {
            memcpy(cl->backbuf_data[idx] + cl->backbuf_size[idx], data, len);
            cl->backbuf_size[idx] += (int)len;
        } else {
            cl->drop = true;
        }
    } else {
        SZ_Write(&cl->netchan.message, data, len);
    }
}

static void QW_ClientReliableFlushBackbuf(qw_sv_client_t *cl)
{
    while (cl->num_backbuf > 0 && cl->netchan.message.cursize == 0) {
        int sz = cl->backbuf_size[0];
        if (sz > 0 && sz <= (int)cl->netchan.message.maxsize) {
            SZ_Write(&cl->netchan.message, cl->backbuf_data[0], (size_t)sz);
        }
        cl->num_backbuf--;
        for (int i = 0; i < cl->num_backbuf; i++) {
            cl->backbuf_size[i] = cl->backbuf_size[i + 1];
            memcpy(cl->backbuf_data[i], cl->backbuf_data[i + 1], (size_t)cl->backbuf_size[i]);
        }
    }
}

static void QW_ClientReliableWriteByte(qw_sv_client_t *cl, int c)
{
    byte b = (byte)(c & 0xff);
    QW_ClientReliableWrite(cl, &b, 1);
}

static void QW_ClientReliableWriteShort(qw_sv_client_t *cl, int c)
{
    byte b[2];
    b[0] = (byte)(c & 0xff);
    b[1] = (byte)((c >> 8) & 0xff);
    QW_ClientReliableWrite(cl, b, 2);
}

static void QW_ClientReliableWriteLong(qw_sv_client_t *cl, int c)
{
    byte b[4];
    b[0] = (byte)(c & 0xff);
    b[1] = (byte)((c >> 8) & 0xff);
    b[2] = (byte)((c >> 16) & 0xff);
    b[3] = (byte)((c >> 24) & 0xff);
    QW_ClientReliableWrite(cl, b, 4);
}

static void QW_ClientReliableWriteFloat(qw_sv_client_t *cl, float f)
{
    uint32_t u = 0;
    memcpy(&u, &f, 4);
    QW_ClientReliableWriteLong(cl, (int)u);
}

static void QW_ClientReliableWriteString(qw_sv_client_t *cl, const char *s)
{
    if (!s) {
        s = "";
    }
    QW_ClientReliableWrite(cl, s, strlen(s) + 1u);
}

static bool qw_signon_overflow_warned;

static sizebuf_t *QW_SV_SignonCheck(size_t needed)
{
    if (qw_sv.signon.cursize + needed > QW_SIGNON_BUF_SIZE - 16u) {
        qw_sv.signon_buffer_size[qw_sv.num_signon_buffers - 1] = (int)qw_sv.signon.cursize;
        if (qw_sv.num_signon_buffers < QW_MAX_SIGNON_BUFFERS) {
            int idx = qw_sv.num_signon_buffers++;
            SZ_InitWrite(&qw_sv.signon, qw_sv.signon_buffers[idx], QW_SIGNON_BUF_SIZE);
        } else {
            if (qw_sv.signon.cursize + needed <= QW_SIGNON_BUF_SIZE) {
                return &qw_sv.signon;
            }
            if (!qw_signon_overflow_warned) {
                qw_signon_overflow_warned = true;
                Com_WPrintf("QW_SV_SignonCheck: signon buffer pool (%d x %d) exhausted; dropping excess signon entries\n",
                            QW_MAX_SIGNON_BUFFERS, QW_SIGNON_BUF_SIZE);
            }
            return NULL;
        }
    }
    return &qw_sv.signon;
}

static void QW_SV_ResetSignon(void)
{
    qw_sv.num_signon_buffers = 1;
    qw_signon_overflow_warned = false;
    memset(qw_sv.signon_buffer_size, 0, sizeof(qw_sv.signon_buffer_size));
    SZ_InitWrite(&qw_sv.signon, qw_sv.signon_buffers[0], QW_SIGNON_BUF_SIZE);
}

/* =========================================================================
 * PVS / PHS helpers
 * ========================================================================= */

static visrow_t qw_fatpvs;
static int      qw_fatbytes;

static void QW_SV_AddToFatPVS(const vec3_t org, const mnode_t *node)
{
    while (node) {
        if (!node->plane) {
            const mleaf_t *leaf = (const mleaf_t *)node;
            if (leaf->cluster >= 0) {
                const byte *src;
                visrow_t row;
                if (q1_sv.worldmodel->pvs_matrix &&
                    leaf->cluster < q1_sv.worldmodel->vis->numclusters) {
                    src = q1_sv.worldmodel->pvs_matrix +
                          (size_t)leaf->cluster * (size_t)q1_sv.worldmodel->visrowsize;
                } else {
                    BSP_ClusterVis(q1_sv.worldmodel, &row, leaf->cluster, DVIS_PVS);
                    src = row.b;
                }
                int i = 0;
                for (; i + 8 <= qw_fatbytes; i += 8) {
                    uint64_t a, b;
                    memcpy(&a, qw_fatpvs.b + i, 8);
                    memcpy(&b, src + i, 8);
                    a |= b;
                    memcpy(qw_fatpvs.b + i, &a, 8);
                }
                for (; i < qw_fatbytes; i++) {
                    qw_fatpvs.b[i] |= src[i];
                }
            }
            return;
        }
        float d = PlaneDiff(org, node->plane);
        if (d > 8.0f) {
            node = node->children[0];
        } else if (d < -8.0f) {
            node = node->children[1];
        } else {
            QW_SV_AddToFatPVS(org, node->children[0]);
            node = node->children[1];
        }
    }
}

static const byte *QW_SV_FatPVS(const vec3_t org)
{
    if (!q1_sv.worldmodel || !q1_sv.worldmodel->vis) {
        memset(qw_fatpvs.b, 0xff, sizeof(qw_fatpvs.b));
        return qw_fatpvs.b;
    }
    qw_fatbytes = q1_sv.worldmodel->visrowsize;
    if (qw_fatbytes > (int)sizeof(qw_fatpvs.b)) {
        qw_fatbytes = (int)sizeof(qw_fatpvs.b);
    }
    memset(qw_fatpvs.b, 0, (size_t)qw_fatbytes);
    QW_SV_AddToFatPVS(org, q1_sv.worldmodel->nodes);
    return qw_fatpvs.b;
}

static bool QW_SV_EntityInPVS(const q1_edict_t *ent, const byte *pvs)
{
    if (!q1_sv.worldmodel || !q1_sv.worldmodel->vis || !pvs) {
        return true;
    }
    if (ent->num_leafs >= Q1_MAX_ENT_LEAFS) {
        return true;
    }
    if (ent->num_leafs <= 0) {
        const mleaf_t *leaf = BSP_PointLeaf(q1_sv.worldmodel->nodes, ent->v.origin);
        if (!leaf || leaf->cluster < 0) {
            return true;
        }
        return Q_IsBitSet(pvs, leaf->cluster) != 0;
    }
    for (int i = 0; i < ent->num_leafs; i++) {
        int c = ent->leafnums[i];
        if (c >= 0 && Q_IsBitSet(pvs, c)) {
            return true;
        }
    }
    return false;
}

/* =========================================================================
 * Builtin hooks called from qw_pr_cmds.c & q1_sv_phys.c
 * ========================================================================= */

void QW_SV_BroadcastPrint(int level, const char *text)
{
    if (!text) {
        return;
    }
    if (dedicated && dedicated->integer) {
        Com_Printf("%s", text);
    }
    for (int i = 0; i < QW_MAX_CLIENTS; i++) {
        qw_sv_client_t *cl = &qw_sv.clients[i];
        if (cl->state < QW_CS_CONNECTED) {
            continue;
        }
        if (level < cl->messagelevel) {
            continue;
        }
        QW_ClientReliableWriteByte(cl, QW_SVC_PRINT);
        QW_ClientReliableWriteByte(cl, level);
        QW_ClientReliableWriteString(cl, text);
    }
}

static void QW_SV_BroadcastPrintf(int level, const char *fmt, ...) q_printf(2, 3);
static void QW_SV_BroadcastPrintf(int level, const char *fmt, ...)
{
    char text[1024];
    va_list args;
    va_start(args, fmt);
    Q_vsnprintf(text, sizeof(text), fmt, args);
    va_end(args);
    QW_SV_BroadcastPrint(level, text);
}

void QW_SV_ClientPrint(int slot, int level, const char *text)
{
    if (slot < 0 || slot >= QW_MAX_CLIENTS || !text) {
        return;
    }
    qw_sv_client_t *cl = &qw_sv.clients[slot];
    if (cl->state < QW_CS_CONNECTED || level < cl->messagelevel) {
        return;
    }
    QW_ClientReliableWriteByte(cl, QW_SVC_PRINT);
    QW_ClientReliableWriteByte(cl, level);
    QW_ClientReliableWriteString(cl, text);
}

static void QW_SV_ClientPrintf(qw_sv_client_t *cl, int level, const char *fmt, ...) q_printf(3, 4);
static void QW_SV_ClientPrintf(qw_sv_client_t *cl, int level, const char *fmt, ...)
{
    if (!cl) {
        return;
    }
    char text[1024];
    va_list args;
    va_start(args, fmt);
    Q_vsnprintf(text, sizeof(text), fmt, args);
    va_end(args);
    QW_SV_ClientPrint((int)(cl - qw_sv.clients), level, text);
}

void QW_SV_StuffCmd(int slot, const char *text)
{
    if (slot < 0 || slot >= QW_MAX_CLIENTS || !text) {
        return;
    }
    qw_sv_client_t *cl = &qw_sv.clients[slot];
    if (cl->state < QW_CS_CONNECTED) {
        return;
    }
    QW_ClientReliableWriteByte(cl, QW_SVC_STUFFTEXT);
    QW_ClientReliableWriteString(cl, text);
}

void QW_SV_CenterPrint(int slot, const char *text)
{
    if (slot < 0 || slot >= QW_MAX_CLIENTS || !text) {
        return;
    }
    qw_sv_client_t *cl = &qw_sv.clients[slot];
    if (cl->state < QW_CS_CONNECTED) {
        return;
    }
    QW_ClientReliableWriteByte(cl, QW_SVC_CENTERPRINT);
    QW_ClientReliableWriteString(cl, text);
}

void QW_SV_Multicast(const vec3_t origin, int to)
{
    bool reliable = false;
    bool check_vis = false;
    int vis_type = DVIS_PVS;

    switch (to) {
    case QW_MULTICAST_ALL_R:
        reliable = true;
        break;
    case QW_MULTICAST_ALL:
        break;
    case QW_MULTICAST_PHS_R:
        reliable = true;
        check_vis = true;
        vis_type = DVIS_PHS;
        break;
    case QW_MULTICAST_PHS:
        check_vis = true;
        vis_type = DVIS_PHS;
        break;
    case QW_MULTICAST_PVS_R:
        reliable = true;
        check_vis = true;
        vis_type = DVIS_PVS;
        break;
    case QW_MULTICAST_PVS:
        check_vis = true;
        vis_type = DVIS_PVS;
        break;
    default:
        break;
    }

    if (qw_sv.multicast.cursize == 0) {
        return;
    }

    visrow_t vis_mask;
    const byte *vis_bits = NULL;
    if (check_vis && origin && q1_sv.worldmodel && q1_sv.worldmodel->vis) {
        const mleaf_t *l1 = BSP_PointLeaf(q1_sv.worldmodel->nodes, origin);
        if (l1 && l1->cluster >= 0) {
            if (vis_type == DVIS_PVS && q1_sv.worldmodel->pvs_matrix &&
                l1->cluster < q1_sv.worldmodel->vis->numclusters) {
                vis_bits = q1_sv.worldmodel->pvs_matrix +
                           (size_t)l1->cluster * (size_t)q1_sv.worldmodel->visrowsize;
            } else {
                BSP_ClusterVis(q1_sv.worldmodel, &vis_mask, l1->cluster, vis_type);
                vis_bits = vis_mask.b;
            }
        }
    }

    for (int i = 0; i < QW_MAX_CLIENTS; i++) {
        qw_sv_client_t *cl = &qw_sv.clients[i];
        if (cl->state != QW_CS_SPAWNED || !cl->edict) {
            continue;
        }
        if (vis_bits) {
            const mleaf_t *l2 = BSP_PointLeaf(q1_sv.worldmodel->nodes, cl->edict->v.origin);
            if (l2 && l2->cluster >= 0 && !Q_IsBitSet(vis_bits, l2->cluster)) {
                continue;
            }
        }
        if (reliable) {
            QW_ClientReliableWrite(cl, qw_sv.multicast.data, qw_sv.multicast.cursize);
        } else {
            SZ_Write(&cl->datagram, qw_sv.multicast.data, qw_sv.multicast.cursize);
        }
    }

    SZ_Clear(&qw_sv.multicast);
}

sizebuf_t *QW_SV_WriteDest(int dest)
{
    switch (dest) {
    case Q1_MSG_BROADCAST:
        return &q1_sv.datagram;
    case Q1_MSG_ONE: {
        q1_edict_t *ent = Q1_PROG_TO_EDICT(q1_pr.global_struct->msg_entity);
        int entnum = Q1_NUM_FOR_EDICT(ent);
        if (entnum < 1 || entnum > QW_MAX_CLIENTS) {
            return &qw_sv.multicast;
        }
        return &qw_sv.clients[entnum - 1].netchan.message;
    }
    case Q1_MSG_ALL:
        return &qw_sv.reliable_datagram;
    case Q1_MSG_INIT: {
        sizebuf_t *sb = QW_SV_SignonCheck(64);
        return sb ? sb : &qw_sv.multicast;
    }
    case QW_MSG_MULTICAST:
        return &qw_sv.multicast;
    default:
        return &qw_sv.multicast;
    }
}

void QW_SV_StartSound(q1_edict_t *entity, int channel, const char *sample,
                      int volume, float attenuation)
{
    if (!entity || !sample || !sample[0]) {
        return;
    }
    volume = Q_clip(volume, 0, 255);
    attenuation = Q_clipf(attenuation, 0.0f, 4.0f);
    channel = Q_clip(channel, 0, 15);

    int sound_num = Q1_SV_SoundIndex(sample);
    if (sound_num <= 0 || sound_num >= QW_MAX_SOUNDS) {
        return;
    }

    int ent = Q1_NUM_FOR_EDICT(entity);
    bool reliable = false;
    bool use_phs = (qw_sv_phs && qw_sv_phs->integer != 0);
    if (channel & 8) {
        reliable = true;
        use_phs = false;
        channel &= 7;
    }

    int wire_chan = ((ent & 1023) << 3) | (channel & 7);
    if (volume != QW_DEFAULT_SOUND_VOL) {
        wire_chan |= QW_SND_VOLUME;
    }
    if (attenuation != QW_DEFAULT_SOUND_ATTEN) {
        wire_chan |= QW_SND_ATTENUATION;
    }

    vec3_t origin;
    if ((int)entity->v.solid == Q1_SOLID_BSP) {
        for (int i = 0; i < 3; i++) {
            origin[i] = entity->v.origin[i] + 0.5f * (entity->v.mins[i] + entity->v.maxs[i]);
        }
    } else {
        VectorCopy(entity->v.origin, origin);
    }

    SZ_WriteByte(&qw_sv.multicast, QW_SVC_SOUND);
    SZ_WriteShort(&qw_sv.multicast, wire_chan);
    if (wire_chan & QW_SND_VOLUME) {
        SZ_WriteByte(&qw_sv.multicast, volume);
    }
    if (wire_chan & QW_SND_ATTENUATION) {
        SZ_WriteByte(&qw_sv.multicast, (int)(attenuation * 64.0f));
    }
    SZ_WriteByte(&qw_sv.multicast, sound_num);
    for (int i = 0; i < 3; i++) {
        Q1_MSG_WriteCoord(&qw_sv.multicast, origin[i], 0u);
    }

    if (use_phs) {
        QW_SV_Multicast(origin, reliable ? QW_MULTICAST_PHS_R : QW_MULTICAST_PHS);
    } else {
        QW_SV_Multicast(origin, reliable ? QW_MULTICAST_ALL_R : QW_MULTICAST_ALL);
    }
}

void QW_SV_MakeStatic(q1_edict_t *ent)
{
    if (!ent) {
        return;
    }
    int modelidx = Q1_SV_ModelIndex(Q1_PR_GetString(ent->v.model));
    sizebuf_t *sb = QW_SV_SignonCheck(32);
    if (!sb) {
        return;
    }
    SZ_WriteByte(sb, QW_SVC_SPAWNSTATIC);
    SZ_WriteByte(sb, modelidx & 255);
    SZ_WriteByte(sb, (int)ent->v.frame & 255);
    SZ_WriteByte(sb, (int)ent->v.colormap & 255);
    SZ_WriteByte(sb, (int)ent->v.skin & 255);
    for (int i = 0; i < 3; i++) {
        Q1_MSG_WriteCoord(sb, ent->v.origin[i], 0u);
        Q1_MSG_WriteAngle(sb, ent->v.angles[i], 0u);
    }
}

void QW_SV_AmbientSound(const vec3_t pos, const char *sample, float vol, float atten)
{
    int soundnum = Q1_SV_SoundIndex(sample);
    if (soundnum <= 0 || soundnum >= QW_MAX_SOUNDS) {
        return;
    }
    sizebuf_t *sb = QW_SV_SignonCheck(16);
    if (!sb) {
        return;
    }
    SZ_WriteByte(sb, QW_SVC_SPAWNSTATICSOUND);
    for (int i = 0; i < 3; i++) {
        Q1_MSG_WriteCoord(sb, pos[i], 0u);
    }
    SZ_WriteByte(sb, soundnum);
    SZ_WriteByte(sb, Q_clip((int)(vol * 255.0f), 0, 255));
    SZ_WriteByte(sb, Q_clip((int)(atten * 64.0f), 0, 255));
}

void QW_SV_AddBaseline(q1_edict_t *ent)
{
    int idx = Q1_NUM_FOR_EDICT(ent);
    if (idx <= 0 || idx >= QW_MAX_WIRE_EDICTS) {
        return;
    }
    qw_entity_state_t *base = &qw_sv.baselines[idx];
    memset(base, 0, sizeof(*base));
    base->number = idx;
    VectorCopy(ent->v.origin, base->origin);
    VectorCopy(ent->v.angles, base->angles);
    base->modelindex = (int)ent->v.modelindex;
    base->frame = (int)ent->v.frame;
    base->colormap = (int)ent->v.colormap;
    base->skinnum = (int)ent->v.skin;
    base->effects = (int)ent->v.effects;

    sizebuf_t *sb = QW_SV_SignonCheck(32);
    if (!sb) {
        return;
    }
    SZ_WriteByte(sb, QW_SVC_SPAWNBASELINE);
    SZ_WriteShort(sb, idx);
    SZ_WriteByte(sb, base->modelindex & 255);
    SZ_WriteByte(sb, base->frame & 255);
    SZ_WriteByte(sb, base->colormap & 255);
    SZ_WriteByte(sb, base->skinnum & 255);
    for (int i = 0; i < 3; i++) {
        Q1_MSG_WriteCoord(sb, base->origin[i], 0u);
        Q1_MSG_WriteAngle(sb, base->angles[i], 0u);
    }
}

void QW_SV_ChangeLevel(const char *mapname)
{
    if (!mapname || !mapname[0] || q1_svs.changelevel_issued) {
        return;
    }
    q1_svs.changelevel_issued = true;
    Cbuf_AddText(&cmd_buffer, va("map %s\n", mapname));
}

void QW_SV_SetSpawnParms(q1_edict_t *ent)
{
    int i = Q1_NUM_FOR_EDICT(ent);
    if (i < 1 || i > QW_MAX_CLIENTS) {
        return;
    }
    qw_sv_client_t *cl = &qw_sv.clients[i - 1];
    for (int j = 0; j < Q1_NUM_SPAWN_PARMS; j++) {
        (&q1_pr.global_struct->parm1)[j] = cl->spawn_parms[j];
    }
}

void QW_SV_LogFrag(q1_edict_t *killer, q1_edict_t *victim)
{
    int k = killer ? Q1_NUM_FOR_EDICT(killer) : 0;
    int v = victim ? Q1_NUM_FOR_EDICT(victim) : 0;
    if (k < 1 || k > QW_MAX_CLIENTS || v < 1 || v > QW_MAX_CLIENTS) {
        return;
    }
    Com_DPrintf("QW frag: \"%s\" -> \"%s\"\n",
                qw_sv.clients[k - 1].name, qw_sv.clients[v - 1].name);
}

const char *QW_SV_InfoKey(q1_edict_t *ent, const char *key)
{
    if (!key || !key[0]) {
        return "";
    }
    int entnum = ent ? Q1_NUM_FOR_EDICT(ent) : 0;
    if (entnum == 0) {
        const char *v = QW_Info_ValueForKey(qw_sv.info, key);
        if (!v[0]) {
            v = QW_Info_ValueForKey(qw_sv.localinfo, key);
        }
        return v;
    }
    if (entnum >= 1 && entnum <= QW_MAX_CLIENTS) {
        qw_sv_client_t *cl = &qw_sv.clients[entnum - 1];
        if (!strcmp(key, "ip")) {
            return QW_NET_BaseAdrToString(&cl->netchan.remote_address);
        }
        if (!strcmp(key, "ping")) {
            static char pbuf[32];
            int total = 0, count = 0;
            for (int i = 0; i < QW_UPDATE_BACKUP; i++) {
                if (cl->frames[i].ping_time > 0.0f) {
                    total += (int)(cl->frames[i].ping_time * 1000.0f);
                    count++;
                }
            }
            Q_snprintf(pbuf, sizeof(pbuf), "%d", count ? (total / count) : 0);
            return pbuf;
        }
        return QW_Info_ValueForKey(cl->userinfo, key);
    }
    return "";
}

bool QW_SV_ClientNoAim(const q1_edict_t *ent)
{
    if (!ent) {
        return false;
    }
    int entnum = Q1_NUM_FOR_EDICT(ent);
    if (entnum < 1 || entnum > QW_MAX_CLIENTS) {
        return false;
    }
    const char *v = QW_Info_ValueForKey(qw_sv.clients[entnum - 1].userinfo, "noaim");
    return v[0] && atoi(v) != 0;
}

/* =========================================================================
 * Client info & serverinfo synchronization
 * ========================================================================= */

static void QW_SV_ExtractFromUserinfo(qw_sv_client_t *cl)
{
    const char *name = QW_Info_ValueForKey(cl->userinfo, "name");
    if (!name[0]) {
        name = "unnamed";
    }
    Q_strlcpy(cl->name, name, sizeof(cl->name));
    if (cl->edict) {
        cl->edict->v.netname = Q1_PR_SetEngineString(cl->name);
    }

    const char *rate_s = QW_Info_ValueForKey(cl->userinfo, "rate");
    int rate = rate_s[0] ? atoi(rate_s) : 2500;
    if (rate < 500) rate = 500;
    if (rate > 100000) rate = 100000;
    cl->netchan.rate = 1.0 / (double)rate;

    const char *msg_s = QW_Info_ValueForKey(cl->userinfo, "msg");
    cl->messagelevel = msg_s[0] ? atoi(msg_s) : 0;
}

static void QW_SV_FullClientUpdateToClient(qw_sv_client_t *client, qw_sv_client_t *cl)
{
    int slot = (int)(client - qw_sv.clients);
    char info[QW_MAX_INFO_STRING];
    Q_strlcpy(info, client->userinfo, sizeof(info));
    QW_Info_RemovePrefixedKeys(info, '_');

    QW_ClientReliableWriteByte(cl, QW_SVC_UPDATEFRAGS);
    QW_ClientReliableWriteByte(cl, slot);
    QW_ClientReliableWriteShort(cl, client->old_frags);

    QW_ClientReliableWriteByte(cl, QW_SVC_UPDATEPING);
    QW_ClientReliableWriteByte(cl, slot);
    int ping = 0, count = 0;
    for (int i = 0; i < QW_UPDATE_BACKUP; i++) {
        if (client->frames[i].ping_time > 0.0f) {
            ping += (int)(client->frames[i].ping_time * 1000.0f);
            count++;
        }
    }
    QW_ClientReliableWriteShort(cl, count ? (ping / count) : 0);

    QW_ClientReliableWriteByte(cl, QW_SVC_UPDATEPL);
    QW_ClientReliableWriteByte(cl, slot);
    QW_ClientReliableWriteByte(cl, client->lossage);

    QW_ClientReliableWriteByte(cl, QW_SVC_UPDATEENTERTIME);
    QW_ClientReliableWriteByte(cl, slot);
    QW_ClientReliableWriteFloat(cl, (float)(qw_sv.realtime - client->connection_started));

    QW_ClientReliableWriteByte(cl, QW_SVC_UPDATEUSERINFO);
    QW_ClientReliableWriteByte(cl, slot);
    QW_ClientReliableWriteLong(cl, client->userid);
    QW_ClientReliableWriteString(cl, info);
}

static void QW_SV_FullClientUpdate(qw_sv_client_t *client, sizebuf_t *buf)
{
    int slot = (int)(client - qw_sv.clients);
    char info[QW_MAX_INFO_STRING];
    Q_strlcpy(info, client->userinfo, sizeof(info));
    QW_Info_RemovePrefixedKeys(info, '_');

    SZ_WriteByte(buf, QW_SVC_UPDATEFRAGS);
    SZ_WriteByte(buf, slot);
    SZ_WriteShort(buf, client->old_frags);

    SZ_WriteByte(buf, QW_SVC_UPDATEPING);
    SZ_WriteByte(buf, slot);
    SZ_WriteShort(buf, 0);

    SZ_WriteByte(buf, QW_SVC_UPDATEPL);
    SZ_WriteByte(buf, slot);
    SZ_WriteByte(buf, client->lossage);

    SZ_WriteByte(buf, QW_SVC_UPDATEENTERTIME);
    SZ_WriteByte(buf, slot);
    Q1_MSG_WriteFloat(buf, (float)(qw_sv.realtime - client->connection_started));

    SZ_WriteByte(buf, QW_SVC_UPDATEUSERINFO);
    SZ_WriteByte(buf, slot);
    SZ_WriteLong(buf, client->userid);
    SZ_WriteString(buf, info);
}

static void QW_SV_SetServerInfoKey(const char *key, const char *val)
{
    if (!key || !key[0]) {
        return;
    }
    const char *cur = QW_Info_ValueForKey(qw_sv.info, key);
    if (!strcmp(cur, val ? val : "")) {
        return;
    }
    if (!QW_Info_SetValueForStarKey(qw_sv.info, key, val ? val : "", sizeof(qw_sv.info))) {
        return;
    }
    if (q1_sv.active) {
        SZ_WriteByte(&qw_sv.reliable_datagram, QW_SVC_SERVERINFO);
        SZ_WriteString(&qw_sv.reliable_datagram, key);
        SZ_WriteString(&qw_sv.reliable_datagram, val ? val : "");
    }
}

static void QW_SV_UpdateServerInfo(void)
{
    QW_SV_SetServerInfoKey("*version", "fnTech2 QW 2.40");
    QW_SV_SetServerInfoKey("*gamedir", FS_ServerGameDir());
    QW_SV_SetServerInfoKey("hostname", q1_hostname ? q1_hostname->string : "fnTech2 QW Server");
    if (q1_sv.name[0]) {
        QW_SV_SetServerInfoKey("map", q1_sv.name);
    }
    QW_SV_SetServerInfoKey("maxclients", va("%d", qw_maxclients ? qw_maxclients->integer : 8));
    QW_SV_SetServerInfoKey("maxspectators", va("%d", qw_maxspectators ? qw_maxspectators->integer : 8));
    QW_SV_SetServerInfoKey("deathmatch", va("%d", q1_deathmatch ? q1_deathmatch->integer : 1));
    QW_SV_SetServerInfoKey("teamplay", va("%d", q1_teamplay ? q1_teamplay->integer : 0));
    QW_SV_SetServerInfoKey("timelimit", va("%d", q1_timelimit ? q1_timelimit->integer : 0));
    QW_SV_SetServerInfoKey("fraglimit", va("%d", q1_fraglimit ? q1_fraglimit->integer : 0));
    QW_SV_SetServerInfoKey("samelevel", va("%d", q1_samelevel ? q1_samelevel->integer : 0));
    QW_SV_SetServerInfoKey("watervis", va("%d", qw_sv_watervis ? qw_sv_watervis->integer : 0));
}

/* =========================================================================
 * Signon & user string commands
 * ========================================================================= */

static void QW_SV_New_f(void)
{
    if (!qw_host_client || qw_host_client->state == QW_CS_SPAWNED) {
        return;
    }
    qw_host_client->state = QW_CS_CONNECTED;
    qw_host_client->connection_started = qw_sv.realtime;
    qw_host_client->num_backbuf = 0;
    SZ_Clear(&qw_host_client->netchan.message);

    const char *gamedir = QW_Info_ValueForKey(qw_sv.info, "*gamedir");
    if (!gamedir[0]) {
        gamedir = "qw";
    }

    sizebuf_t *m = &qw_host_client->netchan.message;
    SZ_WriteByte(m, QW_SVC_SERVERDATA);
    SZ_WriteLong(m, QW_PROTOCOL_VERSION);
    SZ_WriteLong(m, qw_sv.spawncount);
    SZ_WriteString(m, gamedir);

    int playernum = (int)(qw_host_client - qw_sv.clients);
    if (qw_host_client->spectator) {
        playernum |= 128;
    }
    SZ_WriteByte(m, playernum);

    const char *levelname = (q1_sv.edicts && q1_pr.progs)
                                ? Q1_PR_GetString(Q1_EDICT_NUM(0)->v.message)
                                : q1_sv.name;
    SZ_WriteString(m, levelname ? levelname : "");

    Q1_MSG_WriteFloat(m, qw_sv.movevars.gravity);
    Q1_MSG_WriteFloat(m, qw_sv.movevars.stopspeed);
    Q1_MSG_WriteFloat(m, qw_sv.movevars.maxspeed);
    Q1_MSG_WriteFloat(m, qw_sv.movevars.spectatormaxspeed);
    Q1_MSG_WriteFloat(m, qw_sv.movevars.accelerate);
    Q1_MSG_WriteFloat(m, qw_sv.movevars.airaccelerate);
    Q1_MSG_WriteFloat(m, qw_sv.movevars.wateraccelerate);
    Q1_MSG_WriteFloat(m, qw_sv.movevars.friction);
    Q1_MSG_WriteFloat(m, qw_sv.movevars.waterfriction);
    Q1_MSG_WriteFloat(m, qw_sv.movevars.entgravity);

    SZ_WriteByte(m, QW_SVC_CDTRACK);
    SZ_WriteByte(m, q1_sv.edicts ? (int)Q1_EDICT_NUM(0)->v.sounds : 0);

    SZ_WriteByte(m, QW_SVC_STUFFTEXT);
    SZ_WriteString(m, va("fullserverinfo \"%s\"\n", qw_sv.info));
}

static void QW_SV_Soundlist_f(void)
{
    if (!qw_host_client || qw_host_client->state != QW_CS_CONNECTED) {
        return;
    }
    if (atoi(Cmd_Argv(1)) != qw_sv.spawncount) {
        QW_SV_New_f();
        return;
    }
    int n = atoi(Cmd_Argv(2));
    if (n < 0 || n >= QW_MAX_SOUNDS - 1) {
        n = 0;
    }

    qw_host_client->num_backbuf = 0;
    SZ_Clear(&qw_host_client->netchan.message);
    sizebuf_t *m = &qw_host_client->netchan.message;

    SZ_WriteByte(m, QW_SVC_SOUNDLIST);
    SZ_WriteByte(m, n);
    int idx = 1 + n;
    while (idx < QW_MAX_SOUNDS && q1_sv.sound_precache[idx][0] && m->cursize < QW_MAX_MSGLEN / 2) {
        SZ_WriteString(m, q1_sv.sound_precache[idx]);
        idx++;
        n++;
    }
    SZ_WriteByte(m, 0);
    SZ_WriteByte(m, (idx < QW_MAX_SOUNDS && q1_sv.sound_precache[idx][0]) ? n : 0);
}

static void QW_SV_Modellist_f(void)
{
    if (!qw_host_client || qw_host_client->state != QW_CS_CONNECTED) {
        return;
    }
    if (atoi(Cmd_Argv(1)) != qw_sv.spawncount) {
        QW_SV_New_f();
        return;
    }
    int n = atoi(Cmd_Argv(2));
    if (n < 0 || n >= QW_MAX_MODELS - 1) {
        n = 0;
    }

    qw_host_client->num_backbuf = 0;
    SZ_Clear(&qw_host_client->netchan.message);
    sizebuf_t *m = &qw_host_client->netchan.message;

    SZ_WriteByte(m, QW_SVC_MODELLIST);
    SZ_WriteByte(m, n);
    int idx = 1 + n;
    while (idx < QW_MAX_MODELS && q1_sv.model_precache[idx][0] && m->cursize < QW_MAX_MSGLEN / 2) {
        SZ_WriteString(m, q1_sv.model_precache[idx]);
        idx++;
        n++;
    }
    SZ_WriteByte(m, 0);
    SZ_WriteByte(m, (idx < QW_MAX_MODELS && q1_sv.model_precache[idx][0]) ? n : 0);
}

static void QW_SV_PreSpawn_f(void)
{
    if (!qw_host_client || qw_host_client->state != QW_CS_CONNECTED) {
        return;
    }
    if (atoi(Cmd_Argv(1)) != qw_sv.spawncount) {
        QW_SV_New_f();
        return;
    }
    int buf = atoi(Cmd_Argv(2));
    if (buf < 0 || buf >= qw_sv.num_signon_buffers) {
        buf = 0;
    }

    if (buf == 0) {
        uint32_t check = (uint32_t)strtoul(Cmd_Argv(3), NULL, 10);
        if (Cmd_Argv(3)[0] == '-') {
            check = (uint32_t)atoi(Cmd_Argv(3));
        }
        if (qw_sv_mapcheck && qw_sv_mapcheck->integer != 0 &&
            q1_sv.worldmodel && q1_sv.worldmodel->q1_data) {
            uint32_t c1 = q1_sv.worldmodel->q1_data->qw_checksum;
            uint32_t c2 = q1_sv.worldmodel->q1_data->qw_checksum2;
            if (check != c1 && check != c2) {
                QW_SV_ClientPrintf(qw_host_client, QW_PRINT_HIGH,
                    "Map model file does not match (%s), %u != %u/%u.\n",
                    q1_sv.modelname, check, c1, c2);
                QW_SV_DropClient(qw_host_client);
                return;
            }
        }
        qw_host_client->checksum = check;
    }

    qw_host_client->num_backbuf = 0;
    SZ_Clear(&qw_host_client->netchan.message);
    SZ_Write(&qw_host_client->netchan.message,
             qw_sv.signon_buffers[buf],
             (size_t)qw_sv.signon_buffer_size[buf]);

    buf++;
    SZ_WriteByte(&qw_host_client->netchan.message, QW_SVC_STUFFTEXT);
    if (buf >= qw_sv.num_signon_buffers) {
        SZ_WriteString(&qw_host_client->netchan.message, va("cmd spawn %d 0\n", qw_sv.spawncount));
    } else {
        SZ_WriteString(&qw_host_client->netchan.message, va("cmd prespawn %d %d\n", qw_sv.spawncount, buf));
    }
}

static void QW_SV_Spawn_f(void)
{
    if (!qw_host_client || qw_host_client->state != QW_CS_CONNECTED) {
        return;
    }
    if (atoi(Cmd_Argv(1)) != qw_sv.spawncount) {
        QW_SV_New_f();
        return;
    }
    int n = atoi(Cmd_Argv(2));
    if (n < 0 || n > QW_MAX_CLIENTS) {
        QW_SV_New_f();
        return;
    }

    SZ_Clear(&qw_host_client->netchan.message);
    qw_host_client->num_backbuf = 0;

    for (int i = n; i < QW_MAX_CLIENTS; i++) {
        QW_SV_FullClientUpdateToClient(&qw_sv.clients[i], qw_host_client);
    }

    for (int i = 0; i < Q1_MAX_LIGHTSTYLES; i++) {
        QW_ClientReliableWriteByte(qw_host_client, QW_SVC_LIGHTSTYLE);
        QW_ClientReliableWriteByte(qw_host_client, i);
        QW_ClientReliableWriteString(qw_host_client, q1_sv.lightstyles[i]);
    }

    q1_edict_t *ent = qw_host_client->edict;
    Q1_ED_ClearEdict(ent);
    ent->v.colormap = (float)Q1_NUM_FOR_EDICT(ent);
    ent->v.netname = Q1_PR_SetEngineString(qw_host_client->name);

    qw_host_client->entgravity = 1.0f;
    if (q1_pr.ofs_gravity >= 0) {
        q1_eval_t *v = Q1_GetEdictFieldValue(ent, q1_pr.ofs_gravity);
        if (v) v->_float = 1.0f;
    }
    qw_host_client->maxspeed = qw_sv.movevars.maxspeed;
    if (q1_pr.ofs_maxspeed >= 0) {
        q1_eval_t *v = Q1_GetEdictFieldValue(ent, q1_pr.ofs_maxspeed);
        if (v) v->_float = qw_sv.movevars.maxspeed;
    }

    memset(qw_host_client->stats, 0, sizeof(qw_host_client->stats));
    int init_stats[4][2] = {
        { Q1_STAT_TOTALSECRETS,  (int)q1_pr.global_struct->total_secrets },
        { Q1_STAT_TOTALMONSTERS, (int)q1_pr.global_struct->total_monsters },
        { Q1_STAT_SECRETS,       (int)q1_pr.global_struct->found_secrets },
        { Q1_STAT_MONSTERS,      (int)q1_pr.global_struct->killed_monsters },
    };
    for (int i = 0; i < 4; i++) {
        QW_ClientReliableWriteByte(qw_host_client, QW_SVC_UPDATESTATLONG);
        QW_ClientReliableWriteByte(qw_host_client, init_stats[i][0]);
        QW_ClientReliableWriteLong(qw_host_client, init_stats[i][1]);
    }

    QW_ClientReliableWriteByte(qw_host_client, QW_SVC_STUFFTEXT);
    QW_ClientReliableWriteString(qw_host_client, "skins\n");
}

static void QW_SV_SpawnSpectator(q1_edict_t *ent)
{
    VectorClear(ent->v.origin);
    VectorSet(ent->v.view_ofs, 0.0f, 0.0f, 22.0f);
    for (int i = QW_MAX_CLIENTS + 1; i < q1_sv.num_edicts; i++) {
        q1_edict_t *e = Q1_EDICT_NUM(i);
        if (e->free) continue;
        const char *cn = Q1_PR_GetString(e->v.classname);
        if (!strcmp(cn, "info_player_start") || !strcmp(cn, "info_player_deathmatch")) {
            VectorCopy(e->v.origin, ent->v.origin);
            return;
        }
    }
}

static void QW_SV_Begin_f(void)
{
    if (!qw_host_client || qw_host_client->state == QW_CS_SPAWNED) {
        return;
    }
    if (atoi(Cmd_Argv(1)) != qw_sv.spawncount) {
        QW_SV_New_f();
        return;
    }

    qw_host_client->state = QW_CS_SPAWNED;
    qw_sv_player = qw_host_client->edict;

    if (qw_host_client->spectator) {
        QW_SV_SpawnSpectator(qw_sv_player);
        if (q1_pr.fn_SpectatorConnect) {
            for (int i = 0; i < Q1_NUM_SPAWN_PARMS; i++) {
                (&q1_pr.global_struct->parm1)[i] = qw_host_client->spawn_parms[i];
            }
            q1_pr.global_struct->time = (float)q1_sv.time;
            q1_pr.global_struct->self = Q1_EDICT_TO_PROG(qw_sv_player);
            Q1_PR_ExecuteProgram(q1_pr.fn_SpectatorConnect);
        }
    } else {
        for (int i = 0; i < Q1_NUM_SPAWN_PARMS; i++) {
            (&q1_pr.global_struct->parm1)[i] = qw_host_client->spawn_parms[i];
        }
        q1_pr.global_struct->time = (float)q1_sv.time;
        q1_pr.global_struct->self = Q1_EDICT_TO_PROG(qw_sv_player);
        if (q1_pr.global_struct->ClientConnect) {
            Q1_PR_ExecuteProgram(q1_pr.global_struct->ClientConnect);
        }
        q1_pr.global_struct->time = (float)q1_sv.time;
        q1_pr.global_struct->self = Q1_EDICT_TO_PROG(qw_sv_player);
        if (q1_pr.global_struct->PutClientInServer) {
            Q1_PR_ExecuteProgram(q1_pr.global_struct->PutClientInServer);
        }
    }

    SZ_Clear(&qw_host_client->datagram);
    qw_host_client->sendinfo = true;
}

static void QW_SV_NextDownload_f(void)
{
    if (!qw_host_client || !qw_host_client->download) {
        return;
    }
    int r = qw_host_client->downloadsize - qw_host_client->downloadcount;
    if (r > 768) {
        r = 768;
    }
    int percent = (qw_host_client->downloadsize > 0)
                      ? (int)((int64_t)qw_host_client->downloadcount * 100 / (int64_t)qw_host_client->downloadsize)
                      : 100;
    if (r <= 0) {
        percent = 100;
    }

    QW_ClientReliableWriteByte(qw_host_client, QW_SVC_DOWNLOAD);
    QW_ClientReliableWriteShort(qw_host_client, r);
    QW_ClientReliableWriteByte(qw_host_client, percent);
    if (r > 0) {
        QW_ClientReliableWrite(qw_host_client,
                               qw_host_client->download + qw_host_client->downloadcount,
                               (size_t)r);
        qw_host_client->downloadcount += r;
    }

    if (qw_host_client->downloadcount >= qw_host_client->downloadsize) {
        FS_FreeFile(qw_host_client->download);
        qw_host_client->download = NULL;
        qw_host_client->downloadsize = 0;
        qw_host_client->downloadcount = 0;
    }
}

static void QW_SV_BeginDownload_f(void)
{
    if (!qw_host_client) {
        return;
    }
    const char *name = Cmd_Argv(1);
    bool allowed = (qw_allow_download && qw_allow_download->integer != 0) &&
                   QW_ValidateDownloadPath(name);
    if (allowed) {
        if (!Q_strncasecmp(name, "skins/", 6) && qw_allow_download_skins && !qw_allow_download_skins->integer) {
            allowed = false;
        } else if ((!Q_strncasecmp(name, "progs/", 6) || !Q_strncasecmp(name, "models/", 7)) &&
                   qw_allow_download_models && !qw_allow_download_models->integer) {
            allowed = false;
        } else if (!Q_strncasecmp(name, "sound/", 6) && qw_allow_download_sounds && !qw_allow_download_sounds->integer) {
            allowed = false;
        } else if (!Q_strncasecmp(name, "maps/", 5) && qw_allow_download_maps && !qw_allow_download_maps->integer) {
            allowed = false;
        }
    }

    if (qw_host_client->download) {
        FS_FreeFile(qw_host_client->download);
        qw_host_client->download = NULL;
    }

    if (!allowed) {
        QW_ClientReliableWriteByte(qw_host_client, QW_SVC_DOWNLOAD);
        QW_ClientReliableWriteShort(qw_host_client, -1);
        QW_ClientReliableWriteByte(qw_host_client, 0);
        return;
    }

    int len = FS_LoadFile(name, (void **)&qw_host_client->download);
    if (!qw_host_client->download || len <= 0) {
        if (qw_host_client->download) {
            FS_FreeFile(qw_host_client->download);
            qw_host_client->download = NULL;
        }
        QW_ClientReliableWriteByte(qw_host_client, QW_SVC_DOWNLOAD);
        QW_ClientReliableWriteShort(qw_host_client, -1);
        QW_ClientReliableWriteByte(qw_host_client, 0);
        return;
    }

    qw_host_client->downloadsize = len;
    qw_host_client->downloadcount = 0;
    QW_SV_NextDownload_f();
}

static void QW_SV_Say(bool teamonly)
{
    if (!qw_host_client || Cmd_Argc() < 2) {
        return;
    }
    const char *raw = Cmd_Args();
    char clean[256];
    Q_strlcpy(clean, raw ? raw : "", sizeof(clean));
    if (clean[0] == '"') {
        size_t l = strlen(clean);
        if (l >= 2 && clean[l - 1] == '"') {
            clean[l - 1] = '\0';
        }
        memmove(clean, clean + 1, strlen(clean));
    }

    const char *sender_team = QW_Info_ValueForKey(qw_host_client->userinfo, "team");
    char msg[320];
    if (qw_host_client->spectator) {
        Q_snprintf(msg, sizeof(msg), "[SPEC] %s: %s\n", qw_host_client->name, clean);
    } else if (teamonly) {
        Q_snprintf(msg, sizeof(msg), "(%s): %s\n", qw_host_client->name, clean);
    } else {
        Q_snprintf(msg, sizeof(msg), "%s: %s\n", qw_host_client->name, clean);
    }

    Com_Printf("%s", msg);

    for (int i = 0; i < QW_MAX_CLIENTS; i++) {
        qw_sv_client_t *cl = &qw_sv.clients[i];
        if (cl->state != QW_CS_SPAWNED) {
            continue;
        }
        if (qw_host_client->spectator && !cl->spectator &&
            qw_sv_spectalk && !qw_sv_spectalk->integer) {
            continue;
        }
        if (teamonly && !qw_host_client->spectator) {
            if (cl->spectator) {
                continue;
            }
            const char *t = QW_Info_ValueForKey(cl->userinfo, "team");
            if (strcmp(sender_team, t) != 0) {
                continue;
            }
        }
        QW_SV_ClientPrint(i, QW_PRINT_CHAT, msg);
    }
}

static void QW_SV_SetInfo_f(void)
{
    if (!qw_host_client || Cmd_Argc() < 3) {
        return;
    }
    const char *key = Cmd_Argv(1);
    const char *val = Cmd_Argv(2);
    if (key[0] == '*') {
        return;
    }

    char oldval[QW_MAX_INFO_KEY];
    Q_strlcpy(oldval, QW_Info_ValueForKey(qw_host_client->userinfo, key), sizeof(oldval));
    if (!QW_Info_SetValueForKey(qw_host_client->userinfo, key, val, sizeof(qw_host_client->userinfo))) {
        return;
    }
    const char *newval = QW_Info_ValueForKey(qw_host_client->userinfo, key);
    if (!strcmp(oldval, newval)) {
        return;
    }

    QW_SV_ExtractFromUserinfo(qw_host_client);

    if (key[0] != '_') {
        int slot = (int)(qw_host_client - qw_sv.clients);
        SZ_WriteByte(&qw_sv.reliable_datagram, QW_SVC_SETINFO);
        SZ_WriteByte(&qw_sv.reliable_datagram, slot);
        SZ_WriteString(&qw_sv.reliable_datagram, key);
        SZ_WriteString(&qw_sv.reliable_datagram, newval);
    }
}

static void QW_SV_ExecuteUserCommand(const char *s)
{
    if (!s || !s[0] || !qw_host_client) {
        return;
    }
    Cmd_TokenizeString(s, false);
    if (Cmd_Argc() < 1) {
        return;
    }

    const char *cmd = Cmd_Argv(0);
    if (!strcmp(cmd, "new")) {
        QW_SV_New_f();
    } else if (!strcmp(cmd, "soundlist")) {
        QW_SV_Soundlist_f();
    } else if (!strcmp(cmd, "modellist")) {
        QW_SV_Modellist_f();
    } else if (!strcmp(cmd, "prespawn")) {
        QW_SV_PreSpawn_f();
    } else if (!strcmp(cmd, "spawn")) {
        QW_SV_Spawn_f();
    } else if (!strcmp(cmd, "begin")) {
        QW_SV_Begin_f();
    } else if (!strcmp(cmd, "drop")) {
        QW_SV_DropClient(qw_host_client);
    } else if (!strcmp(cmd, "download")) {
        QW_SV_BeginDownload_f();
    } else if (!strcmp(cmd, "nextdl")) {
        QW_SV_NextDownload_f();
    } else if (!strcmp(cmd, "setinfo")) {
        QW_SV_SetInfo_f();
    } else if (!strcmp(cmd, "say")) {
        QW_SV_Say(false);
    } else if (!strcmp(cmd, "say_team")) {
        QW_SV_Say(true);
    } else if (!strcmp(cmd, "kill")) {
        if (!qw_host_client->spectator && qw_host_client->state == QW_CS_SPAWNED &&
            qw_sv_player && qw_sv_player->v.health > 0.0f && q1_pr.global_struct->ClientKill) {
            q1_pr.global_struct->time = (float)q1_sv.time;
            q1_pr.global_struct->self = Q1_EDICT_TO_PROG(qw_sv_player);
            Q1_PR_ExecuteProgram(q1_pr.global_struct->ClientKill);
        }
    } else if (!strcmp(cmd, "pause")) {
        if (q1_pausable && q1_pausable->integer) {
            q1_sv.paused = !q1_sv.paused;
            QW_SV_BroadcastPrintf(QW_PRINT_HIGH, "%s %spaused the game\n",
                                  qw_host_client->name, q1_sv.paused ? "" : "un");
            SZ_WriteByte(&qw_sv.reliable_datagram, QW_SVC_SETPAUSE);
            SZ_WriteByte(&qw_sv.reliable_datagram, q1_sv.paused ? 1 : 0);
        } else {
            QW_SV_ClientPrintf(qw_host_client, QW_PRINT_HIGH, "Pause is not allowed.\n");
        }
    } else if (!strcmp(cmd, "ptrack")) {
        if (qw_host_client->spectator) {
            int track = (Cmd_Argc() >= 2) ? atoi(Cmd_Argv(1)) : 0;
            if (track < 0 || track > QW_MAX_CLIENTS) {
                track = 0;
            }
            qw_host_client->spec_track = track;
        }
    } else if (!strcmp(cmd, "msg")) {
        if (Cmd_Argc() >= 2) {
            qw_host_client->messagelevel = atoi(Cmd_Argv(1));
        }
    } else if (!strcmp(cmd, "serverinfo")) {
        QW_SV_ClientPrintf(qw_host_client, QW_PRINT_HIGH, "%s\n", qw_sv.info);
    } else if (!strcmp(cmd, "pmodel") || !strcmp(cmd, "emodel")) {
        /* Accepted cleanly; checksums verified if desired by mods */
    }
}

/* =========================================================================
 * Client movement execution (QW_PlayerMove + SV_RunNewmis)
 * ========================================================================= */

static void QW_SV_AddEntsToPmove(qw_playermove_t *pm, const q1_edict_t *self_ent)
{
    pm->numphysent = 1;
    memset(&pm->physents[0], 0, sizeof(pm->physents[0]));
    pm->physents[0].bsp = q1_sv.worldmodel;
    pm->physents[0].submodel = 0;
    pm->physents[0].info = 0;

    vec3_t pmin, pmax;
    for (int i = 0; i < 3; i++) {
        pmin[i] = pm->origin[i] - 256.0f;
        pmax[i] = pm->origin[i] + 256.0f;
    }

    q1_edict_t *area_ents[QW_MAX_PHYSENTS * 2];
    int num_area = Q1_SV_AreaSolidEdicts(pmin, pmax, area_ents, (int)q_countof(area_ents));
    int self_prog = Q1_EDICT_TO_PROG(self_ent);

    for (int a = 0; a < num_area && pm->numphysent < QW_MAX_PHYSENTS; a++) {
        q1_edict_t *check = area_ents[a];
        if (!check || check->free || check == self_ent) {
            continue;
        }
        int solid = (int)check->v.solid;
        if (solid != Q1_SOLID_BSP && solid != Q1_SOLID_BBOX && solid != Q1_SOLID_SLIDEBOX) {
            continue;
        }
        if (check->v.owner == self_prog) {
            continue;
        }

        qw_physent_t *pe = &pm->physents[pm->numphysent++];
        memset(pe, 0, sizeof(*pe));
        pe->info = Q1_NUM_FOR_EDICT(check);
        VectorCopy(check->v.origin, pe->origin);

        int sub = -1;
        const bsp_t *bsp = (solid == Q1_SOLID_BSP) ? Q1_SV_GetEntityBspModel(check, &sub) : NULL;
        if (bsp && sub >= 0) {
            pe->bsp = bsp;
            pe->submodel = sub;
        } else {
            pe->bsp = NULL;
            pe->submodel = -1;
            VectorCopy(check->v.mins, pe->mins);
            VectorCopy(check->v.maxs, pe->maxs);
        }
    }
}

static void QW_SV_RunNewmis(void)
{
    if (!q1_pr.qw_newmis) {
        return;
    }
    q1_edict_t *ent = Q1_PROG_TO_EDICT(q1_pr.qw_newmis);
    q1_pr.qw_newmis = 0;
    if (!ent || ent->free) {
        return;
    }
    Q1_SV_Physics_TossSingle(ent, 0.05);
}

static void QW_SV_RunCmd(const qw_usercmd_t *ucmd)
{
    if (!qw_host_client || !qw_sv_player) {
        return;
    }

    qw_usercmd_t cmd = *ucmd;
    if (cmd.msec > 50) {
        byte half = (byte)(cmd.msec / 2);
        cmd.msec = half;
        QW_SV_RunCmd(&cmd);
        cmd.msec = half;
        cmd.impulse = 0;
        QW_SV_RunCmd(&cmd);
        return;
    }

    if (!qw_sv_player->v.fixangle) {
        VectorCopy(cmd.angles, qw_sv_player->v.v_angle);
    }

    qw_sv_player->v.button0 = (float)(cmd.buttons & 1);
    qw_sv_player->v.button2 = (float)((cmd.buttons & 2) >> 1);
    if (cmd.impulse) {
        qw_sv_player->v.impulse = (float)cmd.impulse;
    }

    if (qw_sv_player->v.health > 0.0f && !qw_sv_player->v.fixangle) {
        qw_sv_player->v.angles[0] = -qw_sv_player->v.v_angle[0] / 3.0f;
        qw_sv_player->v.angles[1] = qw_sv_player->v.v_angle[1];
        qw_sv_player->v.angles[2] = 0.0f;
    }

    double dt = (double)cmd.msec * 0.001;
    if (dt > 0.1) dt = 0.1;
    q1_host_frametime = dt;

    if (!qw_host_client->spectator) {
        q1_pr.global_struct->frametime = (float)dt;
        q1_pr.global_struct->time = (float)q1_sv.time;
        q1_pr.global_struct->self = Q1_EDICT_TO_PROG(qw_sv_player);
        if (q1_pr.global_struct->PlayerPreThink) {
            Q1_PR_ExecuteProgram(q1_pr.global_struct->PlayerPreThink);
        }

        if (qw_sv_player->v.nextthink > 0.0f &&
            qw_sv_player->v.nextthink <= (float)(q1_sv.time + dt) &&
            qw_sv_player->v.think) {
            float tt = qw_sv_player->v.nextthink;
            if (tt < (float)q1_sv.time) tt = (float)q1_sv.time;
            qw_sv_player->v.nextthink = 0.0f;
            q1_pr.global_struct->time = tt;
            q1_pr.global_struct->self = Q1_EDICT_TO_PROG(qw_sv_player);
            q1_pr.global_struct->other = Q1_EDICT_TO_PROG(Q1_EDICT_NUM(0));
            Q1_PR_ExecuteProgram(qw_sv_player->v.think);
        }
    }

    qw_playermove_t pm;
    memset(&pm, 0, sizeof(pm));
    for (int i = 0; i < 3; i++) {
        pm.origin[i] = qw_sv_player->v.origin[i] + (qw_sv_player->v.mins[i] - qw_player_mins[i]);
    }
    VectorCopy(qw_sv_player->v.velocity, pm.velocity);
    VectorCopy(qw_sv_player->v.v_angle, pm.angles);
    pm.spectator = qw_host_client->spectator;
    pm.waterjumptime = qw_sv_player->v.teleport_time;
    pm.cmd = cmd;
    pm.dead = (qw_sv_player->v.health <= 0.0f);
    pm.oldbuttons = qw_host_client->oldbuttons;

    qw_movevars_t mv = qw_sv.movevars;
    mv.entgravity = qw_host_client->entgravity;
    mv.maxspeed = qw_host_client->maxspeed;

    QW_SV_AddEntsToPmove(&pm, qw_sv_player);
    QW_PlayerMove(&pm, &mv);

    qw_host_client->oldbuttons = pm.oldbuttons;
    qw_sv_player->v.teleport_time = pm.waterjumptime;
    qw_sv_player->v.waterlevel = (float)pm.waterlevel;
    qw_sv_player->v.watertype = (float)pm.watertype;
    if (pm.onground != -1) {
        qw_sv_player->v.flags = (float)((int)qw_sv_player->v.flags | Q1_FL_ONGROUND);
        int gnum = pm.physents[pm.onground].info;
        qw_sv_player->v.groundentity = Q1_EDICT_TO_PROG(Q1_EDICT_NUM(gnum));
    } else {
        qw_sv_player->v.flags = (float)((int)qw_sv_player->v.flags & ~Q1_FL_ONGROUND);
    }

    for (int i = 0; i < 3; i++) {
        qw_sv_player->v.origin[i] = pm.origin[i] - (qw_sv_player->v.mins[i] - qw_player_mins[i]);
    }
    VectorCopy(pm.velocity, qw_sv_player->v.velocity);
    VectorCopy(pm.angles, qw_sv_player->v.v_angle);

    if (!qw_host_client->spectator) {
        Q1_SV_LinkEdict(qw_sv_player, true);

        for (int i = 0; i < pm.numtouch; i++) {
            int n = pm.physents[pm.touchindex[i]].info;
            if (n <= 0 || n >= q1_sv.num_edicts) {
                continue;
            }
            if (qw_playertouch[n >> 3] & (1u << (n & 7))) {
                continue;
            }
            q1_edict_t *ent = Q1_EDICT_NUM(n);
            if (!ent->free && ent->v.touch) {
                q1_pr.global_struct->time = (float)q1_sv.time;
                q1_pr.global_struct->self = Q1_EDICT_TO_PROG(ent);
                q1_pr.global_struct->other = Q1_EDICT_TO_PROG(qw_sv_player);
                Q1_PR_ExecuteProgram(ent->v.touch);
                qw_playertouch[n >> 3] |= (byte)(1u << (n & 7));
            }
        }
    }
}

static void QW_SV_PostRunCmd(void)
{
    if (!qw_host_client || !qw_sv_player) {
        return;
    }
    if (!qw_host_client->spectator) {
        q1_pr.global_struct->time = (float)q1_sv.time;
        q1_pr.global_struct->self = Q1_EDICT_TO_PROG(qw_sv_player);
        if (q1_pr.global_struct->PlayerPostThink) {
            Q1_PR_ExecuteProgram(q1_pr.global_struct->PlayerPostThink);
        }
        QW_SV_RunNewmis();
    } else if (q1_pr.fn_SpectatorThink) {
        q1_pr.global_struct->time = (float)q1_sv.time;
        q1_pr.global_struct->self = Q1_EDICT_TO_PROG(qw_sv_player);
        Q1_PR_ExecuteProgram(q1_pr.fn_SpectatorThink);
    }
}

static void QW_SV_ExecuteClientMessage(qw_sv_client_t *cl, sizebuf_t *msg)
{
    qw_sv_frame_t *ack_frame = &cl->frames[cl->netchan.incoming_acknowledged & QW_UPDATE_MASK];
    if (ack_frame->senttime > 0.0) {
        ack_frame->ping_time = (float)(qw_sv.realtime - ack_frame->senttime);
    }

    if (cl->netchan.incoming_sequence >= cl->netchan.outgoing_sequence) {
        cl->netchan.outgoing_sequence = cl->netchan.incoming_sequence;
    } else {
        cl->send_message = false;
    }

    qw_sv_frame_t *out_frame = &cl->frames[cl->netchan.outgoing_sequence & QW_UPDATE_MASK];
    out_frame->senttime = qw_sv.realtime;
    out_frame->ping_time = -1.0f;

    qw_host_client = cl;
    qw_sv_player = cl->edict;

    int seq_hash = cl->netchan.incoming_sequence;
    cl->localtime = q1_sv.time;
    cl->delta_sequence = -1;

    bool move_issued = false;
    static const qw_usercmd_t nullcmd;

    while (SZ_Remaining(msg) > 0) {
        int c = SZ_ReadByte(msg);
        if (c < 0) {
            break;
        }
        switch (c) {
        case QW_CLC_NOP:
            break;

        case QW_CLC_DELTA:
            cl->delta_sequence = SZ_ReadByte(msg);
            break;

        case QW_CLC_MOVE: {
            if (move_issued) {
                return;
            }
            move_issued = true;

            int checksum_idx = (int)msg->readcount;
            int checksum = SZ_ReadByte(msg);
            int loss = SZ_ReadByte(msg);
            if (checksum < 0 || loss < 0) {
                return;
            }
            cl->lossage = loss;

            qw_usercmd_t oldest, oldcmd, newcmd;
            QW_MSG_ReadDeltaUsercmd(msg, &nullcmd, &oldest);
            QW_MSG_ReadDeltaUsercmd(msg, &oldest, &oldcmd);
            QW_MSG_ReadDeltaUsercmd(msg, &oldcmd, &newcmd);

            if (cl->state != QW_CS_SPAWNED) {
                break;
            }

            int payload_len = (int)msg->readcount - checksum_idx - 1;
            byte calc = QW_BlockSequenceCRCByte(msg->data + checksum_idx + 1, payload_len, seq_hash);
            if (calc != (byte)checksum) {
                Com_DPrintf("QW_SV: command checksum mismatch for %s (seq %d: got %u expected %u)\n",
                            cl->name, seq_hash, (unsigned)checksum, (unsigned)calc);
                return;
            }

            if (!q1_sv.paused) {
                memset(qw_playertouch, 0, sizeof(qw_playertouch));
                int drop = cl->netchan.dropped;
                if (drop < 20) {
                    while (drop > 2) {
                        QW_SV_RunCmd(&cl->lastcmd);
                        drop--;
                    }
                    if (drop > 1) {
                        QW_SV_RunCmd(&oldest);
                    }
                    if (drop > 0) {
                        QW_SV_RunCmd(&oldcmd);
                    }
                }
                QW_SV_RunCmd(&newcmd);
                QW_SV_PostRunCmd();
            }

            cl->lastcmd = newcmd;
            cl->lastcmd.buttons = 0;
            break;
        }

        case QW_CLC_STRINGCMD: {
            char line[1024];
            Q1_MSG_ReadString(msg, line, sizeof(line));
            QW_SV_ExecuteUserCommand(line);
            if (cl->state == QW_CS_FREE || cl->drop) {
                return;
            }
            break;
        }

        case QW_CLC_TMOVE: {
            vec3_t o;
            o[0] = Q1_MSG_ReadCoord(msg, 0u);
            o[1] = Q1_MSG_ReadCoord(msg, 0u);
            o[2] = Q1_MSG_ReadCoord(msg, 0u);
            if (cl->spectator && cl->edict) {
                VectorCopy(o, cl->edict->v.origin);
                Q1_SV_LinkEdict(cl->edict, false);
            }
            break;
        }

        case QW_CLC_UPLOAD: {
            int sz = SZ_ReadShort(msg);
            (void)SZ_ReadByte(msg);
            if (sz > 0 && (uint32_t)sz <= SZ_Remaining(msg)) {
                (void)SZ_ReadData(msg, (size_t)sz);
            }
            break;
        }

        default:
            Com_DPrintf("QW_SV: unknown clc opcode %d from %s\n", c, cl->name);
            QW_SV_DropClient(cl);
            return;
        }
    }
}

/* =========================================================================
 * Snapshot & Entity Delta Encoding
 * ========================================================================= */

static void QW_SV_WriteDeltaEntity(const qw_entity_state_t *from,
                                   const qw_entity_state_t *to,
                                   sizebuf_t *msg, bool force)
{
    uint32_t bits = 0;
    for (int i = 0; i < 3; i++) {
        float miss = to->origin[i] - from->origin[i];
        if (miss < -0.1f || miss > 0.1f) {
            bits |= (QW_U_ORIGIN1 << i);
        }
    }
    if (to->angles[0] != from->angles[0]) bits |= QW_U_ANGLE1;
    if (to->angles[1] != from->angles[1]) bits |= QW_U_ANGLE2;
    if (to->angles[2] != from->angles[2]) bits |= QW_U_ANGLE3;
    if (to->colormap != from->colormap)   bits |= QW_U_COLORMAP;
    if (to->skinnum != from->skinnum)     bits |= QW_U_SKIN;
    if (to->frame != from->frame)         bits |= QW_U_FRAME;
    if (to->effects != from->effects)     bits |= QW_U_EFFECTS;
    if (to->modelindex != from->modelindex) bits |= QW_U_MODEL;
    if (to->flags & QW_U_SOLID)           bits |= QW_U_SOLID;
    if (bits & 511u)                      bits |= QW_U_MOREBITS;

    if (to->number <= 0 || to->number >= QW_MAX_WIRE_EDICTS) {
        return;
    }
    if (!bits && !force) {
        return;
    }

    uint32_t header = (uint32_t)to->number | (bits & ~511u);
    SZ_WriteShort(msg, (int)header);
    if (bits & QW_U_MOREBITS) SZ_WriteByte(msg, (int)(bits & 255u));
    if (bits & QW_U_MODEL)    SZ_WriteByte(msg, to->modelindex & 255);
    if (bits & QW_U_FRAME)    SZ_WriteByte(msg, to->frame & 255);
    if (bits & QW_U_COLORMAP) SZ_WriteByte(msg, to->colormap & 255);
    if (bits & QW_U_SKIN)     SZ_WriteByte(msg, to->skinnum & 255);
    if (bits & QW_U_EFFECTS)  SZ_WriteByte(msg, to->effects & 255);
    if (bits & QW_U_ORIGIN1)  Q1_MSG_WriteCoord(msg, to->origin[0], 0u);
    if (bits & QW_U_ANGLE1)   Q1_MSG_WriteAngle(msg, to->angles[0], 0u);
    if (bits & QW_U_ORIGIN2)  Q1_MSG_WriteCoord(msg, to->origin[1], 0u);
    if (bits & QW_U_ANGLE2)   Q1_MSG_WriteAngle(msg, to->angles[1], 0u);
    if (bits & QW_U_ORIGIN3)  Q1_MSG_WriteCoord(msg, to->origin[2], 0u);
    if (bits & QW_U_ANGLE3)   Q1_MSG_WriteAngle(msg, to->angles[2], 0u);
}

static void QW_SV_EmitPacketEntities(qw_sv_client_t *cl, const qw_packet_entities_t *to, sizebuf_t *msg)
{
    const qw_packet_entities_t *from = NULL;
    int oldmax = 0;

    if (cl->delta_sequence != -1) {
        int cur_seq = cl->netchan.incoming_sequence;
        int diff = (cur_seq - cl->delta_sequence) & 255;
        qw_sv_frame_t *ff = &cl->frames[cl->delta_sequence & QW_UPDATE_MASK];
        qw_sv_frame_t *curf = &cl->frames[cur_seq & QW_UPDATE_MASK];
        if (diff > 0 && diff < QW_UPDATE_BACKUP && ff != curf &&
            ff->valid && (ff->sent_seq & 255) == (cl->delta_sequence & 255)) {
            from = &ff->entities;
            oldmax = from->num_entities;
            SZ_WriteByte(msg, QW_SVC_DELTAPACKETENTITIES);
            SZ_WriteByte(msg, cl->delta_sequence & 255);
        } else {
            cl->delta_sequence = -1;
            SZ_WriteByte(msg, QW_SVC_PACKETENTITIES);
        }
    } else {
        SZ_WriteByte(msg, QW_SVC_PACKETENTITIES);
    }

    int newindex = 0;
    int oldindex = 0;
    while (newindex < to->num_entities || oldindex < oldmax) {
        int newnum = (newindex >= to->num_entities) ? 9999 : to->entities[newindex].number;
        int oldnum = (oldindex >= oldmax) ? 9999 : from->entities[oldindex].number;

        if (newnum == oldnum) {
            QW_SV_WriteDeltaEntity(&from->entities[oldindex], &to->entities[newindex], msg, false);
            oldindex++;
            newindex++;
        } else if (newnum < oldnum) {
            QW_SV_WriteDeltaEntity(&qw_sv.baselines[newnum], &to->entities[newindex], msg, true);
            newindex++;
        } else {
            SZ_WriteShort(msg, oldnum | (int)QW_U_REMOVE);
            oldindex++;
        }
    }

    SZ_WriteShort(msg, 0);
}

static void QW_SV_WritePlayersToClient(qw_sv_client_t *client, const q1_edict_t *clent,
                                       const byte *pvs, sizebuf_t *msg)
{
    static const qw_usercmd_t nullcmd;

    for (int j = 0; j < QW_MAX_CLIENTS; j++) {
        qw_sv_client_t *cl = &qw_sv.clients[j];
        if (cl->state != QW_CS_SPAWNED || !cl->edict) {
            continue;
        }
        q1_edict_t *ent = cl->edict;

        if (ent != clent && !(client->spec_track && client->spec_track - 1 == j)) {
            if (cl->spectator) {
                continue;
            }
            if (!QW_SV_EntityInPVS(ent, pvs)) {
                continue;
            }
        }

        uint32_t pflags = QW_PF_MSEC | QW_PF_COMMAND;
        if ((int)ent->v.modelindex != qw_sv.sv_playermodel) pflags |= QW_PF_MODEL;
        for (int i = 0; i < 3; i++) {
            if (ent->v.velocity[i] != 0.0f) pflags |= (QW_PF_VELOCITY1 << i);
        }
        if ((int)ent->v.effects)           pflags |= QW_PF_EFFECTS;
        if ((int)ent->v.skin)              pflags |= QW_PF_SKINNUM;
        if (ent->v.health <= 0.0f)         pflags |= QW_PF_DEAD;
        if (ent->v.mins[2] != -24.0f)      pflags |= QW_PF_GIB;

        if (cl->spectator) {
            pflags &= (QW_PF_VELOCITY1 | QW_PF_VELOCITY2 | QW_PF_VELOCITY3);
        } else if (ent == clent) {
            pflags &= ~(QW_PF_MSEC | QW_PF_COMMAND);
            if ((int)ent->v.weaponframe) {
                pflags |= QW_PF_WEAPONFRAME;
            }
        }
        if (client->spec_track && client->spec_track - 1 == j && (int)ent->v.weaponframe) {
            pflags |= QW_PF_WEAPONFRAME;
        }

        SZ_WriteByte(msg, QW_SVC_PLAYERINFO);
        SZ_WriteByte(msg, j);
        SZ_WriteShort(msg, (int)pflags);
        for (int i = 0; i < 3; i++) {
            Q1_MSG_WriteCoord(msg, ent->v.origin[i], 0u);
        }
        SZ_WriteByte(msg, (int)ent->v.frame & 255);

        if (pflags & QW_PF_MSEC) {
            int msec = (int)(1000.0 * (q1_sv.time - cl->localtime));
            msec = Q_clip(msec, 0, 255);
            SZ_WriteByte(msg, msec);
        }
        if (pflags & QW_PF_COMMAND) {
            qw_usercmd_t cmd = cl->lastcmd;
            if (ent->v.health <= 0.0f) {
                cmd.angles[0] = 0.0f;
                cmd.angles[1] = ent->v.angles[1];
                cmd.angles[2] = 0.0f;
            }
            cmd.buttons = 0;
            cmd.impulse = 0;
            QW_MSG_WriteDeltaUsercmd(msg, &nullcmd, &cmd);
        }
        for (int i = 0; i < 3; i++) {
            if (pflags & (QW_PF_VELOCITY1 << i)) {
                SZ_WriteShort(msg, (int)ent->v.velocity[i]);
            }
        }
        if (pflags & QW_PF_MODEL)       SZ_WriteByte(msg, (int)ent->v.modelindex & 255);
        if (pflags & QW_PF_SKINNUM)     SZ_WriteByte(msg, (int)ent->v.skin & 255);
        if (pflags & QW_PF_EFFECTS)     SZ_WriteByte(msg, (int)ent->v.effects & 255);
        if (pflags & QW_PF_WEAPONFRAME) SZ_WriteByte(msg, (int)ent->v.weaponframe & 255);
    }
}

static void QW_SV_WriteEntitiesToClient(qw_sv_client_t *cl, sizebuf_t *msg)
{
    qw_sv_frame_t *frame = &cl->frames[cl->netchan.incoming_sequence & QW_UPDATE_MASK];
    frame->sent_seq = cl->netchan.incoming_sequence;
    frame->valid = false;
    q1_edict_t *clent = cl->edict;

    vec3_t org;
    VectorAdd(clent->v.origin, clent->v.view_ofs, org);
    const byte *pvs = QW_SV_FatPVS(org);

    QW_SV_WritePlayersToClient(cl, clent, pvs, msg);

    qw_packet_entities_t *pack = &frame->entities;
    pack->num_entities = 0;

    q1_edict_t *nails[QW_MAX_NAIL_PER_FRAME];
    int numnails = 0;

    int max_e = min(q1_sv.num_edicts, QW_MAX_WIRE_EDICTS);
    for (int e = QW_MAX_CLIENTS + 1; e < max_e; e++) {
        q1_edict_t *ent = Q1_EDICT_NUM(e);
        if (ent->free) {
            continue;
        }
        if (!ent->v.modelindex || !Q1_PR_GetString(ent->v.model)[0]) {
            continue;
        }
        if (!QW_SV_EntityInPVS(ent, pvs)) {
            continue;
        }
        int mi = (int)ent->v.modelindex;
        if (mi > 0 && (mi == qw_sv.sv_nailmodel || mi == qw_sv.sv_supernailmodel)) {
            if (numnails < QW_MAX_NAIL_PER_FRAME) {
                nails[numnails++] = ent;
            }
            continue;
        }
        if (pack->num_entities >= QW_MAX_PACKET_ENTITIES) {
            continue;
        }
        qw_entity_state_t *st = &pack->entities[pack->num_entities++];
        memset(st, 0, sizeof(*st));
        st->number = e;
        st->flags = ((int)ent->v.solid == Q1_SOLID_BSP || (int)ent->v.solid == Q1_SOLID_BBOX)
                        ? (int)QW_U_SOLID
                        : 0;
        VectorCopy(ent->v.origin, st->origin);
        VectorCopy(ent->v.angles, st->angles);
        st->modelindex = mi;
        st->frame = (int)ent->v.frame;
        st->colormap = (int)ent->v.colormap;
        st->skinnum = (int)ent->v.skin;
        st->effects = (int)ent->v.effects;
    }

    QW_SV_EmitPacketEntities(cl, pack, msg);

    if (numnails > 0) {
        SZ_WriteByte(msg, QW_SVC_NAILS);
        SZ_WriteByte(msg, numnails);
        for (int n = 0; n < numnails; n++) {
            const q1_edict_t *ne = nails[n];
            int x   = ((int)(ne->v.origin[0] + 4096.0f)) >> 1;
            int y   = ((int)(ne->v.origin[1] + 4096.0f)) >> 1;
            int z   = ((int)(ne->v.origin[2] + 4096.0f)) >> 1;
            int p   = ((int)(16.0f * ne->v.angles[0] / 360.0f)) & 15;
            int yaw = ((int)(256.0f * ne->v.angles[1] / 360.0f)) & 255;
            byte bits[6];
            bits[0] = (byte)(x & 0xff);
            bits[1] = (byte)(((x >> 8) & 0x0f) | ((y & 0x0f) << 4));
            bits[2] = (byte)((y >> 4) & 0xff);
            bits[3] = (byte)(z & 0xff);
            bits[4] = (byte)(((z >> 8) & 0x0f) | ((p & 0x0f) << 4));
            bits[5] = (byte)(yaw & 0xff);
            SZ_Write(msg, bits, 6);
        }
    }
}

static void QW_SV_WriteClientdataToMessage(qw_sv_client_t *cl, sizebuf_t *msg)
{
    q1_edict_t *ent = cl->edict;
    if (!ent) {
        return;
    }

    if (cl->chokecount > 0) {
        SZ_WriteByte(msg, QW_SVC_CHOKECOUNT);
        SZ_WriteByte(msg, min(cl->chokecount, 255));
        cl->chokecount = 0;
    }

    if (ent->v.dmg_take != 0.0f || ent->v.dmg_save != 0.0f) {
        q1_edict_t *other = Q1_PROG_TO_EDICT(ent->v.dmg_inflictor);
        SZ_WriteByte(msg, QW_SVC_DAMAGE);
        SZ_WriteByte(msg, Q_clip((int)ent->v.dmg_save, 0, 255));
        SZ_WriteByte(msg, Q_clip((int)ent->v.dmg_take, 0, 255));
        for (int i = 0; i < 3; i++) {
            float pos = other ? (other->v.origin[i] + 0.5f * (other->v.mins[i] + other->v.maxs[i]))
                              : ent->v.origin[i];
            Q1_MSG_WriteCoord(msg, pos, 0u);
        }
        ent->v.dmg_take = 0.0f;
        ent->v.dmg_save = 0.0f;
    }

    if (ent->v.fixangle != 0.0f) {
        SZ_WriteByte(msg, QW_SVC_SETANGLE);
        for (int i = 0; i < 3; i++) {
            Q1_MSG_WriteAngle(msg, ent->v.angles[i], 0u);
        }
        ent->v.fixangle = 0.0f;
    }
}

static void QW_SV_UpdateClientStats(qw_sv_client_t *cl)
{
    q1_edict_t *ent = cl->edict;
    if (cl->spectator && cl->spec_track > 0 && cl->spec_track <= QW_MAX_CLIENTS &&
        qw_sv.clients[cl->spec_track - 1].state == QW_CS_SPAWNED) {
        ent = qw_sv.clients[cl->spec_track - 1].edict;
    }
    if (!ent) {
        return;
    }

    int stats[32];
    memset(stats, 0, sizeof(stats));
    stats[Q1_STAT_HEALTH]        = (int)ent->v.health;
    stats[Q1_STAT_WEAPON]        = Q1_SV_ModelIndex(Q1_PR_GetString(ent->v.weaponmodel));
    stats[Q1_STAT_AMMO]          = (int)ent->v.currentammo;
    stats[Q1_STAT_ARMOR]         = (int)ent->v.armorvalue;
    stats[Q1_STAT_SHELLS]        = (int)ent->v.ammo_shells;
    stats[Q1_STAT_NAILS]         = (int)ent->v.ammo_nails;
    stats[Q1_STAT_ROCKETS]       = (int)ent->v.ammo_rockets;
    stats[Q1_STAT_CELLS]         = (int)ent->v.ammo_cells;
    stats[Q1_STAT_ACTIVEWEAPON]  = cl->spectator ? 0 : (int)ent->v.weapon;
    stats[Q1_STAT_TOTALSECRETS]  = (int)q1_pr.global_struct->total_secrets;
    stats[Q1_STAT_TOTALMONSTERS] = (int)q1_pr.global_struct->total_monsters;
    stats[Q1_STAT_SECRETS]       = (int)q1_pr.global_struct->found_secrets;
    stats[Q1_STAT_MONSTERS]      = (int)q1_pr.global_struct->killed_monsters;
    stats[QW_STAT_ITEMS]         = (int)ent->v.items | (((int)q1_pr.global_struct->serverflags) << 28);

    for (int i = 0; i < 16; i++) {
        if (stats[i] != cl->stats[i]) {
            cl->stats[i] = stats[i];
            if (stats[i] >= 0 && stats[i] <= 255) {
                QW_ClientReliableWriteByte(cl, QW_SVC_UPDATESTAT);
                QW_ClientReliableWriteByte(cl, i);
                QW_ClientReliableWriteByte(cl, stats[i]);
            } else {
                QW_ClientReliableWriteByte(cl, QW_SVC_UPDATESTATLONG);
                QW_ClientReliableWriteByte(cl, i);
                QW_ClientReliableWriteLong(cl, stats[i]);
            }
        }
    }
}

static void QW_SV_SendClientMessages(void)
{
    /* Update frags, userinfo, maxspeed, gravity, and periodic pings */
    bool send_pings = (qw_sv.realtime >= qw_sv.next_ping_update);
    if (send_pings) {
        qw_sv.next_ping_update = qw_sv.realtime + 2.0;
    }

    for (int i = 0; i < QW_MAX_CLIENTS; i++) {
        qw_sv_client_t *cl = &qw_sv.clients[i];
        if (cl->state != QW_CS_SPAWNED || !cl->edict) {
            continue;
        }
        if (cl->sendinfo) {
            cl->sendinfo = false;
            QW_SV_FullClientUpdate(cl, &qw_sv.reliable_datagram);
        }
        int cur_frags = (int)cl->edict->v.frags;
        if (cl->old_frags != cur_frags) {
            cl->old_frags = cur_frags;
            SZ_WriteByte(&qw_sv.reliable_datagram, QW_SVC_UPDATEFRAGS);
            SZ_WriteByte(&qw_sv.reliable_datagram, i);
            SZ_WriteShort(&qw_sv.reliable_datagram, cur_frags);
        }
        if (send_pings) {
            int total = 0, count = 0;
            for (int f = 0; f < QW_UPDATE_BACKUP; f++) {
                if (cl->frames[f].ping_time > 0.0f) {
                    total += (int)(cl->frames[f].ping_time * 1000.0f);
                    count++;
                }
            }
            SZ_WriteByte(&qw_sv.reliable_datagram, QW_SVC_UPDATEPING);
            SZ_WriteByte(&qw_sv.reliable_datagram, i);
            SZ_WriteShort(&qw_sv.reliable_datagram, count ? (total / count) : 0);

            SZ_WriteByte(&qw_sv.reliable_datagram, QW_SVC_UPDATEPL);
            SZ_WriteByte(&qw_sv.reliable_datagram, i);
            SZ_WriteByte(&qw_sv.reliable_datagram, cl->lossage);
        }
        if (q1_pr.ofs_gravity >= 0) {
            q1_eval_t *v = Q1_GetEdictFieldValue(cl->edict, q1_pr.ofs_gravity);
            if (v && v->_float != 0.0f && v->_float != cl->entgravity) {
                cl->entgravity = v->_float;
                QW_ClientReliableWriteByte(cl, QW_SVC_ENTGRAVITY);
                QW_ClientReliableWriteFloat(cl, cl->entgravity);
            }
        }
        if (q1_pr.ofs_maxspeed >= 0) {
            q1_eval_t *v = Q1_GetEdictFieldValue(cl->edict, q1_pr.ofs_maxspeed);
            if (v && v->_float != 0.0f && v->_float != cl->maxspeed) {
                cl->maxspeed = v->_float;
                QW_ClientReliableWriteByte(cl, QW_SVC_MAXSPEED);
                QW_ClientReliableWriteFloat(cl, cl->maxspeed);
            }
        }
    }

    /* Distribute broadcast reliable and unreliable datagrams */
    for (int i = 0; i < QW_MAX_CLIENTS; i++) {
        qw_sv_client_t *cl = &qw_sv.clients[i];
        if (cl->state < QW_CS_CONNECTED) {
            continue;
        }
        if (qw_sv.reliable_datagram.cursize > 0) {
            QW_ClientReliableWrite(cl, qw_sv.reliable_datagram.data, qw_sv.reliable_datagram.cursize);
        }
        if (cl->state == QW_CS_SPAWNED && q1_sv.datagram.cursize > 0) {
            SZ_Write(&cl->datagram, q1_sv.datagram.data, q1_sv.datagram.cursize);
        }
    }
    SZ_Clear(&qw_sv.reliable_datagram);
    SZ_Clear(&q1_sv.datagram);

    /* Transmit per-client packets */
    for (int i = 0; i < QW_MAX_CLIENTS; i++) {
        qw_sv_client_t *cl = &qw_sv.clients[i];
        if (cl->state == QW_CS_FREE || cl->state == QW_CS_ZOMBIE) {
            continue;
        }
        if (cl->drop) {
            QW_SV_DropClient(cl);
            continue;
        }

        QW_ClientReliableFlushBackbuf(cl);

        if (!cl->send_message && cl->netchan.message.cursize == 0) {
            continue;
        }
        if (!QW_Netchan_CanPacket(&cl->netchan, qw_sv.realtime)) {
            cl->chokecount++;
            continue;
        }

        cl->send_message = false;

        if (cl->state == QW_CS_SPAWNED) {
            byte buf[QW_MAX_DATAGRAM];
            sizebuf_t msg;
            SZ_InitWrite(&msg, buf, sizeof(buf));
            msg.allowoverflow = true;

            QW_SV_WriteClientdataToMessage(cl, &msg);
            QW_SV_WriteEntitiesToClient(cl, &msg);

            if (!cl->datagram.overflowed && cl->datagram.cursize > 0) {
                SZ_Write(&msg, cl->datagram.data, cl->datagram.cursize);
            }
            SZ_Clear(&cl->datagram);

            if (QW_Netchan_CanReliable(&cl->netchan, qw_sv.realtime)) {
                QW_SV_UpdateClientStats(cl);
            }

            if (msg.overflowed) {
                SZ_Clear(&msg);
                cl->frames[cl->netchan.incoming_sequence & QW_UPDATE_MASK].valid = false;
            } else {
                cl->frames[cl->netchan.incoming_sequence & QW_UPDATE_MASK].valid = true;
            }
            QW_Netchan_Transmit(&cl->netchan, (int)msg.cursize, msg.data, qw_sv.realtime);
        } else {
            QW_Netchan_Transmit(&cl->netchan, 0, NULL, qw_sv.realtime);
        }
    }
}

/* =========================================================================
 * Client connection & disconnection (OOB handshake)
 * ========================================================================= */

static void QW_SV_DropClient(qw_sv_client_t *cl)
{
    if (!cl || cl->state == QW_CS_FREE) {
        return;
    }

    if (cl->download) {
        FS_FreeFile(cl->download);
        cl->download = NULL;
    }

    /* Send final disconnect packet */
    SZ_WriteByte(&cl->netchan.message, QW_SVC_DISCONNECT);
    QW_Netchan_Transmit(&cl->netchan, 0, NULL, qw_sv.realtime);

    if (cl->state == QW_CS_SPAWNED && cl->edict && q1_pr.progs) {
        q1_pr.global_struct->time = (float)q1_sv.time;
        q1_pr.global_struct->self = Q1_EDICT_TO_PROG(cl->edict);
        if (cl->spectator) {
            if (q1_pr.fn_SpectatorDisconnect) {
                Q1_PR_ExecuteProgram(q1_pr.fn_SpectatorDisconnect);
            }
        } else if (q1_pr.global_struct->ClientDisconnect) {
            Q1_PR_ExecuteProgram(q1_pr.global_struct->ClientDisconnect);
        }
    }

    Com_Printf("QW: client %s disconnected\n", cl->name[0] ? cl->name : QW_NET_AdrToString(&cl->netchan.remote_address));

    cl->state = QW_CS_FREE;
    cl->userinfo[0] = '\0';
    cl->name[0] = '\0';
    cl->old_frags = 0;
    cl->userid = 0;
    cl->drop = false;

    QW_SV_FullClientUpdate(cl, &qw_sv.reliable_datagram);
}

static bool QW_SV_ConstantTimeEqual(const char *a, const char *b)
{
    if (!a || !b) return false;
    size_t la = strlen(a), lb = strlen(b);
    size_t n = (la > lb) ? la : lb;
    unsigned char diff = (unsigned char)(la != lb);
    for (size_t i = 0; i < n; i++) {
        unsigned char ca = (i < la) ? (unsigned char)a[i] : 0u;
        unsigned char cb = (i < lb) ? (unsigned char)b[i] : 0u;
        diff |= (unsigned char)(ca ^ cb);
    }
    return diff == 0u;
}

static void QW_SVC_GetChallenge(void)
{
    int oldest = 0;
    double oldest_time = 1e30;
    int slot = -1;

    for (int i = 0; i < QW_MAX_CHALLENGES; i++) {
        if (QW_NET_CompareBaseAdr(&qw_net_from, &qw_sv.challenges[i].adr)) {
            slot = i;
            break;
        }
        if (qw_sv.challenges[i].time < oldest_time) {
            oldest_time = qw_sv.challenges[i].time;
            oldest = i;
        }
    }

    if (slot < 0) {
        slot = oldest;
        qw_sv.challenges[slot].adr = qw_net_from;
        qw_sv.challenges[slot].challenge = ((rand() & 0x7fff) << 16) ^ rand();
        if (qw_sv.challenges[slot].challenge == 0) {
            qw_sv.challenges[slot].challenge = 1337;
        }
        qw_sv.challenges[slot].time = qw_sv.realtime;
    }

    QW_Netchan_OutOfBandPrint(QW_NS_SERVER, &qw_net_from, "%c%d",
                              QW_S2C_CHALLENGE, qw_sv.challenges[slot].challenge);
}

static void QW_SVC_DirectConnect(void)
{
    int version = atoi(Cmd_Argv(1));
    if (version != QW_PROTOCOL_VERSION) {
        QW_Netchan_OutOfBandPrint(QW_NS_SERVER, &qw_net_from,
                                  "%c\nServer requires QuakeWorld protocol %d (got %d).\n",
                                  QW_A2C_PRINT, QW_PROTOCOL_VERSION, version);
        return;
    }

    int qport = atoi(Cmd_Argv(2));
    int challenge = atoi(Cmd_Argv(3));

    char userinfo[1024];
    Q_strlcpy(userinfo, Cmd_Argv(4), sizeof(userinfo));

    /* Verify challenge */
    bool challenge_ok = false;
    for (int i = 0; i < QW_MAX_CHALLENGES; i++) {
        if (QW_NET_CompareBaseAdr(&qw_net_from, &qw_sv.challenges[i].adr)) {
            if (challenge == qw_sv.challenges[i].challenge) {
                challenge_ok = true;
            }
            break;
        }
    }
    if (!challenge_ok) {
        QW_Netchan_OutOfBandPrint(QW_NS_SERVER, &qw_net_from,
                                  "%c\nBad or missing challenge.\n", QW_A2C_PRINT);
        return;
    }

    /* Password / spectator check */
    bool spectator = false;
    const char *spec_val = QW_Info_ValueForKey(userinfo, "spectator");
    if (spec_val[0] && strcmp(spec_val, "0") != 0) {
        if (qw_sv_spectator_password && qw_sv_spectator_password->string[0] &&
            Q_stricmp(qw_sv_spectator_password->string, "none") != 0 &&
            !QW_SV_ConstantTimeEqual(qw_sv_spectator_password->string, spec_val)) {
            QW_Netchan_OutOfBandPrint(QW_NS_SERVER, &qw_net_from,
                                      "%c\nServer requires a spectator password.\n", QW_A2C_PRINT);
            return;
        }
        QW_Info_RemoveKey(userinfo, "spectator");
        QW_Info_SetValueForStarKey(userinfo, "*spectator", "1", sizeof(userinfo));
        spectator = true;
    } else {
        const char *pw_val = QW_Info_ValueForKey(userinfo, "password");
        if (qw_sv_password && qw_sv_password->string[0] &&
            Q_stricmp(qw_sv_password->string, "none") != 0 &&
            !QW_SV_ConstantTimeEqual(qw_sv_password->string, pw_val)) {
            QW_Netchan_OutOfBandPrint(QW_NS_SERVER, &qw_net_from,
                                      "%c\nServer requires a password.\n", QW_A2C_PRINT);
            return;
        }
        QW_Info_RemoveKey(userinfo, "password");
    }

    /* Drop any duplicate connection from same IP+qport/port */
    for (int i = 0; i < QW_MAX_CLIENTS; i++) {
        qw_sv_client_t *cl = &qw_sv.clients[i];
        if (cl->state == QW_CS_FREE) {
            continue;
        }
        if (QW_NET_CompareBaseAdr(&qw_net_from, &cl->netchan.remote_address) &&
            (cl->netchan.qport == (qport & 0xffff) ||
             qw_net_from.port == cl->netchan.remote_address.port)) {
            if (cl->state == QW_CS_CONNECTED) {
                return; /* ignore duplicate connect packet */
            }
            QW_SV_DropClient(cl);
            break;
        }
    }

    int max_players = Q_clip(qw_maxclients ? qw_maxclients->integer : 8, 1, QW_MAX_CLIENTS);
    int max_specs = Q_clip(qw_maxspectators ? qw_maxspectators->integer : 8, 0, QW_MAX_CLIENTS);
    int cur_players = 0, cur_specs = 0;
    for (int i = 0; i < QW_MAX_CLIENTS; i++) {
        if (qw_sv.clients[i].state == QW_CS_FREE) continue;
        if (qw_sv.clients[i].spectator) cur_specs++;
        else cur_players++;
    }
    if ((spectator && cur_specs >= max_specs) || (!spectator && cur_players >= max_players)) {
        QW_Netchan_OutOfBandPrint(QW_NS_SERVER, &qw_net_from,
                                  "%c\nServer is full.\n", QW_A2C_PRINT);
        return;
    }

    qw_sv_client_t *newcl = NULL;
    for (int i = 0; i < QW_MAX_CLIENTS; i++) {
        if (qw_sv.clients[i].state == QW_CS_FREE) {
            newcl = &qw_sv.clients[i];
            break;
        }
    }
    if (!newcl) {
        QW_Netchan_OutOfBandPrint(QW_NS_SERVER, &qw_net_from,
                                  "%c\nServer is full.\n", QW_A2C_PRINT);
        return;
    }

    memset(newcl, 0, sizeof(*newcl));
    newcl->state = QW_CS_CONNECTED;
    newcl->userid = ++qw_sv.next_userid;
    newcl->spectator = spectator;
    newcl->connection_started = qw_sv.realtime;
    newcl->entgravity = 1.0f;
    newcl->maxspeed = qw_sv.movevars.maxspeed;
    newcl->delta_sequence = -1;

    /* Copy sanitized userinfo */
    if (!qw_sv_highchars || !qw_sv_highchars->integer) {
        size_t o = 0;
        for (const char *p = userinfo; *p && o + 1 < sizeof(newcl->userinfo); p++) {
            unsigned char ch = (unsigned char)*p;
            if (ch > 31u && ch <= 127u) {
                newcl->userinfo[o++] = (char)ch;
            }
        }
        newcl->userinfo[o] = '\0';
    } else {
        Q_strlcpy(newcl->userinfo, userinfo, sizeof(newcl->userinfo));
    }

    int slot = (int)(newcl - qw_sv.clients);
    newcl->edict = Q1_EDICT_NUM(slot + 1);
    SZ_Init(&newcl->datagram, newcl->datagram_buf, sizeof(newcl->datagram_buf), "qw_cl_dg");
    newcl->datagram.allowoverflow = true;

    QW_Netchan_Setup(QW_NS_SERVER, &newcl->netchan, &qw_net_from, qport);
    newcl->netchan.last_received = qw_sv.realtime;
    QW_SV_ExtractFromUserinfo(newcl);

    /* Initialize spawn parms */
    if (q1_pr.progs && q1_pr.global_struct->SetNewParms) {
        Q1_PR_ExecuteProgram(q1_pr.global_struct->SetNewParms);
        for (int i = 0; i < Q1_NUM_SPAWN_PARMS; i++) {
            newcl->spawn_parms[i] = (&q1_pr.global_struct->parm1)[i];
        }
    }

    QW_Netchan_OutOfBandPrint(QW_NS_SERVER, &qw_net_from, "%c", QW_S2C_CONNECTION);
    Com_Printf("QW: %s (%s) connected (slot %d%s)\n",
               newcl->name, QW_NET_AdrToString(&qw_net_from), slot,
               spectator ? ", spectator" : "");
}

static void QW_SVC_Status(void)
{
    char out[QW_MAX_MSGLEN];
    int len = Q_snprintf(out, sizeof(out), "%c%s\n", QW_A2C_PRINT, qw_sv.info);
    if (len < 0) return;

    for (int i = 0; i < QW_MAX_CLIENTS; i++) {
        qw_sv_client_t *cl = &qw_sv.clients[i];
        if (cl->state < QW_CS_CONNECTED) continue;
        int top = atoi(QW_Info_ValueForKey(cl->userinfo, "topcolor"));
        int bot = atoi(QW_Info_ValueForKey(cl->userinfo, "bottomcolor"));
        const char *skin = QW_Info_ValueForKey(cl->userinfo, "skin");
        int mins = (int)((qw_sv.realtime - cl->connection_started) / 60.0);
        int ping = 0, cnt = 0;
        for (int f = 0; f < QW_UPDATE_BACKUP; f++) {
            if (cl->frames[f].ping_time > 0.0f) {
                ping += (int)(cl->frames[f].ping_time * 1000.0f);
                cnt++;
            }
        }
        int frags = (cl->state == QW_CS_SPAWNED && cl->edict) ? (int)cl->edict->v.frags : 0;
        if (cl->spectator) frags = -9999;
        char line[160];
        Q_snprintf(line, sizeof(line), "%d %d %d %d \"%s\" \"%s\" %d %d\n",
                   cl->userid, frags, mins, cnt ? (ping / cnt) : 0,
                   cl->name, skin, top, bot);
        Q_strlcat(out, line, sizeof(out));
    }

    QW_Netchan_OutOfBand(QW_NS_SERVER, &qw_net_from, (int)strlen(out) + 1, (const byte *)out);
}

static void QW_SVC_RemoteCommand(const char *raw_line)
{
    if (!qw_rcon_password || !qw_rcon_password->string[0]) {
        QW_Netchan_OutOfBandPrint(QW_NS_SERVER, &qw_net_from, "%cRcon password is not set on server.\n", QW_A2C_PRINT);
        return;
    }
    char pass[128], cmd_text[512];
    if (!Q1_NET_ParseRconPacket(raw_line, strlen(raw_line), pass, sizeof(pass), cmd_text, sizeof(cmd_text))) {
        QW_Netchan_OutOfBandPrint(QW_NS_SERVER, &qw_net_from, "%cBad rcon format.\n", QW_A2C_PRINT);
        return;
    }
    if (!QW_SV_ConstantTimeEqual(pass, qw_rcon_password->string)) {
        QW_Netchan_OutOfBandPrint(QW_NS_SERVER, &qw_net_from, "%cBad rcon_password.\n", QW_A2C_PRINT);
        return;
    }

    Com_Printf("QW rcon from %s: %s\n", QW_NET_AdrToString(&qw_net_from), Console_PublicCommand(cmd_text));
    Cmd_ExecuteString(&cmd_buffer, cmd_text);
    QW_Netchan_OutOfBandPrint(QW_NS_SERVER, &qw_net_from, "%cExecuted: %s\n", QW_A2C_PRINT, cmd_text);
}

static void QW_SV_ConnectionlessPacket(sizebuf_t *msg)
{
    char line[1024];
    msg->readcount = 4;
    size_t rem = SZ_Remaining(msg);
    if (rem >= sizeof(line)) rem = sizeof(line) - 1u;
    memcpy(line, msg->data + 4, rem);
    line[rem] = '\0';

    /* Trim trailing newlines/NUL */
    while (rem > 0 && (line[rem - 1] == '\n' || line[rem - 1] == '\r' || line[rem - 1] == '\0')) {
        line[--rem] = '\0';
    }
    if (!line[0]) {
        return;
    }

    if (line[0] == QW_A2A_PING && line[1] == '\0') {
        byte ack = QW_A2A_ACK;
        QW_NET_SendPacket(QW_NS_SERVER, 1, &ack, &qw_net_from);
        return;
    }

    Cmd_TokenizeString(line, false);
    if (Cmd_Argc() < 1) {
        return;
    }
    const char *c = Cmd_Argv(0);
    if (!strcmp(c, "ping") || (c[0] == QW_A2A_PING && c[1] == '\0')) {
        byte ack = QW_A2A_ACK;
        QW_NET_SendPacket(QW_NS_SERVER, 1, &ack, &qw_net_from);
    } else if (!strcmp(c, "getchallenge")) {
        QW_SVC_GetChallenge();
    } else if (!strcmp(c, "connect")) {
        QW_SVC_DirectConnect();
    } else if (!strcmp(c, "status")) {
        QW_SVC_Status();
    } else if (!strcmp(c, "rcon")) {
        QW_SVC_RemoteCommand(line);
    }
}

static void QW_SV_ReadPackets(void)
{
    static byte pkt_buf[QW_MAX_MSGLEN + 64];
    sizebuf_t msg;

    for (;;) {
        SZ_InitWrite(&msg, pkt_buf, sizeof(pkt_buf));
        if (!QW_NET_GetPacket(QW_NS_SERVER, &qw_net_from, &msg)) {
            break;
        }
        if (msg.cursize < 4u) {
            continue;
        }

        if (RL32(msg.data) == 0xffffffffu) {
            QW_SV_ConnectionlessPacket(&msg);
            continue;
        }

        if (msg.cursize < 10u) {
            continue;
        }
        int qport = (int)RL16(msg.data + 8);

        for (int i = 0; i < QW_MAX_CLIENTS; i++) {
            qw_sv_client_t *cl = &qw_sv.clients[i];
            if (cl->state == QW_CS_FREE) {
                continue;
            }
            if (!QW_NET_CompareBaseAdr(&qw_net_from, &cl->netchan.remote_address)) {
                continue;
            }
            if (cl->netchan.qport != qport) {
                continue;
            }
            if (cl->netchan.remote_address.port != qw_net_from.port) {
                cl->netchan.remote_address.port = qw_net_from.port;
            }

            if (QW_Netchan_Process(&cl->netchan, &msg, qw_sv.realtime)) {
                if (cl->state != QW_CS_ZOMBIE) {
                    cl->send_message = true;
                    QW_SV_ExecuteClientMessage(cl, &msg);
                }
            }
            break;
        }
    }
}

static void QW_SV_CheckTimeouts(void)
{
    double limit = (qw_timeout && qw_timeout->value > 5.0f) ? (double)qw_timeout->value : 65.0;
    for (int i = 0; i < QW_MAX_CLIENTS; i++) {
        qw_sv_client_t *cl = &qw_sv.clients[i];
        if (cl->state == QW_CS_FREE) continue;
        if (cl->netchan.remote_address.type == QW_NA_LOOPBACK) continue;
        if (qw_sv.realtime - cl->netchan.last_received > limit) {
            QW_SV_BroadcastPrintf(QW_PRINT_HIGH, "%s timed out\n", cl->name);
            QW_SV_DropClient(cl);
        }
    }
}

/* =========================================================================
 * Server lifecycle & map spawning
 * ========================================================================= */

bool QW_SV_IsActive(void)
{
    return q1_sv.active && Com_GameIsQW();
}

void QW_SV_Listen(bool enable, int port)
{
    QW_NET_Listen(enable, port);
}

bool QW_SV_SpawnServer(const char *mapname)
{
    if (!mapname || !mapname[0]) {
        return false;
    }

    if (!qw_sv.inited) {
        QW_SV_Init();
    }

    char clean_map[64];
    Q_strlcpy(clean_map, mapname, sizeof(clean_map));
    if (!Q_strncasecmp(clean_map, "maps/", 5)) {
        memmove(clean_map, clean_map + 5, strlen(clean_map + 5) + 1u);
    }
    size_t ml = strlen(clean_map);
    if (ml > 4 && !Q_stricmp(clean_map + ml - 4, ".bsp")) {
        clean_map[ml - 4] = '\0';
    }

    char bsp_path[MAX_QPATH];
    Q_snprintf(bsp_path, sizeof(bsp_path), "maps/%s.bsp", clean_map);

    bsp_t *world = NULL;
    int err = BSP_Load(bsp_path, &world);
    if (err || !world || !world->q1_data) {
        Com_EPrintf("QW_SV_SpawnServer: couldn't load %s (%s)\n", bsp_path, Q_ErrorString(err));
        if (world) {
            BSP_Free(world);
        }
        return false;
    }

    /* Save spawn parms for connected clients before switching map */
    for (int i = 0; i < QW_MAX_CLIENTS; i++) {
        qw_sv_client_t *cl = &qw_sv.clients[i];
        if (cl->state == QW_CS_SPAWNED && cl->edict && q1_pr.progs && !cl->spectator) {
            if (q1_pr.global_struct->SetChangeParms) {
                q1_pr.global_struct->self = Q1_EDICT_TO_PROG(cl->edict);
                Q1_PR_ExecuteProgram(q1_pr.global_struct->SetChangeParms);
                for (int j = 0; j < Q1_NUM_SPAWN_PARMS; j++) {
                    cl->spawn_parms[j] = (&q1_pr.global_struct->parm1)[j];
                }
            }
        }
    }

    /* Tear down previous map state */
    if (q1_sv.worldmodel) {
        BSP_Free(q1_sv.worldmodel);
        q1_sv.worldmodel = NULL;
    }
    Z_Freep(&q1_sv.edicts);
    memset(&q1_sv, 0, sizeof(q1_sv));
    memset(qw_sv.baselines, 0, sizeof(qw_sv.baselines));

    /* Load QuakeWorld qwprogs.dat first, falling back to progs.dat if absent */
    bool loaded_progs = false;
    if (FS_FileExists("qwprogs.dat")) {
        loaded_progs = Q1_PR_LoadProgs("qwprogs.dat");
    }
    if (!loaded_progs) {
        Com_WPrintf("QW_SV_SpawnServer: qwprogs.dat not found; falling back to progs.dat\n");
        loaded_progs = Q1_PR_LoadProgs("progs.dat");
    }
    if (!loaded_progs) {
        Com_EPrintf("QW_SV_SpawnServer: failed to load qwprogs.dat or progs.dat\n");
        BSP_Free(world);
        return false;
    }

    q1_svs.maxclients = QW_MAX_CLIENTS;
    q1_svs.maxclientslimit = QW_MAX_CLIENTS;
    q1_svs.changelevel_issued = false;

    q1_sv.max_edicts = QW_MAX_WIRE_EDICTS;
    q1_sv.edicts = Z_Mallocz((size_t)q1_sv.max_edicts * (size_t)q1_pr.edict_size);
    q1_sv.num_edicts = QW_MAX_CLIENTS + 1;
    q1_sv.time = 1.0;
    q1_sv.state = Q1_SS_LOADING;
    q1_sv.protocol = QW_PROTOCOL_VERSION;
    q1_sv.worldmodel = world;
    Q_strlcpy(q1_sv.name, clean_map, sizeof(q1_sv.name));
    Q_strlcpy(q1_sv.modelname, bsp_path, sizeof(q1_sv.modelname));

    SZ_Init(&q1_sv.datagram, q1_sv.datagram_buf, sizeof(q1_sv.datagram_buf), "qw_sv_dg");
    q1_sv.datagram.allowoverflow = true;
    SZ_Init(&qw_sv.multicast, qw_sv.multicast_buf, sizeof(qw_sv.multicast_buf), "qw_multicast");
    qw_sv.multicast.allowoverflow = true;
    SZ_Init(&qw_sv.reliable_datagram, qw_sv.reliable_datagram_buf, sizeof(qw_sv.reliable_datagram_buf), "qw_reliable");
    qw_sv.reliable_datagram.allowoverflow = true;
    QW_SV_ResetSignon();

    /* Refresh movevars from cvars */
    QW_Pmove_DefaultMovevars(&qw_sv.movevars);
    if (q1_sv_gravity)          qw_sv.movevars.gravity = q1_sv_gravity->value;
    if (q1_sv_stopspeed)        qw_sv.movevars.stopspeed = q1_sv_stopspeed->value;
    if (q1_sv_maxspeed)         qw_sv.movevars.maxspeed = q1_sv_maxspeed->value;
    if (qw_sv_spectatormaxspeed) qw_sv.movevars.spectatormaxspeed = qw_sv_spectatormaxspeed->value;
    if (q1_sv_accelerate)       qw_sv.movevars.accelerate = q1_sv_accelerate->value;
    if (qw_sv_airaccelerate)    qw_sv.movevars.airaccelerate = qw_sv_airaccelerate->value;
    if (qw_sv_wateraccelerate)  qw_sv.movevars.wateraccelerate = qw_sv_wateraccelerate->value;
    if (q1_sv_friction)         qw_sv.movevars.friction = q1_sv_friction->value;
    if (qw_sv_waterfriction)    qw_sv.movevars.waterfriction = qw_sv_waterfriction->value;

    /* Precache world & inline submodels */
    Q_strlcpy(q1_sv.model_precache[1], bsp_path, sizeof(q1_sv.model_precache[1]));
    q1_sv.models[1] = world;
    int num_sub = world->q1_data->num_submodels;
    for (int i = 1; i < num_sub && (i + 1) < QW_MAX_MODELS; i++) {
        Q_snprintf(q1_sv.model_precache[i + 1], sizeof(q1_sv.model_precache[i + 1]), "*%d", i);
        q1_sv.models[i + 1] = world;
    }

    /* Initialize worldspawn edict (0) & client edicts (1..32) */
    Q1_SV_ClearWorld();
    q1_edict_t *w_ent = Q1_EDICT_NUM(0);
    Q1_ED_ClearEdict(w_ent);
    w_ent->v.model = Q1_PR_SetEngineString(q1_sv.modelname);
    w_ent->v.modelindex = 1.0f;
    w_ent->v.solid = Q1_SOLID_BSP;
    w_ent->v.movetype = Q1_MOVETYPE_PUSH;

    for (int i = 0; i < QW_MAX_CLIENTS; i++) {
        q1_edict_t *ce = Q1_EDICT_NUM(i + 1);
        Q1_ED_ClearEdict(ce);
        qw_sv.clients[i].edict = ce;
    }

    /* Sync initial QuakeC globals */
    q1_pr.global_struct->world = Q1_EDICT_TO_PROG(w_ent);
    q1_pr.global_struct->mapname = Q1_PR_SetEngineString(q1_sv.name);
    q1_pr.global_struct->serverflags = (float)q1_svs.serverflags;
    q1_pr.global_struct->deathmatch = q1_deathmatch ? q1_deathmatch->value : 1.0f;
    q1_pr.global_struct->coop = q1_coop ? q1_coop->value : 0.0f;
    q1_pr.global_struct->teamplay = q1_teamplay ? q1_teamplay->value : 0.0f;

    /* Load BSP entities and invoke spawn functions */
    Q1_ED_LoadFromFile(world->entitystring);

    /* Run two warm-up physics frames to settle items/doors */
    q1_sv.active = true;
    q1_host_frametime = 0.05;
    Q1_SV_Physics();
    Q1_SV_Physics();

    /* Capture entity baselines into signon buffers */
    for (int i = 1; i < q1_sv.num_edicts && i < QW_MAX_WIRE_EDICTS; i++) {
        q1_edict_t *ent = Q1_EDICT_NUM(i);
        if (!ent->free && ent->v.modelindex > 0.0f) {
            QW_SV_AddBaseline(ent);
        }
    }
    qw_sv.signon_buffer_size[qw_sv.num_signon_buffers - 1] = (int)qw_sv.signon.cursize;

    /* Cache special model indices for playerinfo & nail packing */
    qw_sv.sv_playermodel    = Q1_SV_ModelIndex("progs/player.mdl");
    qw_sv.sv_nailmodel      = Q1_SV_ModelIndex("progs/spike.mdl");
    qw_sv.sv_supernailmodel = Q1_SV_ModelIndex("progs/s_spike.mdl");

    q1_sv.state = Q1_SS_ACTIVE;
    qw_sv.spawncount++;
    qw_sv.next_physics_time = qw_sv.realtime;
    QW_SV_UpdateServerInfo();

    /* Ensure server UDP socket is listening on port 27500 (or custom port / net_port) */
    if (!QW_NET_IsListening()) {
        int port = (int)Cvar_VariableInteger("port");
        if (port <= 0 || port > 65535) {
            port = (int)Cvar_VariableInteger("net_port");
        }
        if (port <= 0 || port > 65535) {
            port = QW_PORT_SERVER;
        }
        QW_NET_Listen(true, port);
    }

    /* Notify already-connected clients to reconnect to the new map */
    for (int i = 0; i < QW_MAX_CLIENTS; i++) {
        qw_sv_client_t *cl = &qw_sv.clients[i];
        if (cl->state < QW_CS_CONNECTED) continue;
        cl->state = QW_CS_CONNECTED;
        QW_ClientReliableWriteByte(cl, QW_SVC_STUFFTEXT);
        QW_ClientReliableWriteString(cl, "changing\n");
        QW_ClientReliableWriteByte(cl, QW_SVC_STUFFTEXT);
        QW_ClientReliableWriteString(cl, "reconnect\n");
    }

    Com_Printf("QuakeWorld server spawned map '%s' (%s, checksum=%u/%u)\n",
               clean_map,
               q1_pr.is_qw ? "qwprogs.dat" : "progs.dat",
               world->q1_data->qw_checksum,
               world->q1_data->qw_checksum2);
    return true;
}

unsigned QW_SV_Frame(unsigned msec)
{
    if (!qw_sv.inited) {
        return 0;
    }

    double dt = (double)msec * 0.001;
    if (dt < 0.0) dt = 0.0;
    if (dt > 0.25) dt = 0.25;
    qw_sv.realtime += dt;

    if (!q1_sv.active) {
        return 0;
    }

    QW_SV_UpdateServerInfo();
    QW_SV_CheckTimeouts();
    QW_SV_ReadPackets();

    double mintic = (qw_sv_mintic && qw_sv_mintic->value > 0.001f) ? (double)qw_sv_mintic->value : 0.013;
    double maxtic = (qw_sv_maxtic && qw_sv_maxtic->value > mintic) ? (double)qw_sv_maxtic->value : 0.1;

    if (!q1_sv.paused) {
        double phys_dt = qw_sv.realtime - qw_sv.next_physics_time;
        if (phys_dt >= mintic) {
            if (phys_dt > maxtic) {
                phys_dt = maxtic;
            }
            qw_sv.next_physics_time = qw_sv.realtime;
            q1_host_frametime = phys_dt;
            q1_pr.global_struct->frametime = (float)phys_dt;
            Q1_SV_Physics();
        }
    }

    QW_SV_SendClientMessages();

    /* Wake promptly on dedicated servers so 77 Hz QW clients get 1:1 replies
     * without coalescing packet sequences into false packet-loss readings. */
    for (int i = 0; i < QW_MAX_CLIENTS; i++) {
        if (qw_sv.clients[i].state >= QW_CS_CONNECTED) {
            return 4u;
        }
    }
    return 13u;
}

/* =========================================================================
 * Server console commands
 * ========================================================================= */

static void QW_SV_Map_f(void)
{
    if (Cmd_Argc() < 2) {
        Com_Printf("usage: map <mapname>\n");
        return;
    }
    const char *map = Cmd_Argv(1);
    if (!QW_SV_SpawnServer(map)) {
        return;
    }
#if USE_CLIENT
    if (!COM_DEDICATED) {
        QW_CL_Connect("local");
    }
#endif
}

static void QW_SV_Serverinfo_f(void)
{
    if (Cmd_Argc() == 1) {
        Com_Printf("Server info settings:\n%s\n", qw_sv.info);
        return;
    }
    if (Cmd_Argc() != 3) {
        Com_Printf("usage: serverinfo [ <key> <value> ]\n");
        return;
    }
    if (Cmd_Argv(1)[0] == '*') {
        Com_Printf("Star variables cannot be changed.\n");
        return;
    }
    QW_SV_SetServerInfoKey(Cmd_Argv(1), Cmd_Argv(2));
}

static void QW_SV_Localinfo_f(void)
{
    if (Cmd_Argc() == 1) {
        Com_Printf("Local info settings:\n%s\n", qw_sv.localinfo);
        return;
    }
    if (Cmd_Argc() != 3) {
        Com_Printf("usage: localinfo [ <key> <value> ]\n");
        return;
    }
    if (Cmd_Argv(1)[0] == '*') {
        Com_Printf("Star variables cannot be changed.\n");
        return;
    }
    QW_Info_SetValueForKey(qw_sv.localinfo, Cmd_Argv(1), Cmd_Argv(2), sizeof(qw_sv.localinfo));
}

static void QW_SV_Status_f(void)
{
    Com_Printf("host:     %s\n", q1_hostname ? q1_hostname->string : "fnTech2 QW");
    Com_Printf("map:      %s\n", q1_sv.active ? q1_sv.name : "(none)");
    Com_Printf("protocol: %d (QuakeWorld)\n", QW_PROTOCOL_VERSION);
    Com_Printf("udp port: %d (%s)\n", QW_NET_ListenPort(), QW_NET_IsListening() ? "listening" : "closed");
    Com_Printf("userid frags name                 address\n");
    Com_Printf("------ ----- -------------------- ---------------------\n");
    for (int i = 0; i < QW_MAX_CLIENTS; i++) {
        qw_sv_client_t *cl = &qw_sv.clients[i];
        if (cl->state == QW_CS_FREE) continue;
        Com_Printf("%6d %5d %-20s %s%s\n",
                   cl->userid,
                   (cl->state == QW_CS_SPAWNED && cl->edict) ? (int)cl->edict->v.frags : 0,
                   cl->name,
                   QW_NET_AdrToString(&cl->netchan.remote_address),
                   cl->spectator ? " (spec)" : "");
    }
}

static void QW_SV_Kick_f(void)
{
    if (Cmd_Argc() < 2) {
        Com_Printf("usage: kick <name or userid>\n");
        return;
    }
    const char *target = Cmd_Argv(1);
    int uid = atoi(target);
    for (int i = 0; i < QW_MAX_CLIENTS; i++) {
        qw_sv_client_t *cl = &qw_sv.clients[i];
        if (cl->state == QW_CS_FREE) continue;
        if (!Q_stricmp(cl->name, target) || (uid > 0 && cl->userid == uid)) {
            QW_SV_BroadcastPrintf(QW_PRINT_HIGH, "%s was kicked\n", cl->name);
            QW_SV_DropClient(cl);
            return;
        }
    }
    Com_Printf("Couldn't find user %s\n", target);
}

static void QW_SV_ConSay_f(void)
{
    if (!q1_sv.active || Cmd_Argc() < 2) {
        return;
    }
    QW_SV_BroadcastPrintf(QW_PRINT_CHAT, "console: %s\n", Cmd_Args());
}

void QW_SV_Init(void)
{
    if (qw_sv.inited) {
        return;
    }
    memset(&qw_sv, 0, sizeof(qw_sv));
    QW_Netchan_Init();
    QW_Pmove_DefaultMovevars(&qw_sv.movevars);

    /* Ensure shared Q1 gameplay cvars exist (with QW deathmatch=1 default) */
    q1_skill             = Cvar_Get("skill", "1", 0);
    q1_coop              = Cvar_Get("coop", "0", 0);
    q1_deathmatch        = Cvar_Get("deathmatch", "1", CVAR_SERVERINFO);
    q1_teamplay          = Cvar_Get("teamplay", "0", CVAR_SERVERINFO);
    q1_fraglimit         = Cvar_Get("fraglimit", "0", CVAR_SERVERINFO);
    q1_timelimit         = Cvar_Get("timelimit", "0", CVAR_SERVERINFO);
    q1_samelevel         = Cvar_Get("samelevel", "0", CVAR_SERVERINFO);
    q1_noexit            = Cvar_Get("noexit", "0", 0);
    q1_nomonsters        = Cvar_Get("nomonsters", "0", 0);
    q1_registered        = Cvar_Get("registered", "1", 0);
    q1_temp1             = Cvar_Get("temp1", "0", 0);
    q1_saved1            = Cvar_Get("saved1", "0", 0);
    q1_saved2            = Cvar_Get("saved2", "0", 0);
    q1_saved3            = Cvar_Get("saved3", "0", 0);
    q1_saved4            = Cvar_Get("saved4", "0", 0);
    q1_savedgamecfg      = Cvar_Get("savedgamecfg", "0", 0);
    q1_scratch1          = Cvar_Get("scratch1", "0", 0);
    q1_scratch2          = Cvar_Get("scratch2", "0", 0);
    q1_scratch3          = Cvar_Get("scratch3", "0", 0);
    q1_scratch4          = Cvar_Get("scratch4", "0", 0);
    q1_sv_gravity        = Cvar_Get("sv_gravity", "800", 0);
    q1_sv_friction       = Cvar_Get("sv_friction", "6", 0);
    q1_sv_edgefriction   = Cvar_Get("edgefriction", "2", 0);
    q1_sv_stopspeed      = Cvar_Get("sv_stopspeed", "100", 0);
    q1_sv_maxspeed       = Cvar_Get("sv_maxspeed", "320", 0);
    q1_sv_maxvelocity    = Cvar_Get("sv_maxvelocity", "2000", 0);
    q1_sv_accelerate     = Cvar_Get("sv_accelerate", "10", 0);
    q1_sv_idealpitchscale = Cvar_Get("sv_idealpitchscale", "0.8", 0);
    q1_sv_aim            = Cvar_Get("sv_aim", "2", 0);
    q1_sv_nostep         = Cvar_Get("sv_nostep", "0", 0);
    q1_sv_cheats         = Cvar_Get("sv_cheats", "0", 0);
    q1_sv_protocol       = Cvar_Get("sv_protocol", "28", 0);
    q1_sv_ticrate        = Cvar_Get("sys_ticrate", "0.013", 0);
    q1_max_edicts        = Cvar_Get("sv_max_edicts", "512", 0);
    q1_hostname          = Cvar_Get("hostname", "fnTech2 QuakeWorld", CVAR_ARCHIVE);
    q1_pausable          = Cvar_Get("pausable", "1", 0);
    q1_hipnotic          = Cvar_Get("hipnotic", "0", 0);
    q1_rogue             = Cvar_Get("rogue", "0", 0);

    qw_maxclients           = Cvar_Get("maxclients", "8", CVAR_SERVERINFO);
    qw_maxspectators        = Cvar_Get("maxspectators", "8", CVAR_SERVERINFO);
    qw_sv_mapcheck          = Cvar_Get("sv_mapcheck", "1", 0);
    qw_sv_phs               = Cvar_Get("sv_phs", "1", 0);
    qw_sv_spectalk          = Cvar_Get("sv_spectalk", "1", 0);
    qw_sv_highchars         = Cvar_Get("sv_highchars", "1", 0);
    qw_sv_watervis          = Cvar_Get("sv_watervis", "0", 0);
    qw_sv_mintic            = Cvar_Get("sv_mintic", "0.013", 0);
    qw_sv_maxtic            = Cvar_Get("sv_maxtic", "0.1", 0);
    qw_sv_password          = Cvar_Get("password", "", 0);
    qw_sv_spectator_password = Cvar_Get("spectator_password", "", 0);
    qw_rcon_password        = Cvar_Get("rcon_password", "", CVAR_PRIVATE);
    qw_allow_download       = Cvar_Get("allow_download", "1", 0);
    qw_allow_download_skins = Cvar_Get("allow_download_skins", "1", 0);
    qw_allow_download_models = Cvar_Get("allow_download_models", "1", 0);
    qw_allow_download_sounds = Cvar_Get("allow_download_sounds", "1", 0);
    qw_allow_download_maps  = Cvar_Get("allow_download_maps", "1", 0);
    qw_sv_airaccelerate     = Cvar_Get("sv_airaccelerate", "0.7", 0);
    qw_sv_wateraccelerate   = Cvar_Get("sv_wateraccelerate", "10", 0);
    qw_sv_waterfriction     = Cvar_Get("sv_waterfriction", "1", 0);
    qw_sv_spectatormaxspeed = Cvar_Get("sv_spectatormaxspeed", "500", 0);
    qw_timeout              = Cvar_Get("timeout", "65", 0);

    Cmd_AddCommand("map", QW_SV_Map_f);
    Cmd_AddCommand("changelevel", QW_SV_Map_f);
    Cmd_AddCommand("serverinfo", QW_SV_Serverinfo_f);
    Cmd_AddCommand("localinfo", QW_SV_Localinfo_f);
    Cmd_AddCommand("status", QW_SV_Status_f);
    Cmd_AddCommand("kick", QW_SV_Kick_f);
    if (COM_DEDICATED) {
        Cmd_AddCommand("say", QW_SV_ConSay_f);
    }

    qw_sv.inited = true;
    QW_SV_UpdateServerInfo();
}

void QW_SV_Shutdown(bool crash)
{
    (void)crash;
    if (!qw_sv.inited) {
        return;
    }
    for (int i = 0; i < QW_MAX_CLIENTS; i++) {
        if (qw_sv.clients[i].state != QW_CS_FREE) {
            QW_SV_DropClient(&qw_sv.clients[i]);
        }
    }
    if (q1_sv.worldmodel) {
        BSP_Free(q1_sv.worldmodel);
        q1_sv.worldmodel = NULL;
    }
    Z_Freep(&q1_sv.edicts);
    Q1_PR_Shutdown();
    QW_NET_Listen(false, 0);
    memset(&q1_sv, 0, sizeof(q1_sv));
    qw_sv.inited = false;
}
