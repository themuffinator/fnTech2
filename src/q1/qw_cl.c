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
#include "q1/q1_client.h"
#include "q1/q1_model.h"
#include "q1/q1_server.h"
#include "q1/q1_wad.h"
#include "client/client.h"
#include "client/enhanced_effects.h"
#include "client/gamepad.h"
#include "client/liquid_splash.h"
#include "client/pickup_visibility.h"
#include "client/sound/sound.h"
#include "common/bsp.h"
#include "common/cmd.h"
#include "common/common.h"
#include "common/cvar.h"
#include "common/files.h"
#include "common/game_profile.h"
#include "common/intreadwrite.h"
#include "common/math.h"
#include "common/sizebuf.h"
#include "common/zone.h"
#include "refresh/refresh.h"
#include "system/system.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if USE_CLIENT

#define QW_STAT_ITEMS           15
#define QW_MAX_EXPLOSIONS       32
#define QW_MAX_CLIENT_NAILS     32

typedef enum {
    QW_CA_DISCONNECTED = 0,
    QW_CA_DEMOSTART    = 1,
    QW_CA_CONNECTED    = 2,
    QW_CA_ONSERVER     = 3,
    QW_CA_ACTIVE       = 4,
} qw_connstate_t;

typedef struct {
    qw_usercmd_t            cmd;
    double                  senttime;
    double                  receivedtime;
    int                     delta_sequence;
    bool                    invalid;
    qw_player_state_t       playerstate[QW_MAX_CLIENTS];
    qw_packet_entities_t    packet_entities;
} qw_cl_frame_t;

typedef struct {
    vec3_t      origin;
    double      start_time;
    int         modelindex;
} qw_explosion_t;

typedef struct {
    vec3_t      origin;
    vec3_t      angles;
} qw_nail_t;

typedef struct {
    int         entnum;
    vec3_t      origin;
    vec3_t      angles;
    int         modelindex;
    int         frame;
    int         colormap;
    int         skinnum;
    int         effects;
} qw_saved_static_t;

static struct {
    bool                inited;
    qw_connstate_t      state;
    double              realtime;
    double              time;
    double              connect_time;
    int                 challenge;
    int                 qport;
    int                 servercount;
    char                servername[256];
    qw_netadr_t         server_addr;
    qw_netchan_t        netchan;

    char                userinfo[QW_MAX_INFO_STRING];
    char                serverinfo[QW_MAX_SERVERINFO_STRING];
    char                gamedir[64];

    int                 playernum;
    bool                spectator;
    int                 spec_track;
    int                 validsequence;
    int                 parsecount;
    int                 oldparsecount;
    int                 last_synced_seq;
    double              snap_time;
    double              prev_snap_time;

    /* Negotiated protocol extension bitmasks (FTEX / FTE2 / MVD1) */
    uint32_t            fte1_extensions;
    uint32_t            fte2_extensions;
    uint32_t            mvd1_extensions;

    qw_movevars_t       movevars;
    float               entgravity;
    float               maxspeed;

    qw_player_info_t    players[QW_MAX_CLIENTS];
    qw_entity_state_t   baselines[QW_MAX_WIRE_EDICTS];
    qw_cl_frame_t       frames[QW_UPDATE_BACKUP];

    /* Client-side predicted state */
    vec3_t              simorg;
    vec3_t              simvel;
    vec3_t              simangles;
    int                 onground;
    int                 waterlevel;
    float               crouch;
    bool                sim_valid;

    /* Current frame nails & explosions */
    qw_nail_t           nails[QW_MAX_CLIENT_NAILS];
    int                 num_nails;
    qw_explosion_t      explosions[QW_MAX_EXPLOSIONS];
    int                 spike_model_idx;
    int                 explod_model_idx;
    int                 player_model_idx;

    /* Preserved static entities for mid-game .qwd recording */
    qw_saved_static_t   saved_statics[256];
    int                 num_saved_statics;

    /* Download state */
    qhandle_t           download_file;
    char                download_name[MAX_QPATH];
    char                download_temp[MAX_QPATH];
    int                 download_percent;

    /* Demo recording (.qwd) and playback (.qwd / .mvd) */
    bool                demorecording;
    qhandle_t           demorec_file;
    double              demorec_start;

    bool                demoplayback;
    bool                demo_is_mvd;
    bool                timedemo;
    bool                demo_paused;
    double              demo_speed;
    qhandle_t           demoplay_file;
    int64_t             demo_file_size;
    int64_t             demo_file_pos;
    double              demo_time;
    double              demo_next_time;
    bool                demo_have_pending_hdr;
    int                 demo_pending_type;
    uint32_t            demo_pending_target;
    int                 td_startframe;
    double              td_starttime;

    /* Movement packet cadence */
    double              last_cmd_time;
    double              cmd_accum;
    bool                send_initial_cmd;
} qw_cl;

/* Client cvars */
static cvar_t *qw_cl_name;
static cvar_t *qw_cl_team;
static cvar_t *qw_cl_skin;
static cvar_t *qw_cl_topcolor;
static cvar_t *qw_cl_bottomcolor;
static cvar_t *qw_cl_rate;
static cvar_t *qw_cl_msg;
static cvar_t *qw_cl_noaim;
static cvar_t *qw_cl_spectator;
static cvar_t *qw_cl_password;
static cvar_t *qw_cl_nopred;
static cvar_t *qw_cl_pushlatency;
static cvar_t *qw_cl_noskins;
static cvar_t *qw_cl_maxfps;
static cvar_t *qw_cl_physfps;
static cvar_t *qw_cl_nolerp;

static void QW_CL_ReadDemoPackets(void);

/* Forward declarations */
static void QW_CL_ParseServerMessage(sizebuf_t *msg);
static void QW_CL_UpdateUserinfoFromCvars(bool notify_server);
static void QW_CL_InvalidateAllSkins(void);

/* =========================================================================
 * Custom 8-bit .pcx player skin loader + Quake shirt/pants translation
 * ========================================================================= */

static void QW_BuildTranslationTable(int topcolor, int bottomcolor, byte table[256])
{
    for (int i = 0; i < 256; i++) {
        table[i] = (byte)i;
    }
    int top = Q_clip(topcolor, 0, 13) * 16;
    int bot = Q_clip(bottomcolor, 0, 13) * 16;
    for (int i = 0; i < 16; i++) {
        if (top < 128) {
            table[16 + i] = (byte)(top + i);
        } else {
            table[16 + i] = (byte)(top + 15 - i);
        }
        if (bot < 128) {
            table[96 + i] = (byte)(bot + i);
        } else {
            table[96 + i] = (byte)(bot + 15 - i);
        }
    }
}

static bool QW_DecodePCX8(const byte *raw, size_t len, int *out_w, int *out_h, byte **out_indices)
{
    if (!raw || len < 128u || raw[0] != 0x0a || raw[2] != 1 || raw[3] != 8) {
        return false;
    }
    int xmin = (int)RL16(raw + 4);
    int ymin = (int)RL16(raw + 6);
    int xmax = (int)RL16(raw + 8);
    int ymax = (int)RL16(raw + 10);
    int bpl  = (int)RL16(raw + 66);
    int w = xmax - xmin + 1;
    int h = ymax - ymin + 1;
    if (w <= 0 || h <= 0 || w > 1024 || h > 1024 || bpl < w || bpl > 2048) {
        return false;
    }

    byte *pix = Z_Mallocz((size_t)w * (size_t)h);
    const byte *src = raw + 128;
    const byte *end = raw + len;

    for (int y = 0; y < h; y++) {
        int x = 0;
        while (x < bpl && src < end) {
            byte b = *src++;
            int count = 1;
            if ((b & 0xc0u) == 0xc0u) {
                count = (int)(b & 0x3fu);
                if (src >= end) break;
                b = *src++;
            }
            for (int c = 0; c < count && x < bpl; c++, x++) {
                if (x < w) {
                    pix[y * w + x] = b;
                }
            }
        }
    }

    *out_w = w;
    *out_h = h;
    *out_indices = pix;
    return true;
}

static void QW_CL_InvalidateAllSkins(void)
{
    for (int i = 0; i < QW_MAX_CLIENTS; i++) {
        qw_cl.players[i].translated_skin = 0;
        qw_cl.players[i].translated_top = -1;
        qw_cl.players[i].translated_bottom = -1;
        qw_cl.players[i].translated_skin_name[0] = '\0';
    }
}

qhandle_t QW_CL_GetPlayerSkinHandle(int slot, int skinnum)
{
    (void)skinnum;
    if (slot < 0 || slot >= QW_MAX_CLIENTS) {
        return 0;
    }
    if (qw_cl_noskins && qw_cl_noskins->integer) {
        return 0;
    }

    qw_player_info_t *pi = &qw_cl.players[slot];
    const char *skin_name = pi->skin[0] ? pi->skin : "base";
    if (!Q_stricmp(skin_name, "base")) {
        return 0; /* Use default player.mdl translated skin path */
    }

    if (pi->translated_skin &&
        pi->translated_top == pi->topcolor &&
        pi->translated_bottom == pi->bottomcolor &&
        !Q_stricmp(pi->translated_skin_name, skin_name)) {
        return pi->translated_skin;
    }

    /* Validate single-segment safe skin name */
    if (strstr(skin_name, "..") || strchr(skin_name, '/') || strchr(skin_name, '\\')) {
        return 0;
    }

    char vfs_path[MAX_QPATH];
    Q_snprintf(vfs_path, sizeof(vfs_path), "skins/%s.pcx", skin_name);
    byte *raw = NULL;
    int len = FS_LoadFile(vfs_path, (void **)&raw);
    if (!raw || len <= 0) {
        if (raw) FS_FreeFile(raw);
        return 0;
    }

    int w = 0, h = 0;
    byte *indices = NULL;
    bool ok = QW_DecodePCX8(raw, (size_t)len, &w, &h, &indices);
    FS_FreeFile(raw);
    if (!ok || !indices) {
        return 0;
    }

    byte trans[256];
    QW_BuildTranslationTable(pi->topcolor, pi->bottomcolor, trans);
    const uint32_t *pal = Q1_Palette_RGBA_Opaque();

    byte *rgba = Z_Malloc((size_t)w * (size_t)h * 4u);
    for (int i = 0; i < w * h; i++) {
        uint32_t c = pal[trans[indices[i]]];
        rgba[i * 4 + 0] = (byte)(c & 0xffu);
        rgba[i * 4 + 1] = (byte)((c >> 8) & 0xffu);
        rgba[i * 4 + 2] = (byte)((c >> 16) & 0xffu);
        rgba[i * 4 + 3] = 255;
    }
    Z_Free(indices);

    char tex_key[128];
    Q_snprintf(tex_key, sizeof(tex_key), "*qw/skin_%d_%s_%d_%d",
               slot, skin_name, pi->topcolor, pi->bottomcolor);
    qhandle_t htex = R_RegisterRawImage(tex_key, w, h, rgba, IT_SKIN, IF_NONE);
    Z_Free(rgba);

    pi->translated_skin = htex;
    pi->translated_top = pi->topcolor;
    pi->translated_bottom = pi->bottomcolor;
    Q_strlcpy(pi->translated_skin_name, skin_name, sizeof(pi->translated_skin_name));
    return htex;
}

/* =========================================================================
 * Scoreboard & state accessors
 * ========================================================================= */

int QW_CL_GetMaxPlayers(void)
{
    return QW_MAX_CLIENTS;
}

const qw_player_info_t *QW_CL_GetPlayerInfo(int slot)
{
    if (slot < 0 || slot >= QW_MAX_CLIENTS) {
        return NULL;
    }
    return &qw_cl.players[slot];
}

const char *QW_CL_GetServerInfoValue(const char *key)
{
    return QW_Info_ValueForKey(qw_cl.serverinfo, key);
}

bool QW_CL_IsSpectator(void)
{
    return qw_cl.spectator;
}

int QW_CL_GetSpectatorTrack(void)
{
    return qw_cl.spec_track;
}

double QW_CL_GetRealTime(void)
{
    return qw_cl.realtime;
}

bool QW_CL_IsConnected(void)
{
    return qw_cl.state >= QW_CA_CONNECTED || qw_cl.demoplayback;
}

bool QW_CL_IsActive(void)
{
    return qw_cl.state == QW_CA_ACTIVE;
}

/* =========================================================================
 * Demo recording (.qwd) and playback (.qwd & .mvd)
 * ========================================================================= */

static void QW_CL_WriteDemoPacket(int type, const void *data, int len)
{
    if (!qw_cl.demorecording || !qw_cl.demorec_file) {
        return;
    }
    float t = (float)(qw_cl.realtime - qw_cl.demorec_start);
    byte hdr[9];
    uint32_t tf = 0;
    memcpy(&tf, &t, 4);
    WL32(hdr, tf);
    hdr[4] = (byte)type;

    if (type == QW_DEM_READ) {
        WL32(hdr + 5, (uint32_t)len);
        FS_Write(hdr, 9, qw_cl.demorec_file);
        if (len > 0 && data) {
            FS_Write(data, (size_t)len, qw_cl.demorec_file);
        }
    } else if (type == QW_DEM_SET) {
        FS_Write(hdr, 5, qw_cl.demorec_file);
        if (len > 0 && data) {
            FS_Write(data, (size_t)len, qw_cl.demorec_file);
        }
    } else if (type == QW_DEM_CMD) {
        FS_Write(hdr, 5, qw_cl.demorec_file);
        if (len > 0 && data) {
            FS_Write(data, (size_t)len, qw_cl.demorec_file);
        }
    }
}

static void QW_CL_WriteDemoSynthPacket(const sizebuf_t *payload)
{
    if (!qw_cl.demorecording || !qw_cl.demorec_file || !payload || payload->cursize == 0) {
        return;
    }
    static uint32_t synth_seq = 1;
    byte pkt[QW_MAX_MSGLEN + 16];
    size_t copy = min((size_t)payload->cursize, sizeof(pkt) - 8u);
    WL32(pkt + 0, synth_seq++);
    WL32(pkt + 4, synth_seq);
    memcpy(pkt + 8, payload->data, copy);
    QW_CL_WriteDemoPacket(QW_DEM_READ, pkt, (int)(copy + 8u));
}

void QW_CL_RecordDemo(const char *name)
{
    if (!name || !name[0]) {
        Com_Printf("Usage: record <demoname>\n");
        return;
    }
    if (qw_cl.state != QW_CA_ACTIVE) {
        Com_Printf("QW record: you must be connected to a server before recording.\n");
        return;
    }
    if (qw_cl.demorecording) {
        QW_CL_StopDemo();
    }
    if (strstr(name, "..") || strchr(name, ':') || strchr(name, '\\')) {
        Com_Printf("QW record: invalid demo filename '%s'\n", name);
        return;
    }

    char path[MAX_QPATH];
    Q_strlcpy(path, name, sizeof(path));
    size_t l = strlen(path);
    if (l < 4 || Q_stricmp(path + l - 4, ".qwd") != 0) {
        Q_strlcat(path, ".qwd", sizeof(path));
    }

    qhandle_t f = 0;
    int64_t rc = FS_OpenFile(path, &f, FS_MODE_WRITE);
    if (rc < 0 || !f) {
        Com_EPrintf("QW record: couldn't open %s for writing\n", path);
        return;
    }

    qw_cl.demorec_file = f;
    qw_cl.demorecording = true;
    qw_cl.demorec_start = qw_cl.realtime;

    /* Synthesize full initial state so .qwd is self-contained even when started mid-match */
    byte buf[QW_MAX_MSGLEN];
    sizebuf_t msg;

    /* 1. serverdata + cdtrack + fullserverinfo */
    SZ_InitWrite(&msg, buf, sizeof(buf));
    SZ_WriteByte(&msg, QW_SVC_SERVERDATA);
    SZ_WriteLong(&msg, QW_PROTOCOL_VERSION);
    SZ_WriteLong(&msg, qw_cl.servercount);
    SZ_WriteString(&msg, qw_cl.gamedir[0] ? qw_cl.gamedir : "qw");
    SZ_WriteByte(&msg, qw_cl.playernum | (qw_cl.spectator ? 128 : 0));
    SZ_WriteString(&msg, q1_cl.levelname);
    Q1_MSG_WriteFloat(&msg, qw_cl.movevars.gravity);
    Q1_MSG_WriteFloat(&msg, qw_cl.movevars.stopspeed);
    Q1_MSG_WriteFloat(&msg, qw_cl.movevars.maxspeed);
    Q1_MSG_WriteFloat(&msg, qw_cl.movevars.spectatormaxspeed);
    Q1_MSG_WriteFloat(&msg, qw_cl.movevars.accelerate);
    Q1_MSG_WriteFloat(&msg, qw_cl.movevars.airaccelerate);
    Q1_MSG_WriteFloat(&msg, qw_cl.movevars.wateraccelerate);
    Q1_MSG_WriteFloat(&msg, qw_cl.movevars.friction);
    Q1_MSG_WriteFloat(&msg, qw_cl.movevars.waterfriction);
    Q1_MSG_WriteFloat(&msg, qw_cl.movevars.entgravity);
    SZ_WriteByte(&msg, QW_SVC_CDTRACK);
    SZ_WriteByte(&msg, q1_cl.cdtrack);
    SZ_WriteByte(&msg, QW_SVC_STUFFTEXT);
    SZ_WriteString(&msg, va("fullserverinfo \"%s\"\n", qw_cl.serverinfo));
    QW_CL_WriteDemoSynthPacket(&msg);

    /* 2. soundlist chunks */
    int sidx = 0;
    while (1 + sidx < QW_MAX_SOUNDS && q1_cl.sound_names[1 + sidx][0]) {
        SZ_InitWrite(&msg, buf, sizeof(buf));
        SZ_WriteByte(&msg, QW_SVC_SOUNDLIST);
        SZ_WriteByte(&msg, sidx);
        while (1 + sidx < QW_MAX_SOUNDS && q1_cl.sound_names[1 + sidx][0] && msg.cursize < 900) {
            SZ_WriteString(&msg, q1_cl.sound_names[1 + sidx]);
            sidx++;
        }
        SZ_WriteByte(&msg, 0);
        SZ_WriteByte(&msg, (1 + sidx < QW_MAX_SOUNDS && q1_cl.sound_names[1 + sidx][0]) ? sidx : 0);
        QW_CL_WriteDemoSynthPacket(&msg);
    }

    /* 3. modellist chunks */
    int midx = 0;
    while (1 + midx < QW_MAX_MODELS && q1_cl.model_names[1 + midx][0]) {
        SZ_InitWrite(&msg, buf, sizeof(buf));
        SZ_WriteByte(&msg, QW_SVC_MODELLIST);
        SZ_WriteByte(&msg, midx);
        while (1 + midx < QW_MAX_MODELS && q1_cl.model_names[1 + midx][0] && msg.cursize < 900) {
            SZ_WriteString(&msg, q1_cl.model_names[1 + midx]);
            midx++;
        }
        SZ_WriteByte(&msg, 0);
        SZ_WriteByte(&msg, (1 + midx < QW_MAX_MODELS && q1_cl.model_names[1 + midx][0]) ? midx : 0);
        QW_CL_WriteDemoSynthPacket(&msg);
    }

    /* 4. static entities & baselines */
    SZ_InitWrite(&msg, buf, sizeof(buf));
    for (int i = 0; i < qw_cl.num_saved_statics; i++) {
        const qw_saved_static_t *se = &qw_cl.saved_statics[i];
        if (msg.cursize > 1100) {
            QW_CL_WriteDemoSynthPacket(&msg);
            SZ_Clear(&msg);
        }
        SZ_WriteByte(&msg, QW_SVC_SPAWNSTATIC);
        SZ_WriteByte(&msg, se->modelindex & 255);
        SZ_WriteByte(&msg, se->frame & 255);
        SZ_WriteByte(&msg, se->colormap & 255);
        SZ_WriteByte(&msg, se->skinnum & 255);
        for (int j = 0; j < 3; j++) {
            Q1_MSG_WriteCoord(&msg, se->origin[j], 0u);
            Q1_MSG_WriteAngle(&msg, se->angles[j], 0u);
        }
    }
    for (int i = 1; i < QW_MAX_WIRE_EDICTS; i++) {
        const qw_entity_state_t *b = &qw_cl.baselines[i];
        if (!b->modelindex) continue;
        if (msg.cursize > 1100) {
            QW_CL_WriteDemoSynthPacket(&msg);
            SZ_Clear(&msg);
        }
        SZ_WriteByte(&msg, QW_SVC_SPAWNBASELINE);
        SZ_WriteShort(&msg, i);
        SZ_WriteByte(&msg, b->modelindex & 255);
        SZ_WriteByte(&msg, b->frame & 255);
        SZ_WriteByte(&msg, b->colormap & 255);
        SZ_WriteByte(&msg, b->skinnum & 255);
        for (int j = 0; j < 3; j++) {
            Q1_MSG_WriteCoord(&msg, b->origin[j], 0u);
            Q1_MSG_WriteAngle(&msg, b->angles[j], 0u);
        }
    }
    if (msg.cursize > 0) {
        QW_CL_WriteDemoSynthPacket(&msg);
    }

    /* 5. lightstyles + players + current stats */
    SZ_InitWrite(&msg, buf, sizeof(buf));
    for (int i = 0; i < Q1_MAX_LIGHTSTYLES; i++) {
        if (!q1_cl.lightstyles[i][0]) continue;
        if (msg.cursize > 1100) {
            QW_CL_WriteDemoSynthPacket(&msg);
            SZ_Clear(&msg);
        }
        SZ_WriteByte(&msg, QW_SVC_LIGHTSTYLE);
        SZ_WriteByte(&msg, i);
        SZ_WriteString(&msg, q1_cl.lightstyles[i]);
    }
    for (int i = 0; i < QW_MAX_CLIENTS; i++) {
        const qw_player_info_t *pi = &qw_cl.players[i];
        if (!pi->name[0]) continue;
        if (msg.cursize > 1000) {
            QW_CL_WriteDemoSynthPacket(&msg);
            SZ_Clear(&msg);
        }
        SZ_WriteByte(&msg, QW_SVC_UPDATEFRAGS);
        SZ_WriteByte(&msg, i);
        SZ_WriteShort(&msg, pi->frags);
        SZ_WriteByte(&msg, QW_SVC_UPDATEPING);
        SZ_WriteByte(&msg, i);
        SZ_WriteShort(&msg, pi->ping);
        SZ_WriteByte(&msg, QW_SVC_UPDATEPL);
        SZ_WriteByte(&msg, i);
        SZ_WriteByte(&msg, pi->pl);
        SZ_WriteByte(&msg, QW_SVC_UPDATEUSERINFO);
        SZ_WriteByte(&msg, i);
        SZ_WriteLong(&msg, pi->userid);
        SZ_WriteString(&msg, pi->userinfo);
    }
    for (int i = 0; i < 16; i++) {
        SZ_WriteByte(&msg, QW_SVC_UPDATESTATLONG);
        SZ_WriteByte(&msg, i);
        SZ_WriteLong(&msg, q1_cl.stats[i]);
    }
    SZ_WriteByte(&msg, QW_SVC_STUFFTEXT);
    SZ_WriteString(&msg, "skins\n");
    if (msg.cursize > 0) {
        QW_CL_WriteDemoSynthPacket(&msg);
    }

    /* 6. dem_set to align incoming/outgoing sequence with live netchan */
    byte setbuf[8];
    WL32(setbuf + 0, (uint32_t)qw_cl.netchan.outgoing_sequence);
    WL32(setbuf + 4, (uint32_t)qw_cl.netchan.incoming_sequence);
    QW_CL_WriteDemoPacket(QW_DEM_SET, setbuf, 8);
    /* Force the server to send a full packetentities baseline into the demo */
    qw_cl.validsequence = 0;

    Com_Printf("Recording QuakeWorld demo to %s\n", path);
}

void QW_CL_StopDemo(void)
{
    if (!qw_cl.demorecording) {
        return;
    }
    /* Write final disconnect marker */
    byte disc[9] = { 0xff, 0xff, 0xff, 0xff, QW_SVC_DISCONNECT };
    QW_CL_WriteDemoPacket(QW_DEM_READ, disc, 5);
    if (qw_cl.demorec_file) {
        FS_CloseFile(qw_cl.demorec_file);
        qw_cl.demorec_file = 0;
    }
    qw_cl.demorecording = false;
    Com_Printf("Completed QuakeWorld demo recording\n");
}

void QW_CL_StopPlayback(void)
{
    if (!qw_cl.demoplayback) {
        return;
    }
    if (qw_cl.timedemo && qw_cl.td_starttime > 0.0) {
        double elapsed = qw_cl.realtime - qw_cl.td_starttime;
        int frames = (int)com_framenum - qw_cl.td_startframe;
        if (elapsed > 0.001 && frames > 0) {
            Com_Printf("QW timedemo: %d frames in %.2f seconds (%.1f fps)\n",
                       frames, elapsed, (double)frames / elapsed);
        }
    }
    if (qw_cl.demoplay_file) {
        FS_CloseFile(qw_cl.demoplay_file);
        qw_cl.demoplay_file = 0;
    }
    qw_cl.demoplayback = false;
    qw_cl.demo_is_mvd = false;
    qw_cl.timedemo = false;
    qw_cl.demo_paused = false;
    qw_cl.demo_have_pending_hdr = false;
    qw_cl.state = QW_CA_DISCONNECTED;
    q1_cls.state = Q1_CA_DISCONNECTED;
    q1_cls.signon = 0;
    q1_cls.demoplayback = false;
    CL_Q1_SyncState(false, false, -1);
}

void QW_CL_PlayDemo(const char *name, bool timedemo)
{
    if (!name || !name[0]) {
        Com_Printf("Usage: playdemo <demoname>\n");
        return;
    }

    QW_CL_Disconnect();

    char candidates[6][MAX_QPATH];
    int ncand = 0;
    Q_strlcpy(candidates[ncand++], name, MAX_QPATH);
    Q_snprintf(candidates[ncand++], MAX_QPATH, "%s.qwd", name);
    Q_snprintf(candidates[ncand++], MAX_QPATH, "%s.mvd", name);
    Q_snprintf(candidates[ncand++], MAX_QPATH, "demos/%s", name);
    Q_snprintf(candidates[ncand++], MAX_QPATH, "demos/%s.qwd", name);
    Q_snprintf(candidates[ncand++], MAX_QPATH, "demos/%s.mvd", name);

    qhandle_t f = 0;
    int64_t fsize = -1;
    const char *opened = NULL;
    for (int i = 0; i < ncand; i++) {
        fsize = FS_OpenFile(candidates[i], &f, FS_MODE_READ);
        if (fsize >= 0 && f) {
            opened = candidates[i];
            break;
        }
    }
    if (!opened || fsize < 5) {
        if (f) FS_CloseFile(f);
        Com_EPrintf("QW playdemo: couldn't open demo '%s'\n", name);
        return;
    }

    bool is_mvd = (strlen(opened) >= 4 && !Q_stricmp(opened + strlen(opened) - 4, ".mvd"));

    Q1_CL_ClearState();
    memset(qw_cl.players, 0, sizeof(qw_cl.players));
    memset(qw_cl.baselines, 0, sizeof(qw_cl.baselines));
    memset(qw_cl.frames, 0, sizeof(qw_cl.frames));
    QW_Pmove_DefaultMovevars(&qw_cl.movevars);
    QW_Netchan_Setup(QW_NS_CLIENT, &qw_cl.netchan, NULL, qw_cl.qport);

    qw_cl.demoplay_file = f;
    qw_cl.demoplayback = true;
    qw_cl.demo_is_mvd = is_mvd;
    qw_cl.timedemo = timedemo;
    qw_cl.demo_paused = false;
    qw_cl.demo_speed = 1.0;
    qw_cl.demo_file_size = fsize;
    qw_cl.demo_file_pos = 0;
    qw_cl.demo_time = 0.0;
    qw_cl.demo_next_time = 0.0;
    qw_cl.demo_have_pending_hdr = false;
    qw_cl.td_startframe = (int)com_framenum;
    qw_cl.td_starttime = qw_cl.realtime;
    qw_cl.state = QW_CA_DEMOSTART;
    q1_cls.state = Q1_CA_CONNECTED;
    q1_cls.demoplayback = true;

    Com_Printf("Playing QuakeWorld %s demo %s (%lld bytes)\n",
               is_mvd ? "MVD" : "QWD", opened, (long long)fsize);
}

bool QW_CL_IsDemoPlayback(void) { return qw_cl.demoplayback; }
bool QW_CL_IsDemoRecording(void) { return qw_cl.demorecording; }

bool QW_CL_GetDemoBarInfo(float *out_progress, bool *out_paused, float *out_speed,
                          double *out_cur_time, double *out_total_time)
{
    if (!qw_cl.demoplayback) {
        return false;
    }
    float prog = (qw_cl.demo_file_size > 0)
                     ? Q_clipf((float)((double)qw_cl.demo_file_pos / (double)qw_cl.demo_file_size), 0.0f, 1.0f)
                     : 0.0f;
    if (out_progress)   *out_progress = prog;
    if (out_paused)     *out_paused = qw_cl.demo_paused;
    if (out_speed)      *out_speed = (float)(qw_cl.demo_speed > 0.0 ? qw_cl.demo_speed : 1.0);
    if (out_cur_time)   *out_cur_time = qw_cl.demo_time;
    if (out_total_time) *out_total_time = 0.0;
    return true;
}

void QW_CL_DemoPauseToggle(void)
{
    if (qw_cl.demoplayback) {
        qw_cl.demo_paused = !qw_cl.demo_paused;
    }
}

void QW_CL_DemoAdjustSpeed(bool faster)
{
    if (!qw_cl.demoplayback) return;
    double spd = (qw_cl.demo_speed > 0.0) ? qw_cl.demo_speed : 1.0;
    spd = faster ? min(spd * 2.0, 8.0) : max(spd * 0.5, 0.25);
    qw_cl.demo_speed = spd;
}

void QW_CL_DemoSetSpeed(double speed)
{
    if (!qw_cl.demoplayback) return;
    qw_cl.demo_speed = Q_clipf((float)speed, 0.05f, 16.0f);
}

double QW_CL_DemoGetSpeed(void)
{
    return (qw_cl.demo_speed > 0.0) ? qw_cl.demo_speed : 1.0;
}

bool QW_CL_DemoIsPaused(void)
{
    return qw_cl.demo_paused;
}

bool QW_CL_DemoSeek(double target_time)
{
    if (!qw_cl.demoplayback || !qw_cl.demoplay_file) {
        Com_Printf("Not playing a demo.\n");
        return false;
    }
    if (target_time < 0.0) target_time = 0.0;

    if (target_time < qw_cl.demo_time || qw_cl.state != QW_CA_ACTIVE) {
        if (FS_Seek(qw_cl.demoplay_file, 0, SEEK_SET) < 0)
            return false;
        CL_EnhancedFX_Clear();
        CL_LiquidSplash_Reset();
        Q1_CL_ClearState();
        memset(qw_cl.players, 0, sizeof(qw_cl.players));
        memset(qw_cl.baselines, 0, sizeof(qw_cl.baselines));
        memset(qw_cl.frames, 0, sizeof(qw_cl.frames));
        memset(qw_cl.explosions, 0, sizeof(qw_cl.explosions));
        QW_Pmove_DefaultMovevars(&qw_cl.movevars);
        QW_Netchan_Setup(QW_NS_CLIENT, &qw_cl.netchan, NULL, qw_cl.qport);
        qw_cl.demo_file_pos = 0;
        qw_cl.demo_time = 0.0;
        qw_cl.demo_next_time = 0.0;
        qw_cl.demo_have_pending_hdr = false;
        qw_cl.validsequence = 0;
        qw_cl.last_synced_seq = 0;
        qw_cl.sim_valid = false;
        qw_cl.state = QW_CA_DEMOSTART;
    }

    qw_cl.demo_time = target_time;
    for (int iter = 0; iter < 1024 && qw_cl.demoplayback; iter++) {
        QW_CL_ReadDemoPackets();
        if (qw_cl.state == QW_CA_ACTIVE && qw_cl.demo_have_pending_hdr &&
            qw_cl.demo_next_time > qw_cl.demo_time) {
            break;
        }
    }

    if (qw_cl.demoplayback) {
        q1_cl.time = qw_cl.demo_time;
        q1_cl.oldtime = qw_cl.demo_time;
        S_StopAllSounds();
        return true;
    }
    return false;
}

bool QW_CL_DemoRewind(double delta_seconds)
{
    if (!qw_cl.demoplayback) {
        Com_Printf("Not playing a demo.\n");
        return false;
    }
    if (delta_seconds <= 0.0) delta_seconds = 5.0;
    double target = qw_cl.demo_time - delta_seconds;
    if (target < 0.0) target = 0.0;
    return QW_CL_DemoSeek(target);
}

void QW_CL_DemoStep(int delta_frames)
{
    if (!qw_cl.demoplayback || !delta_frames) return;
    qw_cl.demo_paused = true;
    double target = qw_cl.demo_time + (double)delta_frames * (1.0 / 77.0);
    if (target < 0.0) target = 0.0;
    QW_CL_DemoSeek(target);
}

void QW_CL_DemoSeekPercent(float percent)
{
    if (!qw_cl.demoplayback || qw_cl.demo_file_size <= 0) return;
    float p = Q_clipf(percent, 0.0f, 99.5f) * 0.01f;
    double prog = (double)qw_cl.demo_file_pos / (double)qw_cl.demo_file_size;
    if (prog > 0.01 && qw_cl.demo_time > 0.05) {
        double est_total = qw_cl.demo_time / prog;
        QW_CL_DemoSeek(est_total * (double)p);
    }
}

static bool QW_CL_DemoReadExact(void *dst, size_t n)
{
    if (!qw_cl.demoplay_file) return false;
    int r = FS_Read(dst, n, qw_cl.demoplay_file);
    if (r != (int)n) {
        return false;
    }
    qw_cl.demo_file_pos += (int64_t)n;
    return true;
}

static void QW_CL_ReadDemoPackets(void)
{
    if (!qw_cl.demoplayback || !qw_cl.demoplay_file) {
        return;
    }
    int safety_iters = 0;
    while (qw_cl.demoplayback && ++safety_iters < 256) {
        if (!qw_cl.demo_have_pending_hdr) {
            if (!qw_cl.demo_is_mvd) {
                byte hdr[5];
                if (!QW_CL_DemoReadExact(hdr, 5)) {
                    QW_CL_StopPlayback();
                    return;
                }
                double t = 0.0;
                int type = 0;
                if (!QW_ParseDemoFrameHeader(hdr, 5, false, &t, &type, NULL, NULL)) {
                    Com_EPrintf("QW playdemo: malformed .qwd frame header\n");
                    QW_CL_StopPlayback();
                    return;
                }
                if (qw_cl.state == QW_CA_DEMOSTART && qw_cl.demo_time == 0.0 && t > 0.0) {
                    qw_cl.demo_time = t;
                }
                qw_cl.demo_next_time = t;
                qw_cl.demo_pending_type = type;
                qw_cl.demo_pending_target = 0;
                qw_cl.demo_have_pending_hdr = true;
            } else {
                byte hdr[6];
                if (!QW_CL_DemoReadExact(hdr, 2)) {
                    QW_CL_StopPlayback();
                    return;
                }
                int low_type = hdr[1] & QW_DEM_TYPE_MASK;
                size_t hdr_len = 2;
                if (low_type == QW_DEM_MULTIPLE) {
                    if (!QW_CL_DemoReadExact(hdr + 2, 4)) {
                        QW_CL_StopPlayback();
                        return;
                    }
                    hdr_len = 6;
                }
                double msec = 0.0;
                int type = 0;
                uint32_t target = 0;
                if (!QW_ParseDemoFrameHeader(hdr, hdr_len, true, &msec, &type, &target, NULL)) {
                    Com_EPrintf("QW playdemo: malformed .mvd frame header\n");
                    QW_CL_StopPlayback();
                    return;
                }
                qw_cl.demo_next_time += msec * 0.001;
                qw_cl.demo_pending_type = type;
                qw_cl.demo_pending_target = target;
                qw_cl.demo_have_pending_hdr = true;
            }
        }

        if (!qw_cl.timedemo && qw_cl.state == QW_CA_ACTIVE && qw_cl.demo_next_time > qw_cl.demo_time) {
            break;
        }

        qw_cl.demo_have_pending_hdr = false;
        int type = qw_cl.demo_pending_type;

        if (type == QW_DEM_CMD) {
            byte cmd_raw[36];
            if (!QW_CL_DemoReadExact(cmd_raw, 36)) {
                QW_CL_StopPlayback();
                return;
            }
            qw_usercmd_t ucmd;
            QW_ReadDemoUsercmd(cmd_raw, &ucmd);
            uint32_t a0 = RL32(cmd_raw + 24);
            uint32_t a1 = RL32(cmd_raw + 28);
            uint32_t a2 = RL32(cmd_raw + 32);
            memcpy(&qw_cl.simangles[0], &a0, 4);
            memcpy(&qw_cl.simangles[1], &a1, 4);
            memcpy(&qw_cl.simangles[2], &a2, 4);
            VectorCopy(qw_cl.simangles, q1_cl.viewangles);
            qw_cl.frames[qw_cl.netchan.outgoing_sequence & QW_UPDATE_MASK].cmd = ucmd;
        } else if (type == QW_DEM_SET) {
            byte sb[8];
            if (!QW_CL_DemoReadExact(sb, 8)) {
                QW_CL_StopPlayback();
                return;
            }
            qw_cl.netchan.outgoing_sequence = (int)RL32(sb + 0);
            qw_cl.netchan.incoming_sequence = (int)RL32(sb + 4);
        } else if (type == QW_DEM_READ ||
                   (qw_cl.demo_is_mvd && (type == QW_DEM_ALL || type == QW_DEM_MULTIPLE ||
                                          type == QW_DEM_SINGLE || type == QW_DEM_STATS))) {
            byte lenb[4];
            if (!QW_CL_DemoReadExact(lenb, 4)) {
                QW_CL_StopPlayback();
                return;
            }
            int32_t plen = (int32_t)RL32(lenb);
            if (plen < 0 || plen > QW_MAX_MSGLEN * 4) {
                Com_EPrintf("QW playdemo: invalid packet length %d\n", plen);
                QW_CL_StopPlayback();
                return;
            }
            static byte pkt[QW_MAX_MSGLEN * 4];
            if (plen > 0 && !QW_CL_DemoReadExact(pkt, (size_t)plen)) {
                QW_CL_StopPlayback();
                return;
            }

            if (qw_cl.demo_is_mvd) {
                int track = (qw_cl.spec_track > 0) ? (qw_cl.spec_track - 1) : 0;
                bool accept = true;
                if (type == QW_DEM_SINGLE || type == QW_DEM_STATS) {
                    accept = ((int)qw_cl.demo_pending_target == track);
                } else if (type == QW_DEM_MULTIPLE) {
                    accept = ((qw_cl.demo_pending_target & (1u << track)) != 0u);
                }
                if (accept && plen > 0) {
                    sizebuf_t msg;
                    SZ_InitRead(&msg, pkt, (size_t)plen);
                    qw_cl.netchan.incoming_sequence++;
                    qw_cl.parsecount = qw_cl.netchan.incoming_sequence;
                    QW_CL_ParseServerMessage(&msg);
                }
            } else {
                if (plen >= 4 && RL32(pkt) == 0xffffffffu) {
                    if (plen >= 5 && pkt[4] == QW_SVC_DISCONNECT) {
                        QW_CL_StopPlayback();
                        return;
                    }
                    continue;
                }
                if (plen >= 8) {
                    sizebuf_t msg;
                    SZ_InitRead(&msg, pkt, (size_t)plen);
                    if (QW_Netchan_Process(&qw_cl.netchan, &msg, qw_cl.realtime)) {
                        qw_cl.parsecount = qw_cl.netchan.incoming_sequence;
                        QW_CL_ParseServerMessage(&msg);
                    }
                }
            }
        } else {
            Com_EPrintf("QW playdemo: unknown demo command %d\n", type);
            QW_CL_StopPlayback();
            return;
        }
    }
}

/* =========================================================================
 * Protocol 28 server message parser
 * ========================================================================= */

static void QW_CL_ParsePlayerinfo(sizebuf_t *msg)
{
    int num = SZ_ReadByte(msg);
    int flags = SZ_ReadWord(msg);
    if (num < 0 || num >= QW_MAX_CLIENTS || flags < 0) {
        return;
    }

    qw_cl_frame_t *frame = &qw_cl.frames[qw_cl.parsecount & QW_UPDATE_MASK];
    qw_player_state_t *ps = &frame->playerstate[num];
    memset(ps, 0, sizeof(*ps));
    ps->messagenum = qw_cl.parsecount;
    ps->state_time = qw_cl.realtime;
    ps->flags = flags;

    for (int i = 0; i < 3; i++) {
        ps->origin[i] = Q1_MSG_ReadCoord(msg, 0u);
    }
    int frame_num = SZ_ReadByte(msg);
    ps->command.msec = 0;

    if (flags & QW_PF_MSEC) {
        int msec = SZ_ReadByte(msg);
        ps->command.msec = (msec >= 0) ? (byte)msec : 0;
    }
    if (flags & QW_PF_COMMAND) {
        static const qw_usercmd_t nullcmd;
        QW_MSG_ReadDeltaUsercmd(msg, &nullcmd, &ps->command);
    }
    for (int i = 0; i < 3; i++) {
        if (flags & (QW_PF_VELOCITY1 << i)) {
            ps->velocity[i] = (float)SZ_ReadShort(msg);
        }
    }

    ps->modelindex = (flags & QW_PF_MODEL) ? SZ_ReadByte(msg) : qw_cl.player_model_idx;
    ps->skinnum    = (flags & QW_PF_SKINNUM) ? SZ_ReadByte(msg) : 0;
    ps->effects    = (flags & QW_PF_EFFECTS) ? SZ_ReadByte(msg) : 0;
    ps->weaponframe = (flags & QW_PF_WEAPONFRAME) ? SZ_ReadByte(msg) : 0;
    VectorCopy(ps->command.angles, ps->viewangles);

    /* Store animation frame in oldbuttons upper byte? Keep dedicated field on entity sync */
    /* Reuse ps->onground for anim frame until prediction sets it */
    ps->onground = frame_num;

    if (num == qw_cl.playernum && !qw_cl.spectator) {
        int wf = ps->weaponframe;
        if (wf != q1_cl.viewmodel_frame) {
            q1_cl.viewmodel_oldframe = q1_cl.viewmodel_frame;
            q1_cl.viewmodel_frame = wf;
            q1_cl.viewmodel_frame_time = q1_cl.time;
            q1_cl.viewmodel_frame_interval = 0.1f;
        }
    }
}

static void QW_CL_ParseDeltaEntity(const qw_entity_state_t *from, qw_entity_state_t *to,
                                   uint32_t bits, sizebuf_t *msg)
{
    *to = *from;
    to->number = (int)(bits & 511u);
    bits &= ~511u;

    if (bits & QW_U_MOREBITS) {
        int more = SZ_ReadByte(msg);
        if (more < 0) return;
        bits |= (uint32_t)(more & 0xff);
    }

    to->flags = (int)bits;
    if (bits & QW_U_MODEL)    to->modelindex = SZ_ReadByte(msg);
    if (bits & QW_U_FRAME)    to->frame = SZ_ReadByte(msg);
    if (bits & QW_U_COLORMAP) to->colormap = SZ_ReadByte(msg);
    if (bits & QW_U_SKIN)     to->skinnum = SZ_ReadByte(msg);
    if (bits & QW_U_EFFECTS)  to->effects = SZ_ReadByte(msg);
    if (bits & QW_U_ORIGIN1)  to->origin[0] = Q1_MSG_ReadCoord(msg, 0u);
    if (bits & QW_U_ANGLE1)   to->angles[0] = Q1_MSG_ReadAngle(msg, 0u);
    if (bits & QW_U_ORIGIN2)  to->origin[1] = Q1_MSG_ReadCoord(msg, 0u);
    if (bits & QW_U_ANGLE2)   to->angles[1] = Q1_MSG_ReadAngle(msg, 0u);
    if (bits & QW_U_ORIGIN3)  to->origin[2] = Q1_MSG_ReadCoord(msg, 0u);
    if (bits & QW_U_ANGLE3)   to->angles[2] = Q1_MSG_ReadAngle(msg, 0u);
}

static void QW_CL_ParsePacketEntities(sizebuf_t *msg, bool delta)
{
    qw_cl_frame_t *frame = &qw_cl.frames[qw_cl.parsecount & QW_UPDATE_MASK];
    frame->invalid = false;
    qw_packet_entities_t *newp = &frame->packet_entities;
    newp->num_entities = 0;

    const qw_packet_entities_t *oldp = NULL;
    int oldmax = 0;

    if (delta) {
        int from = SZ_ReadByte(msg);
        if (from < 0) {
            frame->invalid = true;
            return;
        }
        int delta_seq = (qw_cl.parsecount & ~255) | (from & 255);
        if (delta_seq > qw_cl.parsecount) {
            delta_seq -= 256;
        }
        if (delta_seq < 0 || qw_cl.parsecount - delta_seq >= QW_UPDATE_BACKUP - 1) {
            frame->invalid = true;
        } else {
            qw_cl_frame_t *oldf = &qw_cl.frames[delta_seq & QW_UPDATE_MASK];
            if (oldf->invalid) {
                frame->invalid = true;
            } else {
                oldp = &oldf->packet_entities;
                oldmax = oldp->num_entities;
            }
        }
    }

    int oldindex = 0;
    int newindex = 0;

    for (;;) {
        int word = SZ_ReadWord(msg);
        if (word <= 0) {
            break;
        }
        int newnum = word & 511;
        int oldnum = (oldindex >= oldmax) ? 9999 : oldp->entities[oldindex].number;

        while (newnum > oldnum) {
            if (newindex < QW_MAX_PACKET_ENTITIES) {
                newp->entities[newindex++] = oldp->entities[oldindex];
            }
            oldindex++;
            oldnum = (oldindex >= oldmax) ? 9999 : oldp->entities[oldindex].number;
        }

        if (word & QW_U_REMOVE) {
            if (newnum == oldnum) {
                oldindex++;
            }
            continue;
        }

        qw_entity_state_t tmp;
        if (newnum == oldnum) {
            QW_CL_ParseDeltaEntity(&oldp->entities[oldindex], &tmp, (uint32_t)word, msg);
            oldindex++;
        } else {
            QW_CL_ParseDeltaEntity(&qw_cl.baselines[newnum], &tmp, (uint32_t)word, msg);
        }
        if (newindex < QW_MAX_PACKET_ENTITIES) {
            newp->entities[newindex++] = tmp;
        }
    }

    while (oldindex < oldmax) {
        if (newindex < QW_MAX_PACKET_ENTITIES) {
            newp->entities[newindex++] = oldp->entities[oldindex];
        }
        oldindex++;
    }

    newp->num_entities = newindex;
    if (!frame->invalid) {
        qw_cl.validsequence = qw_cl.parsecount;
        if (qw_cl.demoplayback && qw_cl.state < QW_CA_ACTIVE && q1_cl.worldmodel) {
            qw_cl.state = QW_CA_ACTIVE;
            q1_cls.state = Q1_CA_CONNECTED;
            q1_cls.signon = Q1_SIGNONS;
            CL_Q1_SyncState(true, true, qw_cl.playernum);
            Con_Close(true);
            Q1_Menu_Close();
        }
    }
}

static void QW_CL_ParseNails(sizebuf_t *msg)
{
    int count = SZ_ReadByte(msg);
    if (count < 0) return;
    qw_cl.num_nails = 0;
    for (int i = 0; i < count; i++) {
        byte bits[6];
        for (int j = 0; j < 6; j++) {
            int b = SZ_ReadByte(msg);
            if (b < 0) return;
            bits[j] = (byte)b;
        }
        if (qw_cl.num_nails < QW_MAX_CLIENT_NAILS) {
            int x   = (int)bits[0] | (((int)(bits[1] & 0x0f)) << 8);
            int y   = ((int)(bits[1] >> 4)) | (((int)bits[2]) << 4);
            int z   = (int)bits[3] | (((int)(bits[4] & 0x0f)) << 8);
            int p   = (int)(bits[4] >> 4);
            int yaw = (int)bits[5];
            qw_nail_t *n = &qw_cl.nails[qw_cl.num_nails++];
            n->origin[0] = (float)(x * 2 - 4096);
            n->origin[1] = (float)(y * 2 - 4096);
            n->origin[2] = (float)(z * 2 - 4096);
            n->angles[0] = (float)p * (360.0f / 16.0f);
            n->angles[1] = (float)yaw * (360.0f / 256.0f);
            n->angles[2] = 0.0f;
        }
    }
}

static void QW_CL_SpawnExplosion(const vec3_t pos)
{
    for (int i = 0; i < QW_MAX_EXPLOSIONS; i++) {
        if (qw_cl.explosions[i].modelindex == 0 ||
            qw_cl.time - qw_cl.explosions[i].start_time > 0.6) {
            VectorCopy(pos, qw_cl.explosions[i].origin);
            qw_cl.explosions[i].start_time = qw_cl.time;
            qw_cl.explosions[i].modelindex = qw_cl.explod_model_idx;
            return;
        }
    }
}

static void QW_CL_ParseTempEntity(sizebuf_t *msg)
{
    int type = SZ_ReadByte(msg);
    if (type < 0) return;

    const bool efx_on = R_EnhancedFX_IsEnabled();
    vec3_t pos;
    switch (type) {
    case QW_TE_WIZSPIKE:
        pos[0] = Q1_MSG_ReadCoord(msg, 0u);
        pos[1] = Q1_MSG_ReadCoord(msg, 0u);
        pos[2] = Q1_MSG_ReadCoord(msg, 0u);
        if (efx_on)
            CL_EnhancedFX_SpawnImpact(pos, NULL, CL_FX_IMPACT_SPARKS, CL_FX_PACK_RGB(115, 235, 72), 28, 0);
        else
            Q1_CL_RunParticleEffect(pos, vec3_origin, 20, 30);
        if (q1_cl.sfx_wizhit) S_StartSound(pos, 0, 0, q1_cl.sfx_wizhit, 1.0f, 1.0f, 0.0f);
        break;

    case QW_TE_KNIGHTSPIKE:
        pos[0] = Q1_MSG_ReadCoord(msg, 0u);
        pos[1] = Q1_MSG_ReadCoord(msg, 0u);
        pos[2] = Q1_MSG_ReadCoord(msg, 0u);
        if (efx_on)
            CL_EnhancedFX_SpawnImpact(pos, NULL, CL_FX_IMPACT_BLASTER, CL_FX_PACK_RGB(255, 165, 45), 24, 0);
        else
            Q1_CL_RunParticleEffect(pos, vec3_origin, 226, 20);
        if (q1_cl.sfx_knighthit) S_StartSound(pos, 0, 0, q1_cl.sfx_knighthit, 1.0f, 1.0f, 0.0f);
        break;

    case QW_TE_SPIKE:
    case QW_TE_SUPERSPIKE:
        pos[0] = Q1_MSG_ReadCoord(msg, 0u);
        pos[1] = Q1_MSG_ReadCoord(msg, 0u);
        pos[2] = Q1_MSG_ReadCoord(msg, 0u);
        if (efx_on) {
            CL_EnhancedFX_SpawnImpact(pos, NULL, CL_FX_IMPACT_SPARKS, 0, (type == QW_TE_SUPERSPIKE) ? 20 : 10, 0);
            CL_EnhancedFX_StampImpactDecal(pos, NULL, R_IMPACT_DECAL_BULLET, NULL);
        } else {
            Q1_CL_RunParticleEffect(pos, vec3_origin, 0, (type == QW_TE_SUPERSPIKE) ? 20 : 10);
        }
        if (q1_cl.sfx_tink1) {
            qhandle_t sfx = (rand() % 5) ? q1_cl.sfx_tink1 : q1_cl.sfx_ric1;
            if (sfx) S_StartSound(pos, 0, 0, sfx, 1.0f, 1.0f, 0.0f);
        }
        break;

    case QW_TE_GUNSHOT: {
        /* QW difference: count byte precedes coordinates! */
        int cnt = SZ_ReadByte(msg);
        pos[0] = Q1_MSG_ReadCoord(msg, 0u);
        pos[1] = Q1_MSG_ReadCoord(msg, 0u);
        pos[2] = Q1_MSG_ReadCoord(msg, 0u);
        if (cnt > 0) {
            if (efx_on) {
                CL_EnhancedFX_SpawnImpact(pos, NULL, CL_FX_IMPACT_GUNSHOT, 0, 20 * min(cnt, 16), 0);
                CL_EnhancedFX_StampImpactDecal(pos, NULL, R_IMPACT_DECAL_BULLET, NULL);
            } else {
                Q1_CL_RunParticleEffect(pos, vec3_origin, 0, 20 * min(cnt, 16));
            }
        }
        break;
    }

    case QW_TE_BLOOD: {
        int cnt = SZ_ReadByte(msg);
        pos[0] = Q1_MSG_ReadCoord(msg, 0u);
        pos[1] = Q1_MSG_ReadCoord(msg, 0u);
        pos[2] = Q1_MSG_ReadCoord(msg, 0u);
        if (cnt > 0) {
            if (efx_on) {
                CL_EnhancedFX_SpawnImpact(pos, NULL, CL_FX_IMPACT_BLOOD, 73, 20 * min(cnt, 16), 0);
            } else {
                Q1_CL_RunParticleEffect(pos, vec3_origin, 73, 20 * min(cnt, 16));
            }
        }
        break;
    }

    case QW_TE_LIGHTNINGBLOOD:
        pos[0] = Q1_MSG_ReadCoord(msg, 0u);
        pos[1] = Q1_MSG_ReadCoord(msg, 0u);
        pos[2] = Q1_MSG_ReadCoord(msg, 0u);
        if (efx_on) {
            /* Preserve QuakeWorld's signature electric yellow-cyan Shaft blood fusion */
            CL_EnhancedFX_SpawnImpact(pos, NULL, CL_FX_IMPACT_SPARKS, CL_FX_PACK_RGB(255, 225, 110), 26, 2);
            CL_EnhancedFX_SpawnImpact(pos, NULL, CL_FX_IMPACT_BLOOD, 73, 30, 0);
        } else {
            Q1_CL_RunParticleEffect(pos, vec3_origin, 225, 50);
        }
        break;

    case QW_TE_EXPLOSION: {
        pos[0] = Q1_MSG_ReadCoord(msg, 0u);
        pos[1] = Q1_MSG_ReadCoord(msg, 0u);
        pos[2] = Q1_MSG_ReadCoord(msg, 0u);
        if (efx_on) {
            static const float eglow[3] = { 1.0f, 0.45f, 0.12f };
            CL_EnhancedFX_SpawnExplosion(pos, CL_FX_EXPLO_ROCKET, 1.0f, NULL);
            CL_EnhancedFX_StampExplosionDecal(pos, R_IMPACT_DECAL_EXPLOSION, eglow);
        } else {
            Q1_CL_ParticleExplosion(pos);
        }
        q1_dlight_t *dl = Q1_CL_AllocDlight(0);
        if (dl) {
            Q1_CL_NudgeExplosionOrigin(q1_cl.worldmodel, pos, dl->origin);
            dl->radius = 350.0f;
            dl->die = q1_cl.time + 0.5;
            dl->decay = 300.0f;
            VectorSet(dl->color, 1.0f, 0.7f, 0.35f);
        }
        IN_Gamepad_HapticExplosion(Distance(pos, q1_cl.refdef_vieworg), 700.0f, 0.95f);
        if (q1_cl.sfx_r_exp3) {
            S_StartSound(pos, 0, 0, q1_cl.sfx_r_exp3, 1.0f, 1.0f, 0.0f);
        }
        if (!efx_on) {
            QW_CL_SpawnExplosion(pos);
        }
        break;
    }

    case QW_TE_TAREXPLOSION:
        pos[0] = Q1_MSG_ReadCoord(msg, 0u);
        pos[1] = Q1_MSG_ReadCoord(msg, 0u);
        pos[2] = Q1_MSG_ReadCoord(msg, 0u);
        if (efx_on) {
            static const float tar_rgb[3] = { 0.65f, 0.22f, 0.95f };
            CL_EnhancedFX_SpawnExplosion(pos, CL_FX_EXPLO_CUSTOM_RGB, 1.0f, tar_rgb);
        } else {
            Q1_CL_BlobExplosion(pos);
        }
        if (q1_cl.sfx_r_exp3) {
            S_StartSound(pos, 0, 0, q1_cl.sfx_r_exp3, 1.0f, 1.0f, 0.0f);
        }
        break;

    case QW_TE_LIGHTNING1:
        Q1_CL_ParseBeam(0, msg);
        break;
    case QW_TE_LIGHTNING2:
        Q1_CL_ParseBeam(1, msg);
        break;
    case QW_TE_LIGHTNING3:
        Q1_CL_ParseBeam(2, msg);
        break;

    case QW_TE_LAVASPLASH:
        pos[0] = Q1_MSG_ReadCoord(msg, 0u);
        pos[1] = Q1_MSG_ReadCoord(msg, 0u);
        pos[2] = Q1_MSG_ReadCoord(msg, 0u);
        if (efx_on)
            CL_EnhancedFX_SpawnSpecial(pos, vec3_origin, CL_FX_SPECIAL_LAVASPLASH, 0, 64, 1.0f, 0.0f);
        else
            Q1_CL_LavaSplash(pos);
        break;

    case QW_TE_TELEPORT:
        pos[0] = Q1_MSG_ReadCoord(msg, 0u);
        pos[1] = Q1_MSG_ReadCoord(msg, 0u);
        pos[2] = Q1_MSG_ReadCoord(msg, 0u);
        if (efx_on)
            CL_EnhancedFX_SpawnTeleporter(pos, CL_FX_TELEPORT_PLAYER);
        else
            Q1_CL_TeleportSplash(pos);
        break;

    default:
        break;
    }
}

static void QW_CL_ParseStartSound(sizebuf_t *msg)
{
    int channel = SZ_ReadWord(msg);
    if (channel < 0) return;

    int vol = (channel & QW_SND_VOLUME) ? SZ_ReadByte(msg) : QW_DEFAULT_SOUND_VOL;
    float atten = (channel & QW_SND_ATTENUATION) ? ((float)SZ_ReadByte(msg) / 64.0f) : QW_DEFAULT_SOUND_ATTEN;
    int sound_num = SZ_ReadByte(msg);

    vec3_t pos;
    pos[0] = Q1_MSG_ReadCoord(msg, 0u);
    pos[1] = Q1_MSG_ReadCoord(msg, 0u);
    pos[2] = Q1_MSG_ReadCoord(msg, 0u);

    int ent = (channel >> 3) & 1023;
    int ch = channel & 7;
    if (sound_num > 0 && sound_num < QW_MAX_SOUNDS) {
        if (ent >= 1 && ent <= Q1_MAX_PLAYER_WEAPON_SLOTS &&
            q1_cl.sound_names[sound_num][0]) {
            pickup_visibility_family_t sfx_fam =
                PickupVisibilityClassifyQ1Sound(q1_cl.sound_names[sound_num]);
            if (sfx_fam != PICKUP_VISIBILITY_FAMILY_NONE) {
                q1_cl.player_weapon_family[ent - 1] = (uint8_t)sfx_fam;
            }
        }
        if (q1_cl.sound_precache[sound_num]) {
            S_StartSound(pos, ent, ch, q1_cl.sound_precache[sound_num],
                         Q_clipf((float)vol / 255.0f, 0.0f, 1.0f), atten, 0.0f);
        }
    }
}

static void QW_CL_ParsePlayerUserinfo(int slot, const char *info)
{
    if (slot < 0 || slot >= QW_MAX_CLIENTS) return;
    qw_player_info_t *pi = &qw_cl.players[slot];
    Q_strlcpy(pi->userinfo, info ? info : "", sizeof(pi->userinfo));
    Q_strlcpy(pi->name, QW_Info_ValueForKey(pi->userinfo, "name"), sizeof(pi->name));
    Q_strlcpy(pi->team, QW_Info_ValueForKey(pi->userinfo, "team"), sizeof(pi->team));
    Q_strlcpy(pi->skin, QW_Info_ValueForKey(pi->userinfo, "skin"), sizeof(pi->skin));
    pi->topcolor    = Q_clip(atoi(QW_Info_ValueForKey(pi->userinfo, "topcolor")), 0, 13);
    pi->bottomcolor = Q_clip(atoi(QW_Info_ValueForKey(pi->userinfo, "bottomcolor")), 0, 13);
    const char *sp  = QW_Info_ValueForKey(pi->userinfo, "*spectator");
    pi->spectator   = (sp[0] && atoi(sp) != 0);
    pi->translated_skin = 0;

    /* Mirror first 16 players into q1_cl.scores for shared Q1 fallback code */
    if (slot < Q1_MAX_SCOREBOARD) {
        Q_strlcpy(q1_cl.scores[slot].name, pi->name, sizeof(q1_cl.scores[slot].name));
        q1_cl.scores[slot].colors = (pi->topcolor << 4) | (pi->bottomcolor & 15);
        Q1_CL_InvalidatePlayerSkin(slot);
    }
}

static void QW_CL_ParseDownload(sizebuf_t *msg)
{
    int size = SZ_ReadShort(msg);
    int percent = SZ_ReadByte(msg);
    if (size < 0) {
        Com_Printf("QW download: server denied or file missing (%s)\n", qw_cl.download_name);
        if (qw_cl.download_file) {
            FS_CloseFile(qw_cl.download_file);
            qw_cl.download_file = 0;
        }
        qw_cl.download_name[0] = '\0';
        return;
    }

    if (size > 0 && (uint32_t)size <= SZ_Remaining(msg)) {
        const void *chunk = SZ_ReadData(msg, (size_t)size);
        if (!qw_cl.download_file && qw_cl.download_name[0] &&
            QW_ValidateDownloadPath(qw_cl.download_name)) {
            Q_strlcpy(qw_cl.download_temp, qw_cl.download_name, sizeof(qw_cl.download_temp));
            (void)FS_OpenFile(qw_cl.download_temp, &qw_cl.download_file, FS_MODE_WRITE);
        }
        if (qw_cl.download_file && chunk) {
            FS_Write(chunk, (size_t)size, qw_cl.download_file);
        }
    }

    qw_cl.download_percent = percent;
    if (percent >= 100) {
        if (qw_cl.download_file) {
            FS_CloseFile(qw_cl.download_file);
            qw_cl.download_file = 0;
        }
        Com_Printf("QW download complete: %s\n", qw_cl.download_name);
        qw_cl.download_name[0] = '\0';
    } else if (!qw_cl.demoplayback) {
        SZ_WriteByte(&qw_cl.netchan.message, QW_CLC_STRINGCMD);
        SZ_WriteString(&qw_cl.netchan.message, "nextdl");
    }
}

static void QW_CL_ParseServerData(sizebuf_t *msg)
{
    int proto = 0;
    uint32_t fte1 = 0, fte2 = 0, mvd1 = 0;
    if (!QW_ParseServerDataProtocol(msg, &proto, &fte1, &fte2, &mvd1) ||
        proto != QW_PROTOCOL_VERSION) {
        Com_EPrintf("QW_CL: unsupported server protocol %d (expected %d)\n",
                    proto, QW_PROTOCOL_VERSION);
        QW_CL_Disconnect();
        return;
    }

    Q1_CL_ClearState();
    memset(qw_cl.players, 0, sizeof(qw_cl.players));
    memset(qw_cl.baselines, 0, sizeof(qw_cl.baselines));
    memset(qw_cl.frames, 0, sizeof(qw_cl.frames));
    memset(qw_cl.explosions, 0, sizeof(qw_cl.explosions));
    qw_cl.fte1_extensions = fte1;
    qw_cl.fte2_extensions = fte2;
    qw_cl.mvd1_extensions = mvd1;
    qw_cl.num_saved_statics = 0;
    qw_cl.num_nails = 0;
    qw_cl.validsequence = 0;
    qw_cl.last_synced_seq = 0;
    qw_cl.snap_time = 0.0;
    qw_cl.prev_snap_time = 0.0;
    qw_cl.sim_valid = false;
    qw_cl.entgravity = 1.0f;
    qw_cl.maxspeed = 320.0f;

    qw_cl.servercount = SZ_ReadLong(msg);
    Q1_MSG_ReadString(msg, qw_cl.gamedir, sizeof(qw_cl.gamedir));

    int pnum = SZ_ReadByte(msg);
    qw_cl.spectator = (pnum & 128) != 0;
    qw_cl.playernum = pnum & 127;
    if (qw_cl.playernum >= QW_MAX_CLIENTS) {
        qw_cl.playernum = 0;
    }
    qw_cl.spec_track = 0;

    Q1_MSG_ReadString(msg, q1_cl.levelname, sizeof(q1_cl.levelname));
    q1_cl.protocol = QW_PROTOCOL_VERSION;
    q1_cl.maxclients = QW_MAX_CLIENTS;
    q1_cl.gametype = Q1_GAME_DEATHMATCH;
    q1_cl.viewentity = qw_cl.playernum + 1;
    q1_cl.viewheight = Q1_DEFAULT_VIEWHEIGHT;
    Q1_CL_ClearSimpleIconCache();
    for (int i = 0; i < Q1_MAX_PLAYER_WEAPON_SLOTS; i++) {
        q1_cl.player_weapon_family[i] = (uint8_t)PICKUP_VISIBILITY_FAMILY_WEAPON_SHOTGUN;
    }

    qw_cl.movevars.gravity           = Q1_MSG_ReadFloat(msg);
    qw_cl.movevars.stopspeed         = Q1_MSG_ReadFloat(msg);
    qw_cl.movevars.maxspeed          = Q1_MSG_ReadFloat(msg);
    qw_cl.movevars.spectatormaxspeed = Q1_MSG_ReadFloat(msg);
    qw_cl.movevars.accelerate        = Q1_MSG_ReadFloat(msg);
    qw_cl.movevars.airaccelerate     = Q1_MSG_ReadFloat(msg);
    qw_cl.movevars.wateraccelerate   = Q1_MSG_ReadFloat(msg);
    qw_cl.movevars.friction          = Q1_MSG_ReadFloat(msg);
    qw_cl.movevars.waterfriction     = Q1_MSG_ReadFloat(msg);
    qw_cl.movevars.entgravity        = Q1_MSG_ReadFloat(msg);
    qw_cl.maxspeed = qw_cl.movevars.maxspeed;
    qw_cl.entgravity = qw_cl.movevars.entgravity;

    qw_cl.state = QW_CA_ONSERVER;
    q1_cls.state = Q1_CA_CONNECTED;
    q1_cls.signon = 1;

    Com_Printf("QuakeWorld map: %s (gamedir=%s, slot=%d%s)\n",
               q1_cl.levelname, qw_cl.gamedir, qw_cl.playernum,
               qw_cl.spectator ? ", spectator" : "");

    if (!qw_cl.demoplayback) {
        SZ_WriteByte(&qw_cl.netchan.message, QW_CLC_STRINGCMD);
        SZ_WriteString(&qw_cl.netchan.message, va("soundlist %d 0", qw_cl.servercount));
    }
}

static void QW_CL_ParseSoundlist(sizebuf_t *msg)
{
    int start = SZ_ReadByte(msg);
    if (start < 0) return;
    int idx = start + 1;
    char s[MAX_QPATH];
    for (;;) {
        Q1_MSG_ReadString(msg, s, sizeof(s));
        if (!s[0]) break;
        if (idx < QW_MAX_SOUNDS) {
            Q_strlcpy(q1_cl.sound_names[idx], s, sizeof(q1_cl.sound_names[idx]));
            idx++;
        }
    }
    int next = SZ_ReadByte(msg);
    if (qw_cl.demoplayback) {
        return;
    }
    SZ_WriteByte(&qw_cl.netchan.message, QW_CLC_STRINGCMD);
    if (next > 0) {
        SZ_WriteString(&qw_cl.netchan.message, va("soundlist %d %d", qw_cl.servercount, next));
    } else {
        SZ_WriteString(&qw_cl.netchan.message, va("modellist %d 0", qw_cl.servercount));
    }
}

static void QW_CL_ParseModellist(sizebuf_t *msg)
{
    int start = SZ_ReadByte(msg);
    if (start < 0) return;
    int idx = start + 1;
    char s[MAX_QPATH];
    for (;;) {
        Q1_MSG_ReadString(msg, s, sizeof(s));
        if (!s[0]) break;
        if (idx < QW_MAX_MODELS) {
            Q_strlcpy(q1_cl.model_names[idx], s, sizeof(q1_cl.model_names[idx]));
            if (!Q_stricmp(s, "progs/player.mdl"))  qw_cl.player_model_idx = idx;
            if (!Q_stricmp(s, "progs/spike.mdl"))   qw_cl.spike_model_idx = idx;
            if (!Q_stricmp(s, "progs/s_explod.spr")) qw_cl.explod_model_idx = idx;
            idx++;
        }
    }
    int next = SZ_ReadByte(msg);
    if (next > 0) {
        if (!qw_cl.demoplayback) {
            SZ_WriteByte(&qw_cl.netchan.message, QW_CLC_STRINGCMD);
            SZ_WriteString(&qw_cl.netchan.message, va("modellist %d %d", qw_cl.servercount, next));
        }
        return;
    }

    /* All sounds & models received: load world BSP + models + sounds */
    Q1_CL_ReloadMapMedia();

    /* Load optional locs/<map>.loc for QuakeWorld callouts */
    LOC_FreeLocations();
    if (q1_cl.model_names[1][0]) {
        char mapbase[MAX_QPATH];
        const char *mpath = q1_cl.model_names[1];
        const char *slash = strrchr(mpath, '/');
        Q_strlcpy(mapbase, slash ? slash + 1 : mpath, sizeof(mapbase));
        char *dot = strrchr(mapbase, '.');
        if (dot) *dot = '\0';
        LOC_LoadLocationsForMap(mapbase);
    }

    /* Ensure explosion sprite & spike model are registered if present */
    if (!qw_cl.explod_model_idx) {
        for (int i = 2; i < QW_MAX_MODELS && q1_cl.model_names[i][0]; i++) {
            if (!Q_stricmp(q1_cl.model_names[i], "progs/s_explod.spr")) {
                qw_cl.explod_model_idx = i;
                break;
            }
        }
    }
    if (!qw_cl.player_model_idx) {
        for (int i = 2; i < QW_MAX_MODELS && q1_cl.model_names[i][0]; i++) {
            if (!Q_stricmp(q1_cl.model_names[i], "progs/player.mdl")) {
                qw_cl.player_model_idx = i;
                break;
            }
        }
    }

    if (qw_cl.demoplayback) {
        qw_cl.state = QW_CA_ACTIVE;
        q1_cls.signon = Q1_SIGNONS;
        q1_cl.mapname_banner_time = 2.5;
        return;
    }

    uint32_t c2 = (q1_cl.worldmodel && q1_cl.worldmodel->q1_data)
                      ? q1_cl.worldmodel->q1_data->qw_checksum2
                      : 0u;
    uint32_t pmodel_crc = QW_ComputeVFSFileChecksum("progs/player.mdl");
    uint32_t emodel_crc = QW_ComputeVFSFileChecksum("progs/eyes.mdl");

    SZ_WriteByte(&qw_cl.netchan.message, QW_CLC_STRINGCMD);
    SZ_WriteString(&qw_cl.netchan.message, va("setinfo pmodel %u", pmodel_crc));
    SZ_WriteByte(&qw_cl.netchan.message, QW_CLC_STRINGCMD);
    SZ_WriteString(&qw_cl.netchan.message, va("setinfo emodel %u", emodel_crc));
    SZ_WriteByte(&qw_cl.netchan.message, QW_CLC_STRINGCMD);
    SZ_WriteString(&qw_cl.netchan.message, va("prespawn %d 0 %d", qw_cl.servercount, (int)c2));
}

static void QW_CL_ParseServerMessage(sizebuf_t *msg)
{
    q1_cl.last_received_message = qw_cl.realtime;

    while (SZ_Remaining(msg) > 0) {
        int cmd = SZ_ReadByte(msg);
        if (cmd < 0) {
            break;
        }
        switch (cmd) {
        case QW_SVC_NOP:
            break;

        case QW_SVC_DISCONNECT:
            if (qw_cl.demoplayback) {
                QW_CL_StopPlayback();
            } else {
                Com_Printf("Server disconnected\n");
                QW_CL_Disconnect();
            }
            return;

        case QW_SVC_PRINT: {
            int level = SZ_ReadByte(msg);
            char text[1024];
            Q1_MSG_ReadString(msg, text, sizeof(text));
            if (level == QW_PRINT_CHAT) {
                Com_Printf("%s", text);
                qhandle_t talk = S_RegisterSound("misc/talk.wav");
                if (talk) S_StartLocalSoundOnce("misc/talk.wav");
            } else {
                Com_Printf("%s", text);
            }
            Cmd_ExecTrigger(text);
            break;
        }

        case QW_SVC_CENTERPRINT: {
            char text[2048];
            Q1_MSG_ReadString(msg, text, sizeof(text));
            Q1_CL_CenterPrint(text);
            break;
        }

        case QW_SVC_STUFFTEXT: {
            char text[1024];
            Q1_MSG_ReadString(msg, text, sizeof(text));
            /* Silently ignore QW extension comment-prefixed lines (e.g. //paknames, //paks) */
            if (text[0] == '/' && text[1] == '/') {
                break;
            }
            if (!qw_cl.demoplayback || !Q_strncasecmp(text, "fullserverinfo", 14) ||
                !Q_strncasecmp(text, "skins", 5)) {
                Q1_CL_AddStuffText(text);
            }
            break;
        }

        case QW_SVC_DAMAGE: {
            int armor = SZ_ReadByte(msg);
            int blood = SZ_ReadByte(msg);
            vec3_t from;
            from[0] = Q1_MSG_ReadCoord(msg, 0u);
            from[1] = Q1_MSG_ReadCoord(msg, 0u);
            from[2] = Q1_MSG_ReadCoord(msg, 0u);
            Q1_CL_ParseDamage(armor, blood, from);
            break;
        }

        case QW_SVC_SERVERDATA:
            QW_CL_ParseServerData(msg);
            break;

        case QW_SVC_SETANGLE: {
            vec3_t ang;
            ang[0] = Q1_MSG_ReadAngle(msg, 0u);
            ang[1] = Q1_MSG_ReadAngle(msg, 0u);
            ang[2] = Q1_MSG_ReadAngle(msg, 0u);
            VectorCopy(ang, q1_cl.viewangles);
            VectorCopy(ang, qw_cl.simangles);
            CL_Q1_SetViewAngles(q1_cl.viewangles);
            break;
        }

        case QW_SVC_LIGHTSTYLE: {
            int idx = SZ_ReadByte(msg);
            char ls[64];
            Q1_MSG_ReadString(msg, ls, sizeof(ls));
            if (idx >= 0 && idx < Q1_MAX_LIGHTSTYLES) {
                Q_strlcpy(q1_cl.lightstyles[idx], ls, sizeof(q1_cl.lightstyles[idx]));
            }
            break;
        }

        case QW_SVC_SOUND:
            QW_CL_ParseStartSound(msg);
            break;

        case QW_SVC_STOPSOUND:
            (void)SZ_ReadWord(msg);
            break;

        case QW_SVC_UPDATEFRAGS: {
            int slot = SZ_ReadByte(msg);
            int frags = SZ_ReadShort(msg);
            if (slot >= 0 && slot < QW_MAX_CLIENTS) {
                qw_cl.players[slot].frags = frags;
                if (slot < Q1_MAX_SCOREBOARD) {
                    q1_cl.scores[slot].frags = frags;
                }
            }
            break;
        }

        case QW_SVC_UPDATEPING: {
            int slot = SZ_ReadByte(msg);
            int ping = SZ_ReadShort(msg);
            if (slot >= 0 && slot < QW_MAX_CLIENTS) {
                qw_cl.players[slot].ping = ping;
            }
            break;
        }

        case QW_SVC_UPDATEPL: {
            int slot = SZ_ReadByte(msg);
            int pl = SZ_ReadByte(msg);
            if (slot >= 0 && slot < QW_MAX_CLIENTS) {
                qw_cl.players[slot].pl = pl;
            }
            break;
        }

        case QW_SVC_UPDATEENTERTIME: {
            int slot = SZ_ReadByte(msg);
            float age = Q1_MSG_ReadFloat(msg);
            if (slot >= 0 && slot < QW_MAX_CLIENTS) {
                qw_cl.players[slot].entertime = qw_cl.realtime - (double)age;
            }
            break;
        }

        case QW_SVC_SPAWNSTATIC: {
            q1_cl_entity_t *se = Q1_CL_AllocStaticEntity();
            int m  = SZ_ReadByte(msg);
            int fr = SZ_ReadByte(msg);
            int cm = SZ_ReadByte(msg);
            int sk = SZ_ReadByte(msg);
            vec3_t org, ang;
            for (int i = 0; i < 3; i++) {
                org[i] = Q1_MSG_ReadCoord(msg, 0u);
                ang[i] = Q1_MSG_ReadAngle(msg, 0u);
            }
            if (se) {
                se->modelindex = m;
                se->frame = se->oldframe = fr;
                se->colormap = cm;
                se->skinnum = sk;
                VectorCopy(org, se->origin);
                VectorCopy(ang, se->angles);
                se->num_clusters = -1;
            }
            if (qw_cl.num_saved_statics < (int)q_countof(qw_cl.saved_statics)) {
                qw_saved_static_t *ss = &qw_cl.saved_statics[qw_cl.num_saved_statics++];
                ss->modelindex = m;
                ss->frame = fr;
                ss->colormap = cm;
                ss->skinnum = sk;
                VectorCopy(org, ss->origin);
                VectorCopy(ang, ss->angles);
            }
            break;
        }

        case QW_SVC_SPAWNBASELINE: {
            int ent = SZ_ReadWord(msg);
            int m   = SZ_ReadByte(msg);
            int fr  = SZ_ReadByte(msg);
            int cm  = SZ_ReadByte(msg);
            int sk  = SZ_ReadByte(msg);
            vec3_t org, ang;
            for (int i = 0; i < 3; i++) {
                org[i] = Q1_MSG_ReadCoord(msg, 0u);
                ang[i] = Q1_MSG_ReadAngle(msg, 0u);
            }
            if (ent > 0 && ent < QW_MAX_WIRE_EDICTS) {
                qw_entity_state_t *b = &qw_cl.baselines[ent];
                memset(b, 0, sizeof(*b));
                b->number = ent;
                b->modelindex = m;
                b->frame = fr;
                b->colormap = cm;
                b->skinnum = sk;
                VectorCopy(org, b->origin);
                VectorCopy(ang, b->angles);
            }
            break;
        }

        case QW_SVC_TEMP_ENTITY:
            QW_CL_ParseTempEntity(msg);
            break;

        case QW_SVC_SETPAUSE:
            q1_cl.paused = (SZ_ReadByte(msg) != 0);
            break;

        case QW_SVC_KILLEDMONSTER:
            q1_cl.stats[Q1_STAT_MONSTERS]++;
            break;

        case QW_SVC_FOUNDSECRET:
            q1_cl.stats[Q1_STAT_SECRETS]++;
            break;

        case QW_SVC_SPAWNSTATICSOUND: {
            vec3_t org;
            org[0] = Q1_MSG_ReadCoord(msg, 0u);
            org[1] = Q1_MSG_ReadCoord(msg, 0u);
            org[2] = Q1_MSG_ReadCoord(msg, 0u);
            int snum = SZ_ReadByte(msg);
            int vol = SZ_ReadByte(msg);
            int att = SZ_ReadByte(msg);
            q1_static_sound_t *ss = Q1_CL_AllocStaticSound();
            if (ss && snum > 0 && snum < QW_MAX_SOUNDS) {
                VectorCopy(org, ss->origin);
                ss->sfx = q1_cl.sound_precache[snum];
                ss->vol = (float)vol / 255.0f;
                ss->atten = (float)att / 64.0f;
            }
            break;
        }

        case QW_SVC_INTERMISSION:
            q1_cl.intermission = 1;
            q1_cl.completed_time = q1_cl.time;
            for (int i = 0; i < 3; i++) {
                qw_cl.simorg[i] = Q1_MSG_ReadCoord(msg, 0u);
            }
            for (int i = 0; i < 3; i++) {
                qw_cl.simangles[i] = Q1_MSG_ReadAngle(msg, 0u);
            }
            VectorCopy(qw_cl.simangles, q1_cl.viewangles);
            break;

        case QW_SVC_FINALE: {
            q1_cl.intermission = 2;
            q1_cl.completed_time = q1_cl.time;
            char text[2048];
            Q1_MSG_ReadString(msg, text, sizeof(text));
            Q1_CL_CenterPrint(text);
            break;
        }

        case QW_SVC_CDTRACK:
            q1_cl.cdtrack = SZ_ReadByte(msg);
            Q1_CL_PlayCDTrack(q1_cl.cdtrack, true);
            break;

        case QW_SVC_SELLSCREEN:
            break;

        case QW_SVC_SMALLKICK:
            q1_cl.punchangle[0] = -2.0f;
            break;

        case QW_SVC_BIGKICK:
            q1_cl.punchangle[0] = -4.0f;
            break;

        case QW_SVC_MUZZLEFLASH: {
            int ent = SZ_ReadWord(msg);
            q1_dlight_t *dl = Q1_CL_AllocDlight(ent);
            if (dl && ent > 0 && ent < q1_cl.entities_cap) {
                const q1_cl_entity_t *ce = &q1_cl.entities[ent];
                VectorCopy(ce->origin, dl->origin);
                dl->origin[2] += 16.0f;
                dl->radius = 200.0f + (float)(rand() & 31);
                dl->minlight = 32.0f;
                dl->die = q1_cl.time + 0.1;
                VectorSet(dl->color, 1.0f, 0.85f, 0.5f);
                if (R_EnhancedFX_IsEnabled()) {
                    const bool is_local = (ent == q1_cl.viewentity);
                    const char *mname = (ce->modelindex > 0 && ce->modelindex < Q1_MAX_MODELS)
                                            ? q1_cl.model_names[ce->modelindex] : "";
                    Q1_CL_SpawnMuzzleFlash(ent, ce->origin,
                                           is_local ? q1_cl.refdef_viewangles : ce->angles,
                                           mname, dl);
                }
            }
            break;
        }

        case QW_SVC_UPDATEUSERINFO: {
            int slot = SZ_ReadByte(msg);
            int uid = SZ_ReadLong(msg);
            char info[QW_MAX_INFO_STRING];
            Q1_MSG_ReadString(msg, info, sizeof(info));
            if (slot >= 0 && slot < QW_MAX_CLIENTS) {
                qw_cl.players[slot].userid = uid;
                QW_CL_ParsePlayerUserinfo(slot, info);
            }
            break;
        }

        case QW_SVC_SETINFO: {
            int slot = SZ_ReadByte(msg);
            char key[QW_MAX_INFO_KEY], val[QW_MAX_INFO_KEY];
            Q1_MSG_ReadString(msg, key, sizeof(key));
            Q1_MSG_ReadString(msg, val, sizeof(val));
            if (slot >= 0 && slot < QW_MAX_CLIENTS) {
                QW_Info_SetValueForStarKey(qw_cl.players[slot].userinfo, key, val,
                                           sizeof(qw_cl.players[slot].userinfo));
                QW_CL_ParsePlayerUserinfo(slot, qw_cl.players[slot].userinfo);
            }
            break;
        }

        case QW_SVC_SERVERINFO: {
            char key[QW_MAX_INFO_KEY], val[QW_MAX_INFO_KEY];
            Q1_MSG_ReadString(msg, key, sizeof(key));
            Q1_MSG_ReadString(msg, val, sizeof(val));
            QW_Info_SetValueForStarKey(qw_cl.serverinfo, key, val, sizeof(qw_cl.serverinfo));
            break;
        }

        case QW_SVC_DOWNLOAD:
            QW_CL_ParseDownload(msg);
            break;

        case QW_SVC_PLAYERINFO:
            QW_CL_ParsePlayerinfo(msg);
            break;

        case QW_SVC_NAILS:
            QW_CL_ParseNails(msg);
            break;

        case QW_SVC_CHOKECOUNT:
            (void)SZ_ReadByte(msg);
            break;

        case QW_SVC_MODELLIST:
            QW_CL_ParseModellist(msg);
            break;

        case QW_SVC_SOUNDLIST:
            QW_CL_ParseSoundlist(msg);
            break;

        case QW_SVC_PACKETENTITIES:
            QW_CL_ParsePacketEntities(msg, false);
            break;

        case QW_SVC_DELTAPACKETENTITIES:
            QW_CL_ParsePacketEntities(msg, true);
            break;

        case QW_SVC_MAXSPEED:
            qw_cl.maxspeed = Q1_MSG_ReadFloat(msg);
            qw_cl.movevars.maxspeed = qw_cl.maxspeed;
            break;

        case QW_SVC_ENTGRAVITY:
            qw_cl.entgravity = Q1_MSG_ReadFloat(msg);
            qw_cl.movevars.entgravity = qw_cl.entgravity;
            break;

        case QW_SVC_SETVIEW:
            q1_cl.viewentity = SZ_ReadShort(msg);
            break;

        case QW_SVC_UPDATESTAT:
        case QW_SVC_UPDATESTATLONG: {
            int stat = SZ_ReadByte(msg);
            int val = (cmd == QW_SVC_UPDATESTAT) ? SZ_ReadByte(msg) : SZ_ReadLong(msg);
            if (stat >= 0 && stat < Q1_MAX_CL_STATS) {
                q1_cl.stats[stat] = val;
                if (stat == QW_STAT_ITEMS) {
                    int old_items = q1_cl.items;
                    q1_cl.items = val;
                    for (int b = 0; b < 32; b++) {
                        if ((val & (1 << b)) && !(old_items & (1 << b))) {
                            q1_cl.item_gettime[b] = q1_cl.time;
                        }
                    }
                } else if (stat == Q1_STAT_WEAPON) {
                    q1_cl.viewmodel_index = val;
                }
            }
            break;
        }

        default:
            Com_DPrintf("QW_CL: unknown svc opcode %d at readcount %u/%u\n",
                        cmd, msg->readcount, msg->cursize);
            return;
        }
    }
}

/* =========================================================================
 * Client-side prediction & Q1 renderer entity synchronization
 * ========================================================================= */

static void QW_CL_SetSolidEntities(qw_playermove_t *pm, const qw_cl_frame_t *frame)
{
    pm->numphysent = 1;
    memset(&pm->physents[0], 0, sizeof(pm->physents[0]));
    pm->physents[0].bsp = q1_cl.worldmodel;
    pm->physents[0].submodel = 0;
    pm->physents[0].info = 0;

    if (!frame || !q1_cl.worldmodel) {
        return;
    }

    /* Add inline BSP submodels from packet entities */
    const qw_packet_entities_t *pe_list = &frame->packet_entities;
    for (int i = 0; i < pe_list->num_entities && pm->numphysent < QW_MAX_PHYSENTS; i++) {
        const qw_entity_state_t *st = &pe_list->entities[i];
        if (st->modelindex <= 1 || st->modelindex >= QW_MAX_MODELS) continue;
        const char *mname = q1_cl.model_names[st->modelindex];
        if (mname[0] != '*') continue;
        int sub = atoi(mname + 1);
        if (sub <= 0 || !q1_cl.worldmodel->q1_data ||
            sub >= q1_cl.worldmodel->q1_data->num_submodels) {
            continue;
        }
        qw_physent_t *pe = &pm->physents[pm->numphysent++];
        memset(pe, 0, sizeof(*pe));
        pe->bsp = q1_cl.worldmodel;
        pe->submodel = sub;
        VectorCopy(st->origin, pe->origin);
        pe->info = st->number;
    }

    /* Add other living players as solid bounding boxes */
    for (int i = 0; i < QW_MAX_CLIENTS && pm->numphysent < QW_MAX_PHYSENTS; i++) {
        if (i == qw_cl.playernum) continue;
        const qw_player_state_t *ps = &frame->playerstate[i];
        if (ps->messagenum != qw_cl.validsequence) continue;
        if (ps->flags & QW_PF_DEAD) continue;
        if (qw_cl.players[i].spectator) continue;

        qw_physent_t *pe = &pm->physents[pm->numphysent++];
        memset(pe, 0, sizeof(*pe));
        pe->bsp = NULL;
        pe->submodel = -1;
        VectorCopy(ps->origin, pe->origin);
        VectorCopy(qw_player_mins, pe->mins);
        VectorCopy(qw_player_maxs, pe->maxs);
        pe->info = i + 1;
    }
}

static void QW_CL_PredictMove(void)
{
    if (qw_cl.state != QW_CA_ACTIVE || qw_cl.validsequence <= 0) {
        return;
    }

    const qw_cl_frame_t *from = &qw_cl.frames[qw_cl.validsequence & QW_UPDATE_MASK];
    int target_slot = qw_cl.playernum;
    if (qw_cl.spectator && qw_cl.spec_track > 0 && qw_cl.spec_track <= QW_MAX_CLIENTS) {
        target_slot = qw_cl.spec_track - 1;
    }

    const qw_player_state_t *ps = &from->playerstate[target_slot];
    if (ps->messagenum != qw_cl.validsequence) {
        return;
    }

    if (q1_cl.intermission) {
        return;
    }

    if (qw_cl.demoplayback || (qw_cl_nopred && qw_cl_nopred->integer) ||
        (qw_cl.spectator && qw_cl.spec_track > 0)) {
        VectorCopy(ps->origin, qw_cl.simorg);
        VectorCopy(ps->velocity, qw_cl.simvel);
        if (qw_cl.spectator && qw_cl.spec_track > 0) {
            VectorCopy(ps->viewangles, qw_cl.simangles);
        }
        qw_cl.onground = 0;
        qw_cl.sim_valid = true;
        return;
    }

    qw_playermove_t pm;
    memset(&pm, 0, sizeof(pm));
    VectorCopy(ps->origin, pm.origin);
    VectorCopy(ps->velocity, pm.velocity);
    VectorCopy(qw_cl.simangles, pm.angles);
    pm.dead = (q1_cl.stats[Q1_STAT_HEALTH] <= 0);
    pm.spectator = qw_cl.spectator;
    pm.oldbuttons = 0;
    pm.waterjumptime = 0.0f;

    QW_CL_SetSolidEntities(&pm, from);

    qw_movevars_t mv = qw_cl.movevars;
    mv.entgravity = qw_cl.entgravity;
    mv.maxspeed = qw_cl.maxspeed;

    /* Replay unacknowledged usercmds from validsequence+1 .. outgoing_sequence-1 */
    int start_seq = qw_cl.validsequence + 1;
    int end_seq = qw_cl.netchan.outgoing_sequence;
    if (end_seq - start_seq > QW_UPDATE_BACKUP - 2) {
        start_seq = end_seq - (QW_UPDATE_BACKUP - 2);
    }

    for (int seq = start_seq; seq < end_seq; seq++) {
        qw_cl_frame_t *cf = &qw_cl.frames[seq & QW_UPDATE_MASK];
        if (cf->cmd.msec == 0) {
            continue;
        }
        pm.cmd = cf->cmd;
        QW_PlayerMove(&pm, &mv);
    }

    VectorCopy(pm.origin, qw_cl.simorg);
    VectorCopy(pm.velocity, qw_cl.simvel);
    qw_cl.onground = pm.onground;
    qw_cl.waterlevel = pm.waterlevel;
    qw_cl.sim_valid = true;
}

void QW_CL_SyncRenderEntities(void)
{
    if (qw_cl.state != QW_CA_ACTIVE) {
        return;
    }

    q1_cl.mtime[1] = q1_cl.mtime[0];
    q1_cl.mtime[0] = q1_cl.time;

    const qw_cl_frame_t *frame = (qw_cl.validsequence > 0)
                                     ? &qw_cl.frames[qw_cl.validsequence & QW_UPDATE_MASK]
                                     : NULL;

    /* Sync view entity (local player or tracked player) */
    int view_slot = qw_cl.playernum;
    if (qw_cl.spectator && qw_cl.spec_track > 0 && qw_cl.spec_track <= QW_MAX_CLIENTS) {
        view_slot = qw_cl.spec_track - 1;
    }
    q1_cl.viewentity = view_slot + 1;

    if (qw_cl.sim_valid) {
        q1_cl_entity_t *ve = Q1_CL_EnsureEntity(q1_cl.viewentity);
        if (ve) {
            VectorCopy(qw_cl.simorg, ve->origin);
            VectorCopy(qw_cl.simangles, ve->angles);
            ve->msgtime = q1_cl.mtime[0];
        }
        VectorCopy(qw_cl.simvel, q1_cl.velocity);
        q1_cl.onground = (qw_cl.onground != -1);
        q1_cl.inwater = (qw_cl.waterlevel >= 2);
        if (!qw_cl.demoplayback && !q1_cl.intermission) {
            VectorCopy(qw_cl.simangles, q1_cl.viewangles);
        }
    }

    if (!frame) {
        return;
    }

    /* Track snapshot arrival timing for smooth high-Hz entity/player interpolation */
    bool new_snap = (qw_cl.validsequence != qw_cl.last_synced_seq);
    if (new_snap) {
        qw_cl.prev_snap_time = qw_cl.snap_time;
        qw_cl.snap_time = qw_cl.realtime;
        qw_cl.last_synced_seq = qw_cl.validsequence;
    }
    bool nolerp = (qw_cl_nolerp && qw_cl_nolerp->integer != 0);
    float interp_frac = 1.0f;
    if (!nolerp && qw_cl.prev_snap_time > 0.0) {
        double dt = qw_cl.snap_time - qw_cl.prev_snap_time;
        if (dt >= 0.005 && dt <= 0.25) {
            interp_frac = Q_clipf((float)((qw_cl.realtime - qw_cl.snap_time) / dt), 0.0f, 1.0f);
        }
    }

    /* Compute bounded pushlatency extrapolation time for non-local players */
    float push_sec = 0.0f;
    if (!qw_cl.demoplayback && qw_cl_pushlatency && qw_cl_pushlatency->value != 0.0f) {
        float pl_ms = qw_cl_pushlatency->value;
        if (pl_ms <= -999.0f) {
            float ping_ms = (float)qw_cl.players[qw_cl.playernum].ping;
            pl_ms = -ping_ms * 0.5f;
        }
        /* Negative pushlatency pulls players forward in time (standard QW convention) */
        push_sec = Q_clipf(-pl_ms * 0.001f, -0.10f, 0.10f);
    }

    /* 1. Sync all active players into entity slots 1..32 */
    for (int i = 0; i < QW_MAX_CLIENTS; i++) {
        const qw_player_state_t *ps = &frame->playerstate[i];
        if (ps->messagenum != qw_cl.validsequence) {
            continue;
        }
        if (qw_cl.players[i].spectator) {
            continue;
        }
        q1_cl_entity_t *ent = Q1_CL_EnsureEntity(i + 1);
        if (!ent) continue;

        if (i == view_slot && qw_cl.sim_valid) {
            VectorCopy(qw_cl.simorg, ent->origin);
            VectorCopy(qw_cl.simangles, ent->angles);
            ent->angles[0] /= -3.0f;
            ent->angles[2] = 0.0f;
            VectorCopy(ent->origin, ent->msg_origins[0]);
            VectorCopy(ent->origin, ent->msg_origins[1]);
            VectorCopy(ent->angles, ent->msg_angles[0]);
            VectorCopy(ent->angles, ent->msg_angles[1]);
        } else {
            vec3_t target_org, target_ang;
            VectorMA(ps->origin, push_sec, ps->velocity, target_org);
            VectorCopy(ps->viewangles, target_ang);
            target_ang[0] /= -3.0f;
            target_ang[2] = 0.0f;

            bool had_prev = (ent->msgtime > 0.0 && (q1_cl.mtime[0] - ent->msgtime) < 0.25);
            if (new_snap) {
                if (!had_prev || VectorDistance(ent->msg_origins[0], target_org) > 128.0f) {
                    VectorCopy(target_org, ent->msg_origins[1]);
                    VectorCopy(target_ang, ent->msg_angles[1]);
                } else {
                    VectorCopy(ent->msg_origins[0], ent->msg_origins[1]);
                    VectorCopy(ent->msg_angles[0], ent->msg_angles[1]);
                }
                VectorCopy(target_org, ent->msg_origins[0]);
                VectorCopy(target_ang, ent->msg_angles[0]);
            }
            if (nolerp) {
                VectorCopy(ent->msg_origins[0], ent->origin);
                VectorCopy(ent->msg_angles[0], ent->angles);
            } else {
                LerpVector(ent->msg_origins[1], ent->msg_origins[0], interp_frac, ent->origin);
                for (int a = 0; a < 3; a++) {
                    ent->angles[a] = LerpAngle(ent->msg_angles[1][a], ent->msg_angles[0][a], interp_frac);
                }
            }
        }
        ent->modelindex = ps->modelindex ? ps->modelindex : qw_cl.player_model_idx;
        if (ent->frame != ps->onground) {
            ent->oldframe = ent->frame;
            ent->frame = ps->onground;
            ent->frame_start_time = q1_cl.time;
            ent->frame_interval = 0.1f;
        }
        ent->colormap = i + 1;
        ent->skinnum = ps->skinnum;
        ent->effects = ps->effects;
        ent->msgtime = q1_cl.mtime[0];

        if (R_EnhancedFX_IsEnabled()) {
            CL_EnhancedFX_TrackEntityMuzzleFlashes(i + 1, ent->origin, ent->angles, 1.0f, NULL);
        }

        if (ps->effects & (Q1_EF_BRIGHTLIGHT | Q1_EF_DIMLIGHT | Q1_EF_BLUE | Q1_EF_RED)) {
            q1_dlight_t *dl = Q1_CL_AllocDlight(i + 1);
            if (dl) {
                VectorCopy(ent->origin, dl->origin);
                dl->radius = (ps->effects & Q1_EF_BRIGHTLIGHT) ? 400.0f : 220.0f;
                dl->die = q1_cl.time + 0.05;
                if (ps->effects & Q1_EF_BLUE)       VectorSet(dl->color, 0.35f, 0.55f, 1.0f);
                else if (ps->effects & Q1_EF_RED)   VectorSet(dl->color, 1.0f, 0.35f, 0.35f);
                else                                VectorSet(dl->color, 1.0f, 0.9f, 0.65f);
            }
        }
    }

    /* 2. Sync packet entities into slots 33..511 */
    const qw_packet_entities_t *pe_list = &frame->packet_entities;
    for (int i = 0; i < pe_list->num_entities; i++) {
        const qw_entity_state_t *st = &pe_list->entities[i];
        if (st->number <= QW_MAX_CLIENTS || st->number >= QW_MAX_WIRE_EDICTS) {
            continue;
        }
        q1_cl_entity_t *ent = Q1_CL_EnsureEntity(st->number);
        if (!ent) continue;

        vec3_t old_org;
        VectorCopy(ent->origin, old_org);
        bool had_prev = (ent->msgtime == q1_cl.mtime[1]);

        if (new_snap) {
            if (!had_prev || VectorDistance(ent->msg_origins[0], st->origin) > 128.0f) {
                VectorCopy(st->origin, ent->msg_origins[1]);
                VectorCopy(st->angles, ent->msg_angles[1]);
            } else {
                VectorCopy(ent->msg_origins[0], ent->msg_origins[1]);
                VectorCopy(ent->msg_angles[0], ent->msg_angles[1]);
            }
            VectorCopy(st->origin, ent->msg_origins[0]);
            VectorCopy(st->angles, ent->msg_angles[0]);
        }

        if (nolerp) {
            VectorCopy(st->origin, ent->origin);
            VectorCopy(st->angles, ent->angles);
        } else {
            LerpVector(ent->msg_origins[1], ent->msg_origins[0], interp_frac, ent->origin);
            for (int a = 0; a < 3; a++) {
                ent->angles[a] = LerpAngle(ent->msg_angles[1][a], ent->msg_angles[0][a], interp_frac);
            }
        }
        ent->modelindex = st->modelindex;
        if (ent->frame != st->frame) {
            ent->oldframe = ent->frame;
            ent->frame = st->frame;
            ent->frame_start_time = q1_cl.time;
            ent->frame_interval = 0.1f;
        }
        ent->colormap = st->colormap;
        ent->skinnum = st->skinnum;
        ent->effects = st->effects;
        ent->msgtime = q1_cl.mtime[0];

        if (had_prev && st->modelindex > 1 && st->modelindex < QW_MAX_MODELS) {
            const char *mname = q1_cl.model_names[st->modelindex];
            int mf = Q1_ModelMeta_Flags(mname);
            const bool efx_on = R_EnhancedFX_IsEnabled();
            if (efx_on) {
                CL_EnhancedFX_TrackEntityMuzzleFlashes(st->number, ent->origin, ent->angles, 1.0f, NULL);
                CL_LiquidSplash_TrackEntity(st->number, (uint32_t)st->effects, 0u, mname,
                                            ent->origin, qw_cl.validsequence, (float)q1_cl.time);
            }
            if (mf & Q1_MF_ROCKET) {
                if (efx_on) {
                    CL_EnhancedFX_UpdateEntityTrail(st->number, old_org, ent->origin, CL_FX_TRAIL_ROCKET, 0, 1.0f, NULL);
                    CL_EnhancedFX_UpdateEntityEmitter(st->number, ent->origin, CL_FX_EMITTER_ROCKET_GLOW, NULL);
                } else {
                    Q1_CL_RocketTrail(old_org, ent->origin, 0);
                }
                q1_dlight_t *dl = Q1_CL_AllocDlight(st->number);
                if (dl) {
                    VectorCopy(ent->origin, dl->origin);
                    dl->radius = 200.0f;
                    dl->die = q1_cl.time + 0.05;
                    VectorSet(dl->color, 1.0f, 0.65f, 0.3f);
                }
            } else if (mf & Q1_MF_GRENADE) {
                if (efx_on)
                    CL_EnhancedFX_UpdateEntityTrail(st->number, old_org, ent->origin, CL_FX_TRAIL_GRENADE, 0, 1.0f, NULL);
                else
                    Q1_CL_RocketTrail(old_org, ent->origin, 1);
            } else if (mf & (Q1_MF_GIB | Q1_MF_ZOMGIB)) {
                if (efx_on) {
                    if (R_EnhancedFX_GoreEnabled()) {
                        vec3_t gib_step;
                        VectorSubtract(ent->origin, old_org, gib_step);
                        if (DotProduct(gib_step, gib_step) >= 4.0f)
                            CL_EnhancedFX_NoteGibEvent(st->number, ent->origin, false);
                        CL_EnhancedFX_UpdateEntityTrail(st->number, old_org, ent->origin, CL_FX_TRAIL_GIB, 0,
                                                        (mf & Q1_MF_ZOMGIB) ? 0.7f : 1.0f, NULL);
                    }
                } else {
                    Q1_CL_RocketTrail(old_org, ent->origin, (mf & Q1_MF_ZOMGIB) ? 4 : 2);
                }
            } else if (mf & Q1_MF_TRACER) {
                if (efx_on) {
                    static const float wiz_rgb[3] = { 0.45f, 0.95f, 0.28f };
                    CL_EnhancedFX_UpdateEntityTrail(st->number, old_org, ent->origin, CL_FX_TRAIL_MAGIC, 52, 1.0f, wiz_rgb);
                } else {
                    Q1_CL_RocketTrail(old_org, ent->origin, 3);
                }
            } else if (mf & Q1_MF_TRACER2) {
                if (efx_on) {
                    static const float hk_rgb[3] = { 1.0f, 0.58f, 0.14f };
                    CL_EnhancedFX_UpdateEntityTrail(st->number, old_org, ent->origin, CL_FX_TRAIL_FIREBALL, 232, 0.85f, hk_rgb);
                } else {
                    Q1_CL_RocketTrail(old_org, ent->origin, 5);
                }
            } else if (mf & Q1_MF_TRACER3) {
                if (efx_on) {
                    static const float vore_rgb[3] = { 0.72f, 0.28f, 1.0f };
                    CL_EnhancedFX_UpdateEntityTrail(st->number, old_org, ent->origin, CL_FX_TRAIL_MAGIC, 140, 1.0f, vore_rgb);
                } else {
                    Q1_CL_RocketTrail(old_org, ent->origin, 6);
                }
            }
        }
    }
    if (R_EnhancedFX_IsEnabled()) {
        CL_LiquidSplash_FinishFrame(qw_cl.validsequence, (float)q1_cl.time);
    }

    /* 3. Sync packed nails into slots 512..543 */
    if (qw_cl.spike_model_idx > 1) {
        for (int i = 0; i < qw_cl.num_nails && i < QW_MAX_CLIENT_NAILS; i++) {
            q1_cl_entity_t *ent = Q1_CL_EnsureEntity(512 + i);
            if (!ent) continue;
            VectorCopy(qw_cl.nails[i].origin, ent->origin);
            VectorCopy(qw_cl.nails[i].angles, ent->angles);
            ent->modelindex = qw_cl.spike_model_idx;
            ent->frame = ent->oldframe = 0;
            ent->colormap = 0;
            ent->skinnum = 0;
            ent->effects = 0;
            ent->msgtime = q1_cl.mtime[0];
        }
    }

    /* 4. Sync active explosion sprites into slots 544..575 */
    for (int i = 0; i < QW_MAX_EXPLOSIONS; i++) {
        qw_explosion_t *ex = &qw_cl.explosions[i];
        if (!ex->modelindex) continue;
        int fr = (int)((qw_cl.time - ex->start_time) * 10.0);
        if (fr < 0 || fr >= 6) {
            ex->modelindex = 0;
            continue;
        }
        q1_cl_entity_t *ent = Q1_CL_EnsureEntity(544 + i);
        if (!ent) continue;
        VectorCopy(ex->origin, ent->origin);
        VectorClear(ent->angles);
        ent->modelindex = ex->modelindex;
        ent->frame = ent->oldframe = fr;
        ent->colormap = 0;
        ent->skinnum = 0;
        ent->effects = 0;
        ent->msgtime = q1_cl.mtime[0];
    }
}

/* =========================================================================
 * Connectionless packets, handshake & outgoing clc_move
 * ========================================================================= */

static void QW_CL_CheckForResend(void)
{
    if (qw_cl.demoplayback || qw_cl.state != QW_CA_CONNECTED) {
        return;
    }
    if (qw_cl.realtime - qw_cl.connect_time < 2.0) {
        return;
    }
    qw_cl.connect_time = qw_cl.realtime;
    Com_Printf("Connecting to %s...\n", qw_cl.servername);
    QW_Netchan_OutOfBandPrint(QW_NS_CLIENT, &qw_cl.server_addr, "getchallenge\n");
}

static void QW_CL_ConnectionlessPacket(const qw_netadr_t *from, sizebuf_t *msg)
{
    char text[1024];
    msg->readcount = 4;
    size_t rem = SZ_Remaining(msg);
    if (rem >= sizeof(text)) rem = sizeof(text) - 1u;
    memcpy(text, msg->data + 4, rem);
    text[rem] = '\0';
    if (!rem) return;

    char tag = text[0];
    if (tag == QW_S2C_CHALLENGE) {
        if (qw_cl.state != QW_CA_CONNECTED || !QW_NET_CompareAdr(from, &qw_cl.server_addr)) {
            return;
        }
        qw_cl.challenge = atoi(text + 1);
        QW_CL_UpdateUserinfoFromCvars(false);
        QW_Netchan_OutOfBandPrint(QW_NS_CLIENT, &qw_cl.server_addr,
                                  "connect %d %d %d \"%s\"\n",
                                  QW_PROTOCOL_VERSION, qw_cl.qport, qw_cl.challenge,
                                  qw_cl.userinfo);
    } else if (tag == QW_S2C_CONNECTION) {
        if (qw_cl.state != QW_CA_CONNECTED || !QW_NET_CompareAdr(from, &qw_cl.server_addr)) {
            return;
        }
        QW_Netchan_Setup(QW_NS_CLIENT, &qw_cl.netchan, from, qw_cl.qport);
        SZ_WriteByte(&qw_cl.netchan.message, QW_CLC_STRINGCMD);
        SZ_WriteString(&qw_cl.netchan.message, "new");
        qw_cl.state = QW_CA_ONSERVER;
        q1_cls.state = Q1_CA_CONNECTED;
        qw_cl.send_initial_cmd = true;
    } else if (tag == QW_A2C_PRINT) {
        Com_Printf("%s", text + 1);
    } else if (tag == QW_A2A_PING) {
        byte ack = QW_A2A_ACK;
        QW_NET_SendPacket(QW_NS_CLIENT, 1, &ack, from);
    } else if (tag == QW_A2C_CLIENT_COMMAND) {
        if (qw_cl.state >= QW_CA_ONSERVER &&
            QW_NET_CompareAdr(from, &qw_cl.netchan.remote_address)) {
            Q1_CL_AddStuffText(text + 1);
        }
    }
}

static void QW_CL_ReadPackets(void)
{
    if (qw_cl.demoplayback) {
        QW_CL_ReadDemoPackets();
        return;
    }

    static byte pkt_buf[QW_MAX_MSGLEN + 64];
    sizebuf_t msg;
    qw_netadr_t from;

    for (;;) {
        SZ_InitWrite(&msg, pkt_buf, sizeof(pkt_buf));
        if (!QW_NET_GetPacket(QW_NS_CLIENT, &from, &msg)) {
            break;
        }
        if (msg.cursize < 4u) {
            continue;
        }
        if (RL32(msg.data) == 0xffffffffu) {
            QW_CL_ConnectionlessPacket(&from, &msg);
            continue;
        }
        if (qw_cl.state < QW_CA_ONSERVER) {
            continue;
        }
        if (!QW_NET_CompareAdr(&from, &qw_cl.netchan.remote_address)) {
            continue;
        }

        if (qw_cl.demorecording) {
            QW_CL_WriteDemoPacket(QW_DEM_READ, msg.data, (int)msg.cursize);
        }

        if (QW_Netchan_Process(&qw_cl.netchan, &msg, qw_cl.realtime)) {
            qw_cl.oldparsecount = qw_cl.parsecount;
            qw_cl.parsecount = qw_cl.netchan.incoming_sequence;
            qw_cl.frames[qw_cl.parsecount & QW_UPDATE_MASK].receivedtime = qw_cl.realtime;
            qw_cl.frames[qw_cl.parsecount & QW_UPDATE_MASK].invalid = false;
            QW_CL_ParseServerMessage(&msg);
        }
    }
}

static void QW_CL_SendCmd(double frametime)
{
    if (qw_cl.demoplayback || qw_cl.state < QW_CA_ONSERVER) {
        return;
    }

    int phys_hz = (qw_cl_physfps && qw_cl_physfps->integer > 0)
                      ? qw_cl_physfps->integer
                      : (qw_cl_maxfps ? qw_cl_maxfps->integer : 77);
    int maxfps = Q_clip(phys_hz, 20, 250);
    double interval = 1.0 / (double)maxfps;
    qw_cl.cmd_accum += frametime;

    if (!qw_cl.send_initial_cmd && qw_cl.cmd_accum < interval &&
        qw_cl.netchan.message.cursize == 0) {
        return;
    }
    qw_cl.send_initial_cmd = false;

    double msec_d = floor(qw_cl.cmd_accum * 1000.0);
    if (msec_d < 1.0) msec_d = 1.0;
    if (msec_d > 200.0) msec_d = 200.0;
    byte cmd_msec = (byte)Q_clip((int)msec_d, 1, 250);
    qw_cl.cmd_accum -= (double)cmd_msec * 0.001;
    if (qw_cl.cmd_accum < 0.0 || qw_cl.cmd_accum > 0.2) {
        qw_cl.cmd_accum = 0.0;
    }

    int seq = qw_cl.netchan.outgoing_sequence;
    qw_cl_frame_t *frame = &qw_cl.frames[seq & QW_UPDATE_MASK];
    frame->senttime = qw_cl.realtime;
    frame->receivedtime = -1.0;

    qw_usercmd_t cmd;
    memset(&cmd, 0, sizeof(cmd));
    cmd.msec = cmd_msec;

    vec3_t angles;
    float fwd = 0.0f, side = 0.0f, up = 0.0f;
    int buttons = 0, impulse = 0;
    CL_Q1_SampleInput(angles, &fwd, &side, &up, &buttons, &impulse);

    VectorCopy(angles, cmd.angles);
    VectorCopy(angles, qw_cl.simangles);
    VectorCopy(angles, q1_cl.viewangles);
    cmd.forwardmove = (int16_t)Q_clipf(fwd, -32000.0f, 32000.0f);
    cmd.sidemove    = (int16_t)Q_clipf(side, -32000.0f, 32000.0f);
    cmd.upmove      = (int16_t)Q_clipf(up, -32000.0f, 32000.0f);
    cmd.buttons     = (byte)(buttons & 0xff);
    cmd.impulse     = (byte)(impulse & 0xff);

    frame->cmd = cmd;

    if (qw_cl.demorecording && qw_cl.state == QW_CA_ACTIVE) {
        byte cmd_raw[36];
        QW_WriteDemoUsercmd(cmd_raw, &cmd);
        uint32_t a0, a1, a2;
        memcpy(&a0, &angles[0], 4);
        memcpy(&a1, &angles[1], 4);
        memcpy(&a2, &angles[2], 4);
        WL32(cmd_raw + 24, a0);
        WL32(cmd_raw + 28, a1);
        WL32(cmd_raw + 32, a2);
        QW_CL_WriteDemoPacket(QW_DEM_CMD, cmd_raw, 36);
    }

    byte buf[256];
    sizebuf_t msg;
    SZ_InitWrite(&msg, buf, sizeof(buf));

    if (qw_cl.state == QW_CA_ACTIVE) {
        static const qw_usercmd_t nullcmd;
        SZ_WriteByte(&msg, QW_CLC_MOVE);
        int crc_idx = (int)msg.cursize;
        SZ_WriteByte(&msg, 0); /* placeholder for QW_BlockSequenceCRCByte */

        /* Packet loss % over last 64 frames */
        int lost = 0;
        for (int i = 0; i < QW_UPDATE_BACKUP; i++) {
            if (qw_cl.frames[i].receivedtime == -1.0 &&
                qw_cl.frames[i].senttime > 0.0 &&
                qw_cl.realtime - qw_cl.frames[i].senttime > 0.5) {
                lost++;
            }
        }
        SZ_WriteByte(&msg, (lost * 100) / QW_UPDATE_BACKUP);

        const qw_usercmd_t *oldest = &qw_cl.frames[(seq - 2) & QW_UPDATE_MASK].cmd;
        const qw_usercmd_t *oldcmd = &qw_cl.frames[(seq - 1) & QW_UPDATE_MASK].cmd;
        QW_MSG_WriteDeltaUsercmd(&msg, &nullcmd, oldest);
        QW_MSG_WriteDeltaUsercmd(&msg, oldest, oldcmd);
        QW_MSG_WriteDeltaUsercmd(&msg, oldcmd, &cmd);

        int payload_len = (int)msg.cursize - crc_idx - 1;
        msg.data[crc_idx] = QW_BlockSequenceCRCByte(msg.data + crc_idx + 1, payload_len, seq);

        if (qw_cl.validsequence > 0) {
            SZ_WriteByte(&msg, QW_CLC_DELTA);
            SZ_WriteByte(&msg, qw_cl.validsequence & 255);
        }
    }

    QW_Netchan_Transmit(&qw_cl.netchan, (int)msg.cursize, msg.data, qw_cl.realtime);
}

/* =========================================================================
 * Client userinfo, commands & lifecycle
 * ========================================================================= */

static void QW_CL_SetUserinfoKey(const char *key, const char *val, bool notify_server)
{
    if (!key || !key[0] || key[0] == '*') {
        return;
    }
    char oldv[QW_MAX_INFO_KEY];
    Q_strlcpy(oldv, QW_Info_ValueForKey(qw_cl.userinfo, key), sizeof(oldv));
    if (!QW_Info_SetValueForKey(qw_cl.userinfo, key, val ? val : "", sizeof(qw_cl.userinfo))) {
        return;
    }
    const char *newv = QW_Info_ValueForKey(qw_cl.userinfo, key);
    if (notify_server && strcmp(oldv, newv) != 0 &&
        qw_cl.state >= QW_CA_ONSERVER && !qw_cl.demoplayback) {
        SZ_WriteByte(&qw_cl.netchan.message, QW_CLC_STRINGCMD);
        SZ_WriteString(&qw_cl.netchan.message, va("setinfo \"%s\" \"%s\"", key, newv));
    }
}

static void QW_CL_UpdateUserinfoFromCvars(bool notify_server)
{
    if (qw_cl_name)        QW_CL_SetUserinfoKey("name", qw_cl_name->string, notify_server);
    if (qw_cl_team)        QW_CL_SetUserinfoKey("team", qw_cl_team->string, notify_server);
    if (qw_cl_skin)        QW_CL_SetUserinfoKey("skin", qw_cl_skin->string, notify_server);
    if (qw_cl_topcolor)    QW_CL_SetUserinfoKey("topcolor", qw_cl_topcolor->string, notify_server);
    if (qw_cl_bottomcolor) QW_CL_SetUserinfoKey("bottomcolor", qw_cl_bottomcolor->string, notify_server);
    if (qw_cl_rate)        QW_CL_SetUserinfoKey("rate", qw_cl_rate->string, notify_server);
    if (qw_cl_msg)         QW_CL_SetUserinfoKey("msg", qw_cl_msg->string, notify_server);
    if (qw_cl_noaim)       QW_CL_SetUserinfoKey("noaim", qw_cl_noaim->string, notify_server);
    if (qw_cl_spectator && qw_cl_spectator->string[0] && strcmp(qw_cl_spectator->string, "0") != 0) {
        QW_CL_SetUserinfoKey("spectator", qw_cl_spectator->string, false);
    } else {
        QW_Info_RemoveKey(qw_cl.userinfo, "spectator");
    }
    if (qw_cl_password && qw_cl_password->string[0]) {
        QW_CL_SetUserinfoKey("password", qw_cl_password->string, false);
    } else {
        QW_Info_RemoveKey(qw_cl.userinfo, "password");
    }
}

static void QW_CL_UserinfoCvarChanged(cvar_t *cv)
{
    (void)cv;
    if (qw_cl.inited) {
        QW_CL_UpdateUserinfoFromCvars(true);
    }
}

void QW_CL_Connect(const char *host)
{
    if (!host || !host[0]) {
        return;
    }
    if (!qw_cl.inited) {
        QW_CL_Init();
    }

    QW_CL_Disconnect();
    QW_NET_EnsureClientSocket();

    qw_netadr_t adr;
    if (!QW_NET_StringToAdr(host, &adr, QW_PORT_SERVER)) {
        Com_EPrintf("QW connect: couldn't resolve host '%s'\n", host);
        return;
    }

    Q_strlcpy(qw_cl.servername, host, sizeof(qw_cl.servername));
    qw_cl.server_addr = adr;
    qw_cl.state = QW_CA_CONNECTED;
    qw_cl.connect_time = -999.0; /* trigger immediate getchallenge */
    q1_cls.state = Q1_CA_CONNECTED;
    q1_cls.signon = 0;
    QW_CL_CheckForResend();
}

void QW_CL_Disconnect(void)
{
    S_StopAllSounds();
    Q1_CL_StopCDTrack();

    if (qw_cl.demorecording) {
        QW_CL_StopDemo();
    }
    if (qw_cl.demoplayback) {
        QW_CL_StopPlayback();
    }
    if (qw_cl.download_file) {
        FS_CloseFile(qw_cl.download_file);
        qw_cl.download_file = 0;
    }
    qw_cl.download_name[0] = '\0';

    if (qw_cl.state >= QW_CA_ONSERVER) {
        byte disc[16];
        sizebuf_t msg;
        SZ_InitWrite(&msg, disc, sizeof(disc));
        SZ_WriteByte(&msg, QW_CLC_STRINGCMD);
        SZ_WriteString(&msg, "drop");
        QW_Netchan_Transmit(&qw_cl.netchan, (int)msg.cursize, msg.data, qw_cl.realtime);
    }

    qw_cl.state = QW_CA_DISCONNECTED;
    qw_cl.validsequence = 0;
    qw_cl.sim_valid = false;
    qw_cl.num_nails = 0;
    q1_cls.state = Q1_CA_DISCONNECTED;
    q1_cls.signon = 0;
    CL_Q1_SyncState(false, false, -1);
    Q1_CL_ClearState();
}

void QW_CL_ForwardToServer(void)
{
    if (qw_cl.state < QW_CA_ONSERVER || qw_cl.demoplayback) {
        Com_Printf("Can't \"%s\", not connected\n", Cmd_Argv(0));
        return;
    }
    char line[512];
    if (Cmd_Argc() > 1) {
        Q_snprintf(line, sizeof(line), "%s %s", Cmd_Argv(0), Cmd_Args());
    } else {
        Q_strlcpy(line, Cmd_Argv(0), sizeof(line));
    }
    SZ_WriteByte(&qw_cl.netchan.message, QW_CLC_STRINGCMD);
    SZ_WriteString(&qw_cl.netchan.message, line);
}

void QW_CL_Rcon_f(void)
{
    if (Cmd_Argc() < 2) {
        Com_Printf("Usage: rcon <command>\n");
        return;
    }
    cvar_t *pw = Cvar_FindVar("rcon_password");
    if (!pw || !pw->string[0]) {
        Com_Printf("You must set 'rcon_password' before issuing an rcon command.\n");
        return;
    }
    qw_netadr_t dst;
    if (qw_cl.state >= QW_CA_CONNECTED && !qw_cl.demoplayback) {
        dst = qw_cl.server_addr;
    } else {
        cvar_t *addr_cv = Cvar_FindVar("rcon_address");
        if (!addr_cv || !addr_cv->string[0] || !QW_NET_StringToAdr(addr_cv->string, &dst, QW_PORT_SERVER)) {
            Com_Printf("You must be connected to a server or set 'rcon_address'.\n");
            return;
        }
    }
    QW_NET_EnsureClientSocket();
    QW_Netchan_OutOfBandPrint(QW_NS_CLIENT, &dst, "rcon %s %s", pw->string, Cmd_Args());
}

void QW_CL_OnGameChanged(void)
{
    QW_CL_InvalidateAllSkins();
}

void QW_CL_RegisterMedia(void)
{
    QW_CL_InvalidateAllSkins();
}

void QW_CL_Frame(double frametime)
{
    if (!qw_cl.inited) {
        return;
    }
    if (frametime < 0.0) frametime = 0.0;
    if (frametime > 0.1) frametime = 0.1;

    qw_cl.realtime += frametime;

    if (qw_cl.demoplayback) {
        if (!qw_cl.demo_paused) {
            double spd = (qw_cl.demo_speed > 0.0) ? qw_cl.demo_speed : 1.0;
            qw_cl.demo_time += frametime * spd;
        }
        qw_cl.time = qw_cl.demo_time;
    } else if (!q1_cl.paused) {
        qw_cl.time += frametime;
    }

    q1_cl.oldtime = q1_cl.time;
    q1_cl.time = qw_cl.time;

    QW_CL_CheckForResend();
    QW_CL_ReadPackets();

    if (qw_cl.state == QW_CA_ACTIVE) {
        QW_CL_PredictMove();
        QW_CL_SyncRenderEntities();
    }

    QW_CL_SendCmd(frametime);
}

/* =========================================================================
 * QuakeWorld client console commands
 * ========================================================================= */

static void QW_Cmd_FullServerInfo_f(void)
{
    if (Cmd_Argc() < 2) return;
    Q_strlcpy(qw_cl.serverinfo, Cmd_Argv(1), sizeof(qw_cl.serverinfo));
}

static void QW_Cmd_Skins_f(void)
{
    if (qw_cl.demoplayback) {
        qw_cl.state = QW_CA_ACTIVE;
        q1_cls.state = Q1_CA_CONNECTED;
        q1_cls.signon = Q1_SIGNONS;
        CL_Q1_SyncState(true, true, qw_cl.playernum);
        Con_Close(true);
        Q1_Menu_Close();
        return;
    }
    if (qw_cl.state < QW_CA_ONSERVER) {
        return;
    }
    qw_cl.state = QW_CA_ACTIVE;
    q1_cls.state = Q1_CA_CONNECTED;
    q1_cls.signon = Q1_SIGNONS;
    q1_cl.mapname_banner_time = 2.5;
    CL_Q1_SyncState(true, false, qw_cl.playernum);
    Con_Close(true);
    Q1_Menu_Close();
    SZ_WriteByte(&qw_cl.netchan.message, QW_CLC_STRINGCMD);
    SZ_WriteString(&qw_cl.netchan.message, va("begin %d", qw_cl.servercount));
}

static void QW_Cmd_Cmd_f(void)
{
    if (qw_cl.state < QW_CA_ONSERVER || qw_cl.demoplayback) {
        return;
    }
    if (Cmd_Argc() < 2) {
        return;
    }
    SZ_WriteByte(&qw_cl.netchan.message, QW_CLC_STRINGCMD);
    SZ_WriteString(&qw_cl.netchan.message, Cmd_Args());
}

static void QW_Cmd_Changing_f(void)
{
    if (qw_cl.state >= QW_CA_ONSERVER && !qw_cl.demoplayback) {
        qw_cl.state = QW_CA_ONSERVER;
        q1_cls.signon = 1;
        Com_Printf("Changing map...\n");
    }
}

static void QW_Cmd_Reconnect_f(void)
{
    if (qw_cl.state >= QW_CA_ONSERVER && !qw_cl.demoplayback) {
        qw_cl.state = QW_CA_ONSERVER;
        q1_cls.signon = 1;
        SZ_WriteByte(&qw_cl.netchan.message, QW_CLC_STRINGCMD);
        SZ_WriteString(&qw_cl.netchan.message, "new");
    } else if (qw_cl.servername[0]) {
        char host[256];
        Q_strlcpy(host, qw_cl.servername, sizeof(host));
        QW_CL_Connect(host);
    }
}

static void QW_Cmd_SetInfo_f(void)
{
    if (Cmd_Argc() == 1) {
        Com_Printf("User info settings:\n");
        Info_Print(qw_cl.userinfo);
        return;
    }
    if (Cmd_Argc() != 3) {
        Com_Printf("Usage: setinfo [ <key> <value> ]\n");
        return;
    }
    QW_CL_SetUserinfoKey(Cmd_Argv(1), Cmd_Argv(2), true);
}

static void QW_Cmd_Users_f(void)
{
    Com_Printf("userid frags ping pl name\n");
    Com_Printf("------ ----- ---- -- ----\n");
    for (int i = 0; i < QW_MAX_CLIENTS; i++) {
        const qw_player_info_t *pi = &qw_cl.players[i];
        if (!pi->name[0]) continue;
        Com_Printf("%6d %5d %4d %2d %s%s\n",
                   pi->userid, pi->frags, pi->ping, pi->pl,
                   pi->name, pi->spectator ? " (s)" : "");
    }
}

static void QW_Cmd_Color_f(void)
{
    if (Cmd_Argc() == 1) {
        Com_Printf("\"color\" is \"%d %d\"\n",
                   qw_cl_topcolor ? qw_cl_topcolor->integer : 0,
                   qw_cl_bottomcolor ? qw_cl_bottomcolor->integer : 0);
        return;
    }
    int top = Q_clip(atoi(Cmd_Argv(1)), 0, 13);
    int bot = (Cmd_Argc() >= 3) ? Q_clip(atoi(Cmd_Argv(2)), 0, 13) : top;
    Cvar_SetInteger(qw_cl_topcolor, top, FROM_CONSOLE);
    Cvar_SetInteger(qw_cl_bottomcolor, bot, FROM_CONSOLE);
}

static void QW_Cmd_Download_f(void)
{
    if (Cmd_Argc() < 2 || qw_cl.state < QW_CA_ONSERVER || qw_cl.demoplayback) {
        return;
    }
    const char *path = Cmd_Argv(1);
    if (!QW_ValidateDownloadPath(path)) {
        Com_Printf("QW download: rejected unsafe path '%s'\n", path);
        return;
    }
    Q_strlcpy(qw_cl.download_name, path, sizeof(qw_cl.download_name));
    SZ_WriteByte(&qw_cl.netchan.message, QW_CLC_STRINGCMD);
    SZ_WriteString(&qw_cl.netchan.message, va("download %s", path));
}

static void QW_Cmd_Ptrack_f(void)
{
    if (Cmd_Argc() < 2) {
        qw_cl.spec_track = 0;
    } else {
        qw_cl.spec_track = Q_clip(atoi(Cmd_Argv(1)), 0, QW_MAX_CLIENTS);
    }
    if (!qw_cl.demoplayback && qw_cl.state >= QW_CA_ONSERVER) {
        SZ_WriteByte(&qw_cl.netchan.message, QW_CLC_STRINGCMD);
        SZ_WriteString(&qw_cl.netchan.message, va("ptrack %d", qw_cl.spec_track));
    }
}

void QW_CL_Init(void)
{
    if (qw_cl.inited) {
        return;
    }
    memset(&qw_cl, 0, sizeof(qw_cl));
    QW_Netchan_Init();
    QW_Pmove_DefaultMovevars(&qw_cl.movevars);
    qw_cl.qport = (int)((Sys_Milliseconds() ^ (unsigned)rand()) & 0xffffu);
    if (qw_cl.qport == 0) {
        qw_cl.qport = 27001;
    }
    qw_cl.entgravity = 1.0f;
    qw_cl.maxspeed = 320.0f;
    qw_cl.demo_speed = 1.0;

    qw_cl_name        = Cvar_Get("name", "player", CVAR_ARCHIVE | CVAR_USERINFO);
    qw_cl_team        = Cvar_Get("team", "", CVAR_ARCHIVE | CVAR_USERINFO);
    qw_cl_skin        = Cvar_Get("skin", "base", CVAR_ARCHIVE | CVAR_USERINFO);
    qw_cl_topcolor    = Cvar_Get("topcolor", "0", CVAR_ARCHIVE | CVAR_USERINFO);
    qw_cl_bottomcolor = Cvar_Get("bottomcolor", "0", CVAR_ARCHIVE | CVAR_USERINFO);
    qw_cl_rate        = Cvar_Get("rate", "10000", CVAR_ARCHIVE | CVAR_USERINFO);
    qw_cl_msg         = Cvar_Get("msg", "1", CVAR_ARCHIVE | CVAR_USERINFO);
    qw_cl_noaim       = Cvar_Get("noaim", "1", CVAR_ARCHIVE | CVAR_USERINFO);
    qw_cl_spectator   = Cvar_Get("spectator", "0", CVAR_USERINFO);
    qw_cl_password    = Cvar_Get("password", "", 0);
    qw_cl_nopred      = Cvar_Get("cl_nopred", "0", 0);
    qw_cl_pushlatency = Cvar_Get("pushlatency", "-999", CVAR_ARCHIVE);
    qw_cl_noskins     = Cvar_Get("noskins", "0", CVAR_ARCHIVE);
    qw_cl_maxfps      = Cvar_Get("cl_maxfps", "77", CVAR_ARCHIVE);
    qw_cl_physfps     = Cvar_Get("cl_physfps", "77", CVAR_ARCHIVE);
    qw_cl_nolerp      = Cvar_Get("cl_nolerp", "0", 0);

    qw_cl_name->changed        = QW_CL_UserinfoCvarChanged;
    qw_cl_team->changed        = QW_CL_UserinfoCvarChanged;
    qw_cl_skin->changed        = QW_CL_UserinfoCvarChanged;
    qw_cl_topcolor->changed    = QW_CL_UserinfoCvarChanged;
    qw_cl_bottomcolor->changed = QW_CL_UserinfoCvarChanged;
    qw_cl_rate->changed        = QW_CL_UserinfoCvarChanged;
    qw_cl_msg->changed         = QW_CL_UserinfoCvarChanged;
    qw_cl_noaim->changed       = QW_CL_UserinfoCvarChanged;

    static const struct {
        const char *name;
        xcommand_t  func;
    } qw_cl_cmds[] = {
        { "fullserverinfo", QW_Cmd_FullServerInfo_f },
        { "skins",          QW_Cmd_Skins_f },
        { "cmd",            QW_Cmd_Cmd_f },
        { "changing",       QW_Cmd_Changing_f },
        { "reconnect",      QW_Cmd_Reconnect_f },
        { "setinfo",        QW_Cmd_SetInfo_f },
        { "userinfo",       QW_Cmd_SetInfo_f },
        { "users",          QW_Cmd_Users_f },
        { "color",          QW_Cmd_Color_f },
        { "download",       QW_Cmd_Download_f },
        { "ptrack",         QW_Cmd_Ptrack_f },
    };
    for (size_t i = 0; i < q_countof(qw_cl_cmds); i++) {
        Cmd_RemoveCommand(qw_cl_cmds[i].name);
        Cmd_AddCommand(qw_cl_cmds[i].name, qw_cl_cmds[i].func);
    }

    qw_cl.inited = true;
    QW_CL_UpdateUserinfoFromCvars(false);
}

void QW_CL_Shutdown(void)
{
    if (!qw_cl.inited) {
        return;
    }
    QW_CL_Disconnect();
    QW_CL_InvalidateAllSkins();
    qw_cl.inited = false;
}

#endif /* USE_CLIENT */
