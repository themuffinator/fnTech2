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
#include "q1/q1_client.h"
#include "q1/q1_model.h"
#include "q1/q1_server.h"
#include "q1/q1_wad.h"
#include "client/client.h"
#include "client/enhanced_effects.h"
#include "client/gamepad.h"
#include "client/liquid_splash.h"
#include "client/sound/sound.h"
#include "renderer/material.h"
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

#define HW_STAT_ITEMS           15
#define HW_MAX_CLIENT_MISSILES  64

typedef enum {
    HW_CA_DISCONNECTED = 0,
    HW_CA_DEMOSTART    = 1,
    HW_CA_CONNECTED    = 2,
    HW_CA_ONSERVER     = 3,
    HW_CA_ACTIVE       = 4,
} hw_connstate_t;

typedef struct {
    hw_usercmd_t            cmd;
    double                  senttime;
    double                  receivedtime;
    int                     delta_sequence;
    bool                    invalid;
    hw_player_state_t       playerstate[HW_MAX_CLIENTS];
    hw_packet_entities_t    packet_entities;
} hw_cl_frame_t;

typedef struct {
    vec3_t      origin;
    vec3_t      angles;
    int         type;       /* 1=ice mace, 2=magic missile, 3=raven, 4=raven2 */
    int         frame;
} hw_cl_missile_t;

static struct {
    bool                inited;
    hw_connstate_t      state;
    int                 protocol;
    double              realtime;
    double              time;
    double              connect_time;
    int                 servercount;
    char                servername[256];
    qw_netadr_t         server_addr;
    hw_netchan_t        netchan;

    char                userinfo[HW_MAX_INFO_STRING];
    char                serverinfo[HW_MAX_SERVERINFO_STRING];
    char                gamedir[64];
    char                mapname[64];

    int                 playernum;
    bool                spectator;
    int                 spec_track;
    int                 validsequence;
    int                 parsecount;
    int                 oldparsecount;

    qw_movevars_t       movevars;
    float               entgravity;
    float               maxspeed;
    float               hasted;
    int                 movetype;
    double              teleport_time;
    byte                viewent_drawflags;

    hw_player_info_t    players[HW_MAX_CLIENTS];
    hw_siege_state_t    siege;
    hw_entity_state_t   baselines[HW_MAX_WIRE_EDICTS];
    hw_cl_frame_t       frames[HW_UPDATE_BACKUP];

    /* Client-side predicted state */
    vec3_t              simorg;
    vec3_t              simvel;
    vec3_t              simangles;
    int                 onground;
    int                 waterlevel;
    bool                crouched;
    bool                sim_valid;

    /* Precache indices */
    int                 player_model_idx[HW_MAX_PLAYER_CLASS];
    int                 ball_model_idx;
    int                 raven_model_idx;
    int                 raven2_model_idx;
    int                 num_missiles;
    hw_cl_missile_t     missiles[HW_MAX_CLIENT_MISSILES];

    /* Sound/model list accumulation during signon */
    int                 num_sound_names;
    int                 num_model_names;

    /* Active download */
    qhandle_t           download_file;
    char                download_name[MAX_QPATH];
    char                download_temp[MAX_QPATH];

    /* Demo recording (.qwd) */
    bool                demorecording;
    qhandle_t           demorec_file;
    char                demorec_name[MAX_QPATH];

    /* Demo playback (.qwd) */
    bool                demoplayback;
    bool                timedemo;
    bool                demo_paused;
    double              demo_speed;
    qhandle_t           demoplay_file;
    int64_t             demo_file_size;
    int64_t             demo_file_pos;
    double              demo_time;
    double              demo_next_time;
    bool                demo_time_inited;
    bool                demo_have_pending_hdr;
    int                 demo_pending_type;
    double              td_start_time;
    int                 td_start_frames;

    /* Input command rate pacing */
    double              last_cmd_time;
    int                 movemessages;
} hw_cl;

/* HexenWorld client cvars */
static cvar_t *hw_cl_name;
static cvar_t *hw_cl_team;
static cvar_t *hw_cl_skin;
static cvar_t *hw_cl_topcolor;
static cvar_t *hw_cl_bottomcolor;
static cvar_t *hw_cl_playerclass;
static cvar_t *hw_cl_rate;
static cvar_t *hw_cl_msg;
static cvar_t *hw_cl_spectator;
static cvar_t *hw_cl_password;
static cvar_t *hw_cl_nopred;
static cvar_t *hw_cl_nodelta;
static cvar_t *hw_cl_maxfps;
static cvar_t *hw_cl_talksounds;

static void HW_CL_ParseServerMessage(sizebuf_t *msg);

/* =========================================================================
 * Userinfo Management
 * ========================================================================= */

static void HW_CL_UpdateUserinfoFromCvars(bool notify_server)
{
    if (!hw_cl.inited) return;

    const char *name   = hw_cl_name        ? hw_cl_name->string        : "player";
    const char *team   = hw_cl_team        ? hw_cl_team->string        : "";
    const char *skin   = hw_cl_skin        ? hw_cl_skin->string        : "";
    const char *top    = hw_cl_topcolor    ? hw_cl_topcolor->string    : "0";
    const char *bot    = hw_cl_bottomcolor ? hw_cl_bottomcolor->string : "0";
    const char *pclass = hw_cl_playerclass ? hw_cl_playerclass->string : "1";
    const char *rate   = hw_cl_rate        ? hw_cl_rate->string        : "10000";
    const char *msg    = hw_cl_msg         ? hw_cl_msg->string         : "1";

    QW_Info_SetValueForKey(hw_cl.userinfo, "name", name, sizeof(hw_cl.userinfo));
    QW_Info_SetValueForKey(hw_cl.userinfo, "team", team, sizeof(hw_cl.userinfo));
    QW_Info_SetValueForKey(hw_cl.userinfo, "skin", skin, sizeof(hw_cl.userinfo));
    QW_Info_SetValueForKey(hw_cl.userinfo, "topcolor", top, sizeof(hw_cl.userinfo));
    QW_Info_SetValueForKey(hw_cl.userinfo, "bottomcolor", bot, sizeof(hw_cl.userinfo));
    QW_Info_SetValueForKey(hw_cl.userinfo, "playerclass", pclass, sizeof(hw_cl.userinfo));
    QW_Info_SetValueForKey(hw_cl.userinfo, "rate", rate, sizeof(hw_cl.userinfo));
    QW_Info_SetValueForKey(hw_cl.userinfo, "msg", msg, sizeof(hw_cl.userinfo));
    /* Advertise Protocol 26 chunked modellist/soundlist capability */
    QW_Info_SetValueForStarKey(hw_cl.userinfo, "*cap", "c", sizeof(hw_cl.userinfo));

    if (hw_cl_spectator && hw_cl_spectator->string[0] && strcmp(hw_cl_spectator->string, "0") != 0) {
        QW_Info_SetValueForKey(hw_cl.userinfo, "spectator", hw_cl_spectator->string, sizeof(hw_cl.userinfo));
    } else {
        QW_Info_RemoveKey(hw_cl.userinfo, "spectator");
    }
    if (hw_cl_password && hw_cl_password->string[0]) {
        QW_Info_SetValueForKey(hw_cl.userinfo, "password", hw_cl_password->string, sizeof(hw_cl.userinfo));
    } else {
        QW_Info_RemoveKey(hw_cl.userinfo, "password");
    }

    if (notify_server && hw_cl.state >= HW_CA_CONNECTED && !hw_cl.demoplayback) {
        static const char *const keys[] = {
            "name", "team", "skin", "topcolor", "bottomcolor", "playerclass", "rate", "msg"
        };
        for (size_t i = 0; i < q_countof(keys); i++) {
            const char *v = QW_Info_ValueForKey(hw_cl.userinfo, keys[i]);
            SZ_WriteByte(&hw_cl.netchan.message, HW_CLC_STRINGCMD);
            SZ_WriteString(&hw_cl.netchan.message, va("setinfo \"%s\" \"%s\"", keys[i], v));
        }
    }
}

static void HW_CL_UserinfoCvarChanged(cvar_t *self)
{
    if (!hw_cl.inited || !self) return;
    QW_Info_SetValueForKey(hw_cl.userinfo, self->name, self->string, sizeof(hw_cl.userinfo));
    if (hw_cl.state >= HW_CA_CONNECTED && !hw_cl.demoplayback) {
        SZ_WriteByte(&hw_cl.netchan.message, HW_CLC_STRINGCMD);
        SZ_WriteString(&hw_cl.netchan.message, va("setinfo \"%s\" \"%s\"", self->name, self->string));
    }
}

static void HW_CL_PlayerClassCvarChanged(cvar_t *self)
{
    if (!hw_cl.inited || !self) return;
    int pc = Q_clip(self->integer, 1, HW_MAX_PLAYER_CLASS);
    QW_Info_SetValueForKey(hw_cl.userinfo, "playerclass", va("%d", pc), sizeof(hw_cl.userinfo));
    if (hw_cl.state >= HW_CA_CONNECTED && !hw_cl.demoplayback) {
        SZ_WriteByte(&hw_cl.netchan.message, HW_CLC_STRINGCMD);
        SZ_WriteString(&hw_cl.netchan.message, va("playerclass %d", pc));
    }
}

/* =========================================================================
 * Clear State & Disconnect
 * ========================================================================= */

static void HW_CL_ClearLevelState(void)
{
    S_StopAllSounds();
    H2_CL_ClearEffects();
    Q1_CL_ClearState();

    memset(hw_cl.baselines, 0, sizeof(hw_cl.baselines));
    memset(hw_cl.frames, 0, sizeof(hw_cl.frames));
    memset(hw_cl.players, 0, sizeof(hw_cl.players));
    memset(&hw_cl.siege, 0, sizeof(hw_cl.siege));
    hw_cl.siege.keyholder = -1;
    hw_cl.siege.doc = -1;

    for (int i = 0; i < HW_MAX_PLAYER_CLASS; i++) {
        hw_cl.player_model_idx[i] = -1;
    }
    hw_cl.ball_model_idx = -1;
    hw_cl.raven_model_idx = -1;
    hw_cl.raven2_model_idx = -1;
    hw_cl.num_missiles = 0;
    hw_cl.num_sound_names = 0;
    hw_cl.num_model_names = 0;
    hw_cl.validsequence = 0;
    hw_cl.parsecount = 0;
    hw_cl.oldparsecount = 0;
    hw_cl.sim_valid = false;
    hw_cl.hasted = 1.0f;
    hw_cl.movetype = Q1_MOVETYPE_WALK;
    hw_cl.teleport_time = 0.0;
    hw_cl.viewent_drawflags = 0;
    hw_cl.movemessages = 0;
    SZ_Clear(&hw_cl.netchan.message);
}

/* =========================================================================
 * HexenWorld .qwd Demo Recording & Playback
 * ========================================================================= */

static void HW_CL_WriteDemoCmd(const hw_usercmd_t *cmd)
{
    if (!hw_cl.demorecording || !hw_cl.demorec_file) return;
    byte buf[5 + HW_DEMO_USERCMD_BYTES + 12];
    union { float f; uint32_t u; } t;
    t.f = (float)hw_cl.realtime;
    WL32(buf, t.u);
    buf[4] = HW_DEM_CMD;
    HW_WriteDemoUsercmd(buf + 5, cmd);
    for (int i = 0; i < 3; i++) {
        t.f = hw_cl.simangles[i];
        WL32(buf + 5 + HW_DEMO_USERCMD_BYTES + i * 4, t.u);
    }
    FS_Write(buf, sizeof(buf), hw_cl.demorec_file);
}

static void HW_CL_WriteDemoMessage(const sizebuf_t *msg)
{
    if (!hw_cl.demorecording || !hw_cl.demorec_file || !msg || msg->cursize == 0) return;
    byte hdr[9];
    union { float f; uint32_t u; } t;
    t.f = (float)hw_cl.realtime;
    WL32(hdr, t.u);
    hdr[4] = HW_DEM_READ;
    WL32(hdr + 5, (uint32_t)msg->cursize);
    FS_Write(hdr, sizeof(hdr), hw_cl.demorec_file);
    FS_Write(msg->data, msg->cursize, hw_cl.demorec_file);
}

void HW_CL_RecordDemo(const char *name)
{
    if (!name || !name[0]) {
        Com_Printf("Usage: record <demoname>\n");
        return;
    }
    if (hw_cl.state < HW_CA_ONSERVER || hw_cl.demoplayback) {
        Com_Printf("You must be connected to a HexenWorld server to record.\n");
        return;
    }
    if (hw_cl.demorecording) {
        HW_CL_StopDemo();
    }

    if (strstr(name, "..") || strchr(name, ':') || strchr(name, '\\') || name[0] == '/') {
        Com_EPrintf("HW record: invalid demo name '%s'\n", name);
        return;
    }

    char path[MAX_QPATH];
    if (Q_stristr(name, ".qwd")) {
        if (Q_strlcpy(path, name, sizeof(path)) >= sizeof(path)) {
            Com_EPrintf("HW record: demo name too long '%s'\n", name);
            return;
        }
    } else if (Q_snprintf(path, sizeof(path), "%s.qwd", name) >= sizeof(path)) {
        Com_EPrintf("HW record: demo name too long '%s'\n", name);
        return;
    }

    qhandle_t f = 0;
    FS_OpenFile(path, &f, FS_MODE_WRITE);
    if (!f) {
        Com_EPrintf("HW record: couldn't open '%s' for writing\n", path);
        return;
    }

    hw_cl.demorec_file = f;
    hw_cl.demorecording = true;
    Q_strlcpy(hw_cl.demorec_name, path, sizeof(hw_cl.demorec_name));

    /* Write synthetic signon header so the .qwd is self-contained for standalone playback */
    byte init_buf[HW_MAX_MSGLEN];
    sizebuf_t sb;
    SZ_InitWrite(&sb, init_buf, sizeof(init_buf));

    SZ_WriteByte(&sb, HW_SVC_SERVERDATA);
    SZ_WriteLong(&sb, hw_cl.protocol ? hw_cl.protocol : HW_PROTOCOL_VERSION);
    SZ_WriteLong(&sb, hw_cl.servercount);
    SZ_WriteString(&sb, hw_cl.gamedir[0] ? hw_cl.gamedir : "hw");
    SZ_WriteByte(&sb, hw_cl.playernum | (hw_cl.spectator ? 128 : 0));
    SZ_WriteString(&sb, q1_cl.levelname[0] ? q1_cl.levelname : hw_cl.mapname);
    Q1_MSG_WriteFloat(&sb, hw_cl.movevars.gravity);
    Q1_MSG_WriteFloat(&sb, hw_cl.movevars.stopspeed);
    Q1_MSG_WriteFloat(&sb, hw_cl.movevars.maxspeed);
    Q1_MSG_WriteFloat(&sb, hw_cl.movevars.spectatormaxspeed);
    Q1_MSG_WriteFloat(&sb, hw_cl.movevars.accelerate);
    Q1_MSG_WriteFloat(&sb, hw_cl.movevars.airaccelerate);
    Q1_MSG_WriteFloat(&sb, hw_cl.movevars.wateraccelerate);
    Q1_MSG_WriteFloat(&sb, hw_cl.movevars.friction);
    Q1_MSG_WriteFloat(&sb, hw_cl.movevars.waterfriction);
    Q1_MSG_WriteFloat(&sb, hw_cl.movevars.entgravity);
    SZ_WriteByte(&sb, HW_SVC_STUFFTEXT);
    SZ_WriteString(&sb, va("fullserverinfo \"%s\"\n", hw_cl.serverinfo));
    HW_CL_WriteDemoMessage(&sb);

    /* Soundlist (chunked to stay well under HW_MAX_MSGLEN on extended protocol;
     * legacy protocols < HW_PROTOCOL_VERSION_EXT carry a single unchunked list) */
    const uint32_t list_limit = (hw_cl.protocol >= HW_PROTOCOL_VERSION_EXT)
        ? 900u : (uint32_t)(sizeof(init_buf) - 16u);
    int sidx = 0;
    while (1 + sidx < HW_MAX_SOUNDS && q1_cl.sound_names[1 + sidx][0]) {
        SZ_Clear(&sb);
        SZ_WriteByte(&sb, HW_SVC_SOUNDLIST);
        if (hw_cl.protocol >= HW_PROTOCOL_VERSION_EXT) SZ_WriteLong(&sb, sidx);
        while (1 + sidx < HW_MAX_SOUNDS && q1_cl.sound_names[1 + sidx][0] && sb.cursize < list_limit) {
            SZ_WriteString(&sb, q1_cl.sound_names[1 + sidx]);
            sidx++;
        }
        SZ_WriteByte(&sb, 0);
        int next_s = (1 + sidx < HW_MAX_SOUNDS && q1_cl.sound_names[1 + sidx][0]) ? sidx : 0;
        if (hw_cl.protocol >= HW_PROTOCOL_VERSION_EXT) SZ_WriteLong(&sb, next_s);
        HW_CL_WriteDemoMessage(&sb);
        if (hw_cl.protocol < HW_PROTOCOL_VERSION_EXT) break;
    }

    /* Modellist (chunked to stay well under HW_MAX_MSGLEN on extended protocol) */
    int midx = 0;
    while (1 + midx < HW_MAX_MODELS && q1_cl.model_names[1 + midx][0]) {
        SZ_Clear(&sb);
        SZ_WriteByte(&sb, HW_SVC_MODELLIST);
        if (hw_cl.protocol >= HW_PROTOCOL_VERSION_EXT) SZ_WriteLong(&sb, midx);
        while (1 + midx < HW_MAX_MODELS && q1_cl.model_names[1 + midx][0] && sb.cursize < list_limit) {
            SZ_WriteString(&sb, q1_cl.model_names[1 + midx]);
            midx++;
        }
        SZ_WriteByte(&sb, 0);
        int next_m = (1 + midx < HW_MAX_MODELS && q1_cl.model_names[1 + midx][0]) ? midx : 0;
        if (hw_cl.protocol >= HW_PROTOCOL_VERSION_EXT) SZ_WriteLong(&sb, next_m);
        HW_CL_WriteDemoMessage(&sb);
        if (hw_cl.protocol < HW_PROTOCOL_VERSION_EXT) break;
    }

    /* Roster + baselines + active trigger */
    SZ_Clear(&sb);
    for (int i = 0; i < HW_MAX_CLIENTS; i++) {
        if (!hw_cl.players[i].name[0]) continue;
        size_t need = 16u + strlen(hw_cl.players[i].userinfo) + 1u;
        if (sb.cursize > 0 && sb.cursize + need > HW_MAX_DATAGRAM) {
            HW_CL_WriteDemoMessage(&sb);
            SZ_Clear(&sb);
        }
        SZ_WriteByte(&sb, HW_SVC_UPDATEDMINFO);
        SZ_WriteByte(&sb, i);
        SZ_WriteShort(&sb, hw_cl.players[i].frags);
        SZ_WriteByte(&sb, ((hw_cl.players[i].playerclass & 7) << 5) | (hw_cl.players[i].level & 31));
        SZ_WriteByte(&sb, HW_SVC_UPDATEPING);
        SZ_WriteByte(&sb, i);
        SZ_WriteShort(&sb, hw_cl.players[i].ping);
        SZ_WriteByte(&sb, HW_SVC_UPDATEUSERINFO);
        SZ_WriteByte(&sb, i);
        SZ_WriteLong(&sb, hw_cl.players[i].userid);
        SZ_WriteString(&sb, hw_cl.players[i].userinfo);
    }
    if (sb.cursize > 0) {
        HW_CL_WriteDemoMessage(&sb);
        SZ_Clear(&sb);
    }
    if (hw_cl.siege.active) {
        SZ_WriteByte(&sb, HW_SVC_UPDATESIEGEINFO);
        SZ_WriteByte(&sb, hw_cl.siege.timelimit_sec / 60);
        SZ_WriteByte(&sb, hw_cl.siege.fraglimit);
        SZ_WriteByte(&sb, HW_SVC_UPDATESIEGELOSSES);
        SZ_WriteByte(&sb, hw_cl.siege.def_losses);
        SZ_WriteByte(&sb, hw_cl.siege.att_losses);
        SZ_WriteByte(&sb, HW_SVC_TIME);
        Q1_MSG_WriteFloat(&sb, (float)(hw_cl.time + hw_cl.siege.server_time_offset));
        for (int i = 0; i < HW_MAX_CLIENTS; i++) {
            if (hw_cl.players[i].siege_team) {
                SZ_WriteByte(&sb, HW_SVC_UPDATESIEGETEAM);
                SZ_WriteByte(&sb, i);
                SZ_WriteByte(&sb, hw_cl.players[i].siege_team);
            }
        }
        HW_CL_WriteDemoMessage(&sb);
        SZ_Clear(&sb);
    }
    /* Current player HUD/RPG inventory snapshot so playback starts with live stats */
    {
        uint32_t sc1 = HW_SC1_HEALTH | HW_SC1_LEVEL | HW_SC1_INTELLIGENCE | HW_SC1_WISDOM |
                       HW_SC1_STRENGTH | HW_SC1_DEXTERITY | HW_SC1_BLUEMANA | HW_SC1_GREENMANA |
                       HW_SC1_EXPERIENCE | HW_SC1_MOVETYPE;
        for (int i = 0; i < H2_NUM_ARTIFACTS; i++) {
            if (q1_cl.stats[H2_STAT_CNT_FIRST + i] > 0) {
                sc1 |= (HW_SC1_CNT_TORCH << i);
            }
        }
        uint32_t sc2 = HW_SC2_AMULET | HW_SC2_BRACER | HW_SC2_BREASTPLATE | HW_SC2_HELMET |
                       HW_SC2_MAXHEALTH | HW_SC2_MAXMANA;
        int test = 0;
        if (sc1 & 0x000000ffu) test |= 1;
        if (sc1 & 0x0000ff00u) test |= 2;
        if (sc1 & 0x00ff0000u) test |= 4;
        if (sc1 & 0xff000000u) test |= 8;
        if (sc2 & 0x000000ffu) test |= 16;
        if (sc2 & 0x0000ff00u) test |= 32;
        if (sc2 & 0x00ff0000u) test |= 64;
        if (sc2 & 0xff000000u) test |= 128;

        SZ_WriteByte(&sb, HW_SVC_UPDATE_INV);
        SZ_WriteByte(&sb, test);
        if (test & 1)   SZ_WriteByte(&sb, (int)(sc1 & 0xffu));
        if (test & 2)   SZ_WriteByte(&sb, (int)((sc1 >> 8) & 0xffu));
        if (test & 4)   SZ_WriteByte(&sb, (int)((sc1 >> 16) & 0xffu));
        if (test & 8)   SZ_WriteByte(&sb, (int)((sc1 >> 24) & 0xffu));
        if (test & 16)  SZ_WriteByte(&sb, (int)(sc2 & 0xffu));
        if (test & 32)  SZ_WriteByte(&sb, (int)((sc2 >> 8) & 0xffu));
        if (test & 64)  SZ_WriteByte(&sb, (int)((sc2 >> 16) & 0xffu));
        if (test & 128) SZ_WriteByte(&sb, (int)((sc2 >> 24) & 0xffu));

        SZ_WriteShort(&sb, q1_cl.stats[Q1_STAT_HEALTH]);
        SZ_WriteByte(&sb, q1_cl.stats[H2_STAT_LEVEL] & 0xff);
        SZ_WriteByte(&sb, q1_cl.stats[H2_STAT_INTELLIGENCE] & 0xff);
        SZ_WriteByte(&sb, q1_cl.stats[H2_STAT_WISDOM] & 0xff);
        SZ_WriteByte(&sb, q1_cl.stats[H2_STAT_STRENGTH] & 0xff);
        SZ_WriteByte(&sb, q1_cl.stats[H2_STAT_DEXTERITY] & 0xff);
        SZ_WriteByte(&sb, q1_cl.stats[H2_STAT_BLUEMANA] & 0xff);
        SZ_WriteByte(&sb, q1_cl.stats[H2_STAT_GREENMANA] & 0xff);
        SZ_WriteLong(&sb, q1_cl.stats[H2_STAT_EXPERIENCE]);
        for (int i = 0; i < H2_NUM_ARTIFACTS; i++) {
            if (sc1 & (HW_SC1_CNT_TORCH << i)) {
                SZ_WriteByte(&sb, q1_cl.stats[H2_STAT_CNT_FIRST + i] & 0xff);
            }
        }
        SZ_WriteByte(&sb, hw_cl.movetype & 0xff);
        SZ_WriteByte(&sb, q1_cl.stats[H2_STAT_ARMOUR2] & 0xff);
        SZ_WriteByte(&sb, q1_cl.stats[H2_STAT_ARMOUR4] & 0xff);
        SZ_WriteByte(&sb, q1_cl.stats[H2_STAT_ARMOUR3] & 0xff);
        SZ_WriteByte(&sb, q1_cl.stats[H2_STAT_ARMOUR1] & 0xff);
        SZ_WriteShort(&sb, q1_cl.stats[H2_STAT_MAXHEALTH] > 0 ? q1_cl.stats[H2_STAT_MAXHEALTH] : 100);
        SZ_WriteByte(&sb, (q1_cl.stats[H2_STAT_MAXMANA] > 0 ? q1_cl.stats[H2_STAT_MAXMANA] : 100) & 0xff);
    }
    HW_CL_WriteDemoMessage(&sb);

    /* Entity baselines so packetentities / deltapacketentities resolve cleanly */
    SZ_Clear(&sb);
    for (int e = 0; e < HW_MAX_WIRE_EDICTS; e++) {
        const hw_entity_state_t *b = &hw_cl.baselines[e];
        if (!b->modelindex) continue;
        if (sb.cursize > HW_MAX_DATAGRAM - 64) {
            HW_CL_WriteDemoMessage(&sb);
            SZ_Clear(&sb);
        }
        SZ_WriteByte(&sb, HW_SVC_SPAWNBASELINE);
        SZ_WriteShort(&sb, e);
        SZ_WriteShort(&sb, b->modelindex);
        SZ_WriteByte(&sb, b->frame & 0xff);
        SZ_WriteByte(&sb, b->colormap & 0xff);
        SZ_WriteByte(&sb, b->skinnum & 0xff);
        SZ_WriteByte(&sb, b->scale);
        SZ_WriteByte(&sb, b->drawflags);
        SZ_WriteByte(&sb, b->abslight);
        for (int k = 0; k < 3; k++) {
            Q1_MSG_WriteCoord(&sb, b->origin[k], 0);
            Q1_MSG_WriteAngle(&sb, b->angles[k], 0);
        }
    }
    SZ_WriteByte(&sb, HW_SVC_STUFFTEXT);
    SZ_WriteString(&sb, "skins\n");
    HW_CL_WriteDemoMessage(&sb);

    Com_Printf("Recording HexenWorld demo to %s\n", path);
}

void HW_CL_StopDemo(void)
{
    if (!hw_cl.demorecording) return;
    if (hw_cl.demorec_file) {
        FS_CloseFile(hw_cl.demorec_file);
        hw_cl.demorec_file = 0;
    }
    hw_cl.demorecording = false;
    Com_Printf("Completed HexenWorld demo '%s'\n", hw_cl.demorec_name);
}

void HW_CL_StopPlayback(void)
{
    if (!hw_cl.demoplayback) return;
    if (hw_cl.demoplay_file) {
        FS_CloseFile(hw_cl.demoplay_file);
        hw_cl.demoplay_file = 0;
    }
    if (hw_cl.timedemo && hw_cl.td_start_time > 0.0) {
        double elapsed = (double)Sys_Milliseconds() * 0.001 - hw_cl.td_start_time;
        int frames = (int)com_framenum - hw_cl.td_start_frames;
        if (elapsed > 0.001 && frames > 0) {
            Com_Printf("HexenWorld timedemo: %d frames in %.2f seconds (%.1f fps)\n",
                       frames, elapsed, (double)frames / elapsed);
        }
    }
    hw_cl.demoplayback = false;
    hw_cl.timedemo = false;
    hw_cl.demo_paused = false;
    hw_cl.demo_have_pending_hdr = false;
    hw_cl.state = HW_CA_DISCONNECTED;
    q1_cls.state = Q1_CA_DISCONNECTED;
    q1_cls.signon = 0;
    q1_cls.demoplayback = false;
    CL_Q1_SyncState(false, false, -1);
    Com_Printf("HexenWorld demo playback finished.\n");
}

void HW_CL_PlayDemo(const char *name, bool timedemo)
{
    if (!name || !name[0]) {
        Com_Printf("Usage: playdemo <demoname>\n");
        return;
    }
    HW_CL_Disconnect();

    char path[MAX_QPATH];
    qhandle_t f = 0;
    int64_t fsize = -1;

    if (Q_stristr(name, ".qwd")) {
        Q_strlcpy(path, name, sizeof(path));
        fsize = FS_OpenFile(path, &f, FS_MODE_READ);
    } else {
        Q_snprintf(path, sizeof(path), "%s.qwd", name);
        fsize = FS_OpenFile(path, &f, FS_MODE_READ);
        if (fsize < 0 || !f) {
            Q_snprintf(path, sizeof(path), "demos/%s.qwd", name);
            fsize = FS_OpenFile(path, &f, FS_MODE_READ);
        }
    }

    if (fsize <= 0 || !f) {
        if (f) FS_CloseFile(f);
        Com_EPrintf("HW playdemo: couldn't open '%s'\n", name);
        return;
    }

    /* Validate initial .qwd header before committing to playback */
    byte probe[5];
    if (FS_Read(probe, 5, f) != 5 || !HW_ParseDemoFrameHeader(probe, 5, NULL, NULL, NULL)) {
        FS_CloseFile(f);
        Com_EPrintf("HW playdemo: '%s' is not a valid HexenWorld .qwd demo\n", path);
        return;
    }
    FS_Seek(f, 0, SEEK_SET);

    HW_CL_ClearLevelState();
    hw_cl.demoplay_file = f;
    hw_cl.demo_file_size = fsize;
    hw_cl.demo_file_pos = 0;
    hw_cl.demoplayback = true;
    hw_cl.timedemo = timedemo;
    hw_cl.demo_paused = false;
    hw_cl.demo_speed = 1.0;
    hw_cl.demo_time = 0.0;
    hw_cl.demo_next_time = 0.0;
    hw_cl.demo_time_inited = false;
    hw_cl.demo_have_pending_hdr = false;
    hw_cl.state = HW_CA_DEMOSTART;
    q1_cls.state = Q1_CA_CONNECTED;
    q1_cls.demoplayback = true;
    hw_cl.td_start_time = 0.0;
    hw_cl.td_start_frames = 0;
    Com_Printf("Playing HexenWorld demo '%s'%s\n", path, timedemo ? " (timedemo)" : "");
}

bool HW_CL_IsDemoPlayback(void)  { return hw_cl.demoplayback; }
bool HW_CL_IsDemoRecording(void) { return hw_cl.demorecording; }

bool HW_CL_GetDemoBarInfo(float *out_progress, bool *out_paused, float *out_speed,
                          double *out_cur_time, double *out_total_time)
{
    if (!hw_cl.demoplayback || hw_cl.demo_file_size <= 0) {
        return false;
    }
    float prog = (float)((double)hw_cl.demo_file_pos / (double)hw_cl.demo_file_size);
    if (out_progress)   *out_progress   = Q_clipf(prog, 0.0f, 1.0f);
    if (out_paused)     *out_paused     = hw_cl.demo_paused;
    if (out_speed)      *out_speed      = (float)hw_cl.demo_speed;
    if (out_cur_time)   *out_cur_time   = hw_cl.demo_time;
    if (out_total_time) *out_total_time = (prog > 0.01f) ? (hw_cl.demo_time / prog) : 0.0;
    return true;
}

void HW_CL_DemoPauseToggle(void)
{
    if (hw_cl.demoplayback) hw_cl.demo_paused = !hw_cl.demo_paused;
}

static void HW_CL_ReadDemoPackets(void);

void HW_CL_DemoAdjustSpeed(bool faster)
{
    if (!hw_cl.demoplayback) return;
    double spd = (hw_cl.demo_speed > 0.0) ? hw_cl.demo_speed : 1.0;
    hw_cl.demo_speed = faster ? min(spd * 2.0, 8.0) : max(spd * 0.5, 0.25);
}

void HW_CL_DemoSetSpeed(double speed)
{
    if (!hw_cl.demoplayback) return;
    hw_cl.demo_speed = Q_clipf((float)speed, 0.05f, 16.0f);
}

double HW_CL_DemoGetSpeed(void)
{
    return (hw_cl.demo_speed > 0.0) ? hw_cl.demo_speed : 1.0;
}

bool HW_CL_DemoIsPaused(void)
{
    return hw_cl.demo_paused;
}

bool HW_CL_DemoSeek(double target_time)
{
    if (!hw_cl.demoplayback || !hw_cl.demoplay_file) {
        Com_Printf("Not playing a demo.\n");
        return false;
    }
    if (target_time < 0.0) target_time = 0.0;

    if (target_time < hw_cl.demo_time || hw_cl.state != HW_CA_ACTIVE) {
        if (FS_Seek(hw_cl.demoplay_file, 0, SEEK_SET) < 0)
            return false;
        CL_EnhancedFX_Clear();
        CL_LiquidSplash_Reset();
        Q1_CL_ClearState();
        memset(hw_cl.players, 0, sizeof(hw_cl.players));
        memset(hw_cl.baselines, 0, sizeof(hw_cl.baselines));
        memset(hw_cl.frames, 0, sizeof(hw_cl.frames));
        HW_Pmove_DefaultMovevars(&hw_cl.movevars);
        HW_Netchan_Setup(QW_NS_CLIENT, &hw_cl.netchan, NULL);
        hw_cl.demo_file_pos = 0;
        hw_cl.demo_time = 0.0;
        hw_cl.demo_next_time = 0.0;
        hw_cl.demo_time_inited = false;
        hw_cl.demo_have_pending_hdr = false;
        hw_cl.validsequence = 0;
        hw_cl.sim_valid = false;
        hw_cl.state = HW_CA_DEMOSTART;
    }

    hw_cl.demo_time = target_time;
    for (int iter = 0; iter < 1024 && hw_cl.demoplayback; iter++) {
        HW_CL_ReadDemoPackets();
        if (hw_cl.state == HW_CA_ACTIVE && hw_cl.demo_have_pending_hdr &&
            hw_cl.demo_next_time > hw_cl.demo_time) {
            break;
        }
    }

    if (hw_cl.demoplayback) {
        q1_cl.time = hw_cl.demo_time;
        q1_cl.oldtime = hw_cl.demo_time;
        S_StopAllSounds();
        return true;
    }
    return false;
}

bool HW_CL_DemoRewind(double delta_seconds)
{
    if (!hw_cl.demoplayback) {
        Com_Printf("Not playing a demo.\n");
        return false;
    }
    if (delta_seconds <= 0.0) delta_seconds = 5.0;
    double target = hw_cl.demo_time - delta_seconds;
    if (target < 0.0) target = 0.0;
    return HW_CL_DemoSeek(target);
}

void HW_CL_DemoStep(int delta_frames)
{
    if (!hw_cl.demoplayback || !delta_frames) return;
    hw_cl.demo_paused = true;
    double target = hw_cl.demo_time + (double)delta_frames * (1.0 / 72.0);
    if (target < 0.0) target = 0.0;
    HW_CL_DemoSeek(target);
}

void HW_CL_DemoSeekPercent(float percent)
{
    if (!hw_cl.demoplayback || hw_cl.demo_file_size <= 0) return;
    float p = Q_clipf(percent, 0.0f, 99.5f) * 0.01f;
    double prog = (double)hw_cl.demo_file_pos / (double)hw_cl.demo_file_size;
    if (prog > 0.01 && hw_cl.demo_time > 0.05) {
        double est_total = hw_cl.demo_time / prog;
        HW_CL_DemoSeek(est_total * (double)p);
    }
}

static bool HW_CL_DemoReadExact(void *dst, size_t n)
{
    if (!hw_cl.demoplay_file) return false;
    if (FS_Read(dst, n, hw_cl.demoplay_file) != (int)n) {
        return false;
    }
    hw_cl.demo_file_pos += (int64_t)n;
    return true;
}

static void HW_CL_ReadDemoPackets(void)
{
    if (!hw_cl.demoplayback || !hw_cl.demoplay_file) return;

    int safety = 0;
    while (hw_cl.demoplayback && ++safety < 256) {
        if (!hw_cl.demo_have_pending_hdr) {
            byte hdr[5];
            if (!HW_CL_DemoReadExact(hdr, 5)) {
                HW_CL_StopPlayback();
                return;
            }
            double t = 0.0;
            int type = 0;
            if (!HW_ParseDemoFrameHeader(hdr, 5, &t, &type, NULL)) {
                Com_EPrintf("HW playdemo: corrupt .qwd frame header\n");
                HW_CL_StopPlayback();
                return;
            }
            if (!hw_cl.demo_time_inited) {
                hw_cl.demo_time = t;
                hw_cl.demo_time_inited = true;
            }
            hw_cl.demo_next_time = t;
            hw_cl.demo_pending_type = type;
            hw_cl.demo_have_pending_hdr = true;
        }

        if (!hw_cl.timedemo && hw_cl.state == HW_CA_ACTIVE && hw_cl.demo_next_time > hw_cl.demo_time) {
            break;
        }

        hw_cl.demo_have_pending_hdr = false;
        int type = hw_cl.demo_pending_type;

        if (type == HW_DEM_CMD) {
            byte raw[HW_DEMO_USERCMD_BYTES + 12];
            if (!HW_CL_DemoReadExact(raw, sizeof(raw))) {
                HW_CL_StopPlayback();
                return;
            }
            hw_usercmd_t ucmd;
            HW_ReadDemoUsercmd(raw, &ucmd);
            for (int i = 0; i < 3; i++) {
                uint32_t a = RL32(raw + HW_DEMO_USERCMD_BYTES + i * 4);
                memcpy(&hw_cl.simangles[i], &a, 4);
            }
            VectorCopy(hw_cl.simangles, q1_cl.viewangles);
        } else if (type == HW_DEM_SET) {
            byte seqs[8];
            if (!HW_CL_DemoReadExact(seqs, 8)) {
                HW_CL_StopPlayback();
                return;
            }
            hw_cl.netchan.outgoing_sequence = (int)RL32(seqs);
            hw_cl.netchan.incoming_sequence = (int)RL32(seqs + 4);
        } else if (type == HW_DEM_READ) {
            byte len_raw[4];
            if (!HW_CL_DemoReadExact(len_raw, 4)) {
                HW_CL_StopPlayback();
                return;
            }
            uint32_t msglen = RL32(len_raw);
            if (msglen == 0 || msglen > HW_MAX_MSGLEN) {
                Com_EPrintf("HW playdemo: invalid packet size %u\n", msglen);
                HW_CL_StopPlayback();
                return;
            }
            byte pkt[HW_MAX_MSGLEN];
            if (!HW_CL_DemoReadExact(pkt, msglen)) {
                HW_CL_StopPlayback();
                return;
            }
            sizebuf_t msg;
            SZ_InitRead(&msg, pkt, msglen);

            hw_cl.netchan.incoming_sequence++;
            hw_cl.oldparsecount = hw_cl.parsecount;
            hw_cl.parsecount = hw_cl.netchan.incoming_sequence;
            hw_cl.frames[hw_cl.parsecount & HW_UPDATE_MASK].receivedtime = hw_cl.realtime;
            HW_CL_ParseServerMessage(&msg);
            if (hw_cl.timedemo && hw_cl.state == HW_CA_ACTIVE && hw_cl.td_start_time == 0.0) {
                hw_cl.td_start_time = (double)Sys_Milliseconds() * 0.001;
                hw_cl.td_start_frames = (int)com_framenum;
            }
        }
    }
}

/* =========================================================================
 * Server Message Parsing (Protocol 24 / 25 / 26)
 * ========================================================================= */

static void HW_CL_ParseServerData(sizebuf_t *msg)
{
    HW_CL_ClearLevelState();

    int proto = SZ_ReadLong(msg);
    if (proto != HW_OLD_PROTOCOL_VERSION &&
        proto != HW_PROTOCOL_VERSION &&
        proto != HW_PROTOCOL_VERSION_EXT) {
        Com_EPrintf("HexenWorld: server returned unsupported protocol %d\n", proto);
        HW_CL_Disconnect();
        return;
    }

    hw_cl.protocol = proto;
    hw_cl.servercount = SZ_ReadLong(msg);
    Q1_MSG_ReadString(msg, hw_cl.gamedir, sizeof(hw_cl.gamedir));

    int slot = SZ_ReadByte(msg);
    hw_cl.spectator = (slot & 128) != 0;
    hw_cl.playernum = slot & 127;
    if (hw_cl.playernum >= HW_MAX_CLIENTS) hw_cl.playernum = 0;

    Q1_MSG_ReadString(msg, q1_cl.levelname, sizeof(q1_cl.levelname));
    q1_cl.protocol = proto;
    q1_cl.maxclients = HW_MAX_CLIENTS;
    q1_cl.gametype = Q1_GAME_DEATHMATCH;
    q1_cl.viewentity = hw_cl.playernum + 1;
    q1_cl.viewheight = 50.0f;

    if (proto >= HW_PROTOCOL_VERSION) {
        hw_cl.movevars.gravity           = Q1_MSG_ReadFloat(msg);
        hw_cl.movevars.stopspeed         = Q1_MSG_ReadFloat(msg);
        hw_cl.movevars.maxspeed          = Q1_MSG_ReadFloat(msg);
        hw_cl.movevars.spectatormaxspeed = Q1_MSG_ReadFloat(msg);
        hw_cl.movevars.accelerate        = Q1_MSG_ReadFloat(msg);
        hw_cl.movevars.airaccelerate     = Q1_MSG_ReadFloat(msg);
        hw_cl.movevars.wateraccelerate   = Q1_MSG_ReadFloat(msg);
        hw_cl.movevars.friction          = Q1_MSG_ReadFloat(msg);
        hw_cl.movevars.waterfriction     = Q1_MSG_ReadFloat(msg);
        hw_cl.movevars.entgravity        = Q1_MSG_ReadFloat(msg);
    } else {
        HW_Pmove_DefaultMovevars(&hw_cl.movevars);
    }
    hw_cl.entgravity = hw_cl.movevars.entgravity;
    hw_cl.maxspeed   = hw_cl.movevars.maxspeed;

    hw_cl.state = HW_CA_ONSERVER;
    q1_cls.state = Q1_CA_CONNECTED;
    q1_cls.signon = 1;
    Com_Printf("HexenWorld serverdata: protocol %d, map \"%s\" (slot %d%s)\n",
               proto, q1_cl.levelname, hw_cl.playernum,
               hw_cl.spectator ? ", spectator" : "");

    if (!hw_cl.demoplayback) {
        SZ_WriteByte(&hw_cl.netchan.message, HW_CLC_STRINGCMD);
        if (proto >= HW_PROTOCOL_VERSION_EXT) {
            SZ_WriteString(&hw_cl.netchan.message, va("soundlist %i 0", hw_cl.servercount));
        } else {
            SZ_WriteString(&hw_cl.netchan.message, va("soundlist %i", hw_cl.servercount));
        }
    }
}

static void HW_CL_ParseSoundlist(sizebuf_t *msg)
{
    int start = 0;
    if (hw_cl.protocol >= HW_PROTOCOL_VERSION_EXT) {
        start = SZ_ReadLong(msg);
        if (start < 0 || start >= HW_MAX_SOUNDS - 1) start = 0;
    }

    int n = start;
    char str[MAX_QPATH];
    while (msg->readcount < msg->cursize) {
        Q1_MSG_ReadString(msg, str, sizeof(str));
        if (!str[0]) break;
        n++;
        if (n < HW_MAX_SOUNDS) {
            Q_strlcpy(q1_cl.sound_names[n], str, sizeof(q1_cl.sound_names[n]));
            if (n > hw_cl.num_sound_names) hw_cl.num_sound_names = n;
        }
    }

    int next = 0;
    if (hw_cl.protocol >= HW_PROTOCOL_VERSION_EXT) {
        next = SZ_ReadLong(msg);
    }

    if (next > 0 && !hw_cl.demoplayback) {
        SZ_WriteByte(&hw_cl.netchan.message, HW_CLC_STRINGCMD);
        SZ_WriteString(&hw_cl.netchan.message, va("soundlist %i %i", hw_cl.servercount, next));
        return;
    }

    if (!hw_cl.demoplayback) {
        SZ_WriteByte(&hw_cl.netchan.message, HW_CLC_STRINGCMD);
        if (hw_cl.protocol >= HW_PROTOCOL_VERSION_EXT) {
            SZ_WriteString(&hw_cl.netchan.message, va("modellist %i 0", hw_cl.servercount));
        } else {
            SZ_WriteString(&hw_cl.netchan.message, va("modellist %i", hw_cl.servercount));
        }
    }
}

static void HW_CL_ParseModellist(sizebuf_t *msg)
{
    int start = 0;
    if (hw_cl.protocol >= HW_PROTOCOL_VERSION_EXT) {
        start = SZ_ReadLong(msg);
        if (start < 0 || start >= HW_MAX_MODELS - 1) start = 0;
    }

    int n = start;
    char str[MAX_QPATH];
    while (msg->readcount < msg->cursize) {
        Q1_MSG_ReadString(msg, str, sizeof(str));
        if (!str[0]) break;
        n++;
        if (n < HW_MAX_MODELS) {
            Q_strlcpy(q1_cl.model_names[n], str, sizeof(q1_cl.model_names[n]));
            if (n > hw_cl.num_model_names) hw_cl.num_model_names = n;
        }
    }

    int next = 0;
    if (hw_cl.protocol >= HW_PROTOCOL_VERSION_EXT) {
        next = SZ_ReadLong(msg);
    }

    if (next > 0 && !hw_cl.demoplayback) {
        SZ_WriteByte(&hw_cl.netchan.message, HW_CLC_STRINGCMD);
        SZ_WriteString(&hw_cl.netchan.message, va("modellist %i %i", hw_cl.servercount, next));
        return;
    }

    if (!q1_cl.model_names[1][0]) {
        Com_EPrintf("HW_CL: server sent empty modellist\n");
        HW_CL_Disconnect();
        return;
    }

    /* Extract bare map name */
    const char *m1 = q1_cl.model_names[1];
    if (!Q_strncasecmp(m1, "maps/", 5)) m1 += 5;
    COM_StripExtension(hw_cl.mapname, m1, sizeof(hw_cl.mapname));

    H2_Strings_Init();
    Q1_CL_ReloadMapMedia();
    if (!q1_cl.worldmodel) {
        Com_EPrintf("HW_CL: failed to load world map '%s'\n", q1_cl.model_names[1]);
        HW_CL_Disconnect();
        return;
    }

    static const char *const kClassModels[HW_MAX_PLAYER_CLASS] = {
        "models/paladin.mdl",
        "models/crusader.mdl",
        "models/necro.mdl",
        "models/assassin.mdl",
        "models/succubus.mdl",
        "models/hank.mdl"
    };

    for (int i = 2; i <= hw_cl.num_model_names && i < HW_MAX_MODELS; i++) {
        const char *mname = q1_cl.model_names[i];
        if (!mname[0] || mname[0] == '*') continue;
        for (int k = 0; k < HW_MAX_PLAYER_CLASS; k++) {
            if (!Q_stricmp(mname, kClassModels[k])) {
                hw_cl.player_model_idx[k] = i;
            }
        }
        if (!Q_stricmp(mname, "models/ball.mdl"))    hw_cl.ball_model_idx   = i;
        if (!Q_stricmp(mname, "models/ravproj.mdl")) hw_cl.raven_model_idx  = i;
        if (!Q_stricmp(mname, "models/vindsht1.mdl")) hw_cl.raven2_model_idx = i;
    }

    H2_Sbar_RegisterMedia();

    if (hw_cl.demoplayback) {
        hw_cl.state = HW_CA_ACTIVE;
        q1_cls.state = Q1_CA_CONNECTED;
        q1_cls.signon = Q1_SIGNONS;
        q1_cl.mapname_banner_time = 2.5;
        CL_Q1_SyncState(true, true, hw_cl.playernum);
        Con_Close(true);
        Q1_Menu_Close();
        H2_Menu_Close();
        SCR_EndLoadingPlaque();
        return;
    }

    SZ_WriteByte(&hw_cl.netchan.message, HW_CLC_STRINGCMD);
    SZ_WriteString(&hw_cl.netchan.message, va("prespawn %i", hw_cl.servercount));
}

static inline byte HW_ScaleToQ1(byte hw_scale)
{
    if (hw_scale == 0) {
        return Q1_ENTSCALE_DEFAULT;
    }
    int v = ((int)hw_scale * 16 + 50) / 100;
    return (byte)Q_clip(v, 1, 255);
}

static void HW_CL_ParseBaseline(sizebuf_t *msg, hw_entity_state_t *es)
{
    memset(es, 0, sizeof(*es));
    es->modelindex = SZ_ReadShort(msg);
    es->frame      = SZ_ReadByte(msg);
    es->colormap   = SZ_ReadByte(msg);
    es->skinnum    = SZ_ReadByte(msg);
    es->scale      = (byte)SZ_ReadByte(msg);
    es->drawflags  = (byte)SZ_ReadByte(msg);
    es->abslight   = (byte)SZ_ReadByte(msg);
    for (int i = 0; i < 3; i++) {
        es->origin[i] = Q1_MSG_ReadCoord(msg, 0);
        es->angles[i] = Q1_MSG_ReadAngle(msg, 0);
    }
}

static void HW_CL_ParseDeltaEntity(sizebuf_t *msg, const hw_entity_state_t *from,
                                   hw_entity_state_t *to, int word)
{
    *to = *from;
    to->number = word & 511;
    uint32_t bits = (uint32_t)(word & ~511);

    if (bits & HW_U_MOREBITS) {
        bits |= (uint32_t)(SZ_ReadByte(msg) & 0xff);
    }
    if (bits & HW_U_MOREBITS2) {
        bits |= (uint32_t)(SZ_ReadByte(msg) & 0xff) << 16;
    }

    to->flags = (int)bits;
    if (bits & HW_U_MODEL) {
        to->modelindex = (bits & HW_U_MODEL16) ? SZ_ReadShort(msg) : SZ_ReadByte(msg);
    }
    if (bits & HW_U_FRAME)     to->frame     = SZ_ReadByte(msg);
    if (bits & HW_U_COLORMAP)  to->colormap  = SZ_ReadByte(msg);
    if (bits & HW_U_SKIN)      to->skinnum   = SZ_ReadByte(msg);
    if (bits & HW_U_DRAWFLAGS) to->drawflags = (byte)SZ_ReadByte(msg);
    if (bits & HW_U_EFFECTS)   to->effects   = SZ_ReadLong(msg);
    if (bits & HW_U_ORIGIN1)   to->origin[0] = Q1_MSG_ReadCoord(msg, 0);
    if (bits & HW_U_ANGLE1)    to->angles[0] = Q1_MSG_ReadAngle(msg, 0);
    if (bits & HW_U_ORIGIN2)   to->origin[1] = Q1_MSG_ReadCoord(msg, 0);
    if (bits & HW_U_ANGLE2)    to->angles[1] = Q1_MSG_ReadAngle(msg, 0);
    if (bits & HW_U_ORIGIN3)   to->origin[2] = Q1_MSG_ReadCoord(msg, 0);
    if (bits & HW_U_ANGLE3)    to->angles[2] = Q1_MSG_ReadAngle(msg, 0);
    if (bits & HW_U_SCALE)     to->scale     = (byte)SZ_ReadByte(msg);
    if (bits & HW_U_ABSLIGHT)  to->abslight  = (byte)SZ_ReadByte(msg);
    if (bits & HW_U_SOUND) {
        int snd = SZ_ReadShort(msg);
        if (snd > 0 && snd < HW_MAX_SOUNDS && q1_cl.sound_precache[snd]) {
            S_StartSound(to->origin, to->number, 1, q1_cl.sound_precache[snd], 1.0f, 1.0f, 0.0f);
        }
    }
}

static void HW_CL_ParsePacketEntities(sizebuf_t *msg, bool delta)
{
    int newpacket = hw_cl.parsecount & HW_UPDATE_MASK;
    hw_packet_entities_t *newp = &hw_cl.frames[newpacket].packet_entities;
    hw_cl.frames[newpacket].invalid = false;

    hw_packet_entities_t dummy;
    const hw_packet_entities_t *oldp = NULL;
    bool valid_delta = true;
    if (delta) {
        int from = SZ_ReadByte(msg);
        if (from < 0) {
            hw_cl.frames[newpacket].invalid = true;
            return;
        }
        int delta_seq = (hw_cl.parsecount & ~255) | (from & 255);
        if (delta_seq > hw_cl.parsecount) {
            delta_seq -= 256;
        }
        if (delta_seq < 0 || hw_cl.parsecount - delta_seq >= HW_UPDATE_BACKUP - 1) {
            valid_delta = false;
        } else {
            const hw_cl_frame_t *oldf = &hw_cl.frames[delta_seq & HW_UPDATE_MASK];
            if (oldf->invalid) {
                valid_delta = false;
            } else {
                oldp = &oldf->packet_entities;
            }
        }
    }

    if (oldp) {
        hw_cl.validsequence = hw_cl.parsecount;
    } else if (!delta) {
        memset(&dummy, 0, sizeof(dummy));
        oldp = &dummy;
        hw_cl.validsequence = hw_cl.parsecount;
    } else {
        memset(&dummy, 0, sizeof(dummy));
        oldp = &dummy;
        hw_cl.frames[newpacket].invalid = true;
    }
    (void)valid_delta;

    int oldindex = 0, newindex = 0;
    newp->num_entities = 0;

    while (msg->readcount < msg->cursize) {
        int word = (uint16_t)SZ_ReadShort(msg);
        if (!word) {
            while (oldindex < oldp->num_entities && newindex < HW_MAX_PACKET_ENTITIES) {
                newp->entities[newindex++] = oldp->entities[oldindex++];
            }
            break;
        }
        int newnum = word & 511;
        int oldnum = (oldindex >= oldp->num_entities) ? 9999 : oldp->entities[oldindex].number;

        while (newnum > oldnum) {
            if (newindex < HW_MAX_PACKET_ENTITIES) {
                newp->entities[newindex++] = oldp->entities[oldindex];
            }
            oldindex++;
            oldnum = (oldindex >= oldp->num_entities) ? 9999 : oldp->entities[oldindex].number;
        }

        if (newnum < oldnum) {
            if (word & HW_U_REMOVE) continue;
            hw_entity_state_t scratch;
            hw_entity_state_t *dst = (newindex < HW_MAX_PACKET_ENTITIES)
                                         ? &newp->entities[newindex++]
                                         : &scratch;
            HW_CL_ParseDeltaEntity(msg, &hw_cl.baselines[newnum], dst, word);
        } else {
            if (word & HW_U_REMOVE) {
                oldindex++;
                continue;
            }
            hw_entity_state_t scratch;
            hw_entity_state_t *dst = (newindex < HW_MAX_PACKET_ENTITIES)
                                         ? &newp->entities[newindex++]
                                         : &scratch;
            HW_CL_ParseDeltaEntity(msg, &oldp->entities[oldindex], dst, word);
            oldindex++;
        }
    }

    newp->num_entities = newindex;
    if (hw_cl.demoplayback && hw_cl.state < HW_CA_ACTIVE && q1_cl.worldmodel) {
        hw_cl.state = HW_CA_ACTIVE;
        q1_cls.state = Q1_CA_CONNECTED;
        q1_cls.signon = Q1_SIGNONS;
        CL_Q1_SyncState(true, true, hw_cl.playernum);
        Con_Close(true);
        Q1_Menu_Close();
        H2_Menu_Close();
    }
}

static void HW_CL_ParsePlayerinfo(sizebuf_t *msg)
{
    int num = SZ_ReadByte(msg);
    if (num < 0 || num >= HW_MAX_CLIENTS) {
        return;
    }

    hw_player_state_t *state = &hw_cl.frames[hw_cl.parsecount & HW_UPDATE_MASK].playerstate[num];
    memset(state, 0, sizeof(*state));
    state->messagenum = hw_cl.parsecount;
    state->state_time = hw_cl.realtime;

    uint32_t flags = (uint16_t)SZ_ReadShort(msg);
    state->flags = (int)flags;

    for (int i = 0; i < 3; i++) {
        state->origin[i] = Q1_MSG_ReadCoord(msg, 0);
    }
    state->onground = SZ_ReadByte(msg); /* stores animation frame index like qw_cl */

    if (flags & HW_PF_MSEC) {
        int msec = SZ_ReadByte(msg);
        state->state_time -= (double)msec * 0.001;
    }
    if (flags & HW_PF_COMMAND) {
        HW_MSG_ReadUsercmd(msg, &state->command, false);
        VectorCopy(state->command.angles, state->viewangles);
    }
    for (int i = 0; i < 3; i++) {
        if (flags & (HW_PF_VELOCITY1 << i)) {
            state->velocity[i] = (float)SZ_ReadShort(msg);
        }
    }
    if (flags & HW_PF_MODEL) {
        state->modelindex = SZ_ReadShort(msg);
    } else {
        int pc = hw_cl.players[num].playerclass;
        if (pc >= 1 && pc <= HW_MAX_PLAYER_CLASS && hw_cl.player_model_idx[pc - 1] > 0) {
            state->modelindex = hw_cl.player_model_idx[pc - 1];
        } else {
            state->modelindex = hw_cl.player_model_idx[0] > 0 ? hw_cl.player_model_idx[0] : 0;
        }
    }
    if (flags & HW_PF_SKINNUM)     state->skinnum     = SZ_ReadByte(msg);
    if (flags & HW_PF_EFFECTS)     state->effects    |= (SZ_ReadByte(msg) & 0xff);
    if (flags & HW_PF_EFFECTS2)    state->effects    |= ((SZ_ReadByte(msg) & 0xff) << 8);
    if (flags & HW_PF_WEAPONFRAME) state->weaponframe = SZ_ReadByte(msg);
    if (flags & HW_PF_DRAWFLAGS)   state->drawflags   = SZ_ReadByte(msg);
    if (flags & HW_PF_SCALE)       state->scale       = (byte)SZ_ReadByte(msg);
    if (flags & HW_PF_ABSLIGHT)    state->abslight    = (byte)SZ_ReadByte(msg);
    if (flags & HW_PF_SOUND) {
        int snd = SZ_ReadShort(msg);
        if (snd > 0 && snd < HW_MAX_SOUNDS && q1_cl.sound_precache[snd]) {
            S_StartSound(state->origin, num + 1, 1, q1_cl.sound_precache[snd], 1.0f, 1.0f, 0.0f);
        }
    }
    state->crouched = (flags & HW_PF_CROUCH) != 0;

    if (num == hw_cl.playernum) {
        q1_cl.stats[Q1_STAT_WEAPONFRAME] = state->weaponframe;
        hw_cl.crouched = state->crouched;
        if (!hw_cl.sim_valid) {
            VectorCopy(state->origin, hw_cl.simorg);
            VectorCopy(state->velocity, hw_cl.simvel);
            hw_cl.sim_valid = true;
        }
    }
}

static void HW_CL_ParseUpdateInv(sizebuf_t *msg)
{
    uint32_t sc1 = 0, sc2 = 0;
    int test = SZ_ReadByte(msg);
    if (test < 0) return;

    if (test & 1)   sc1 |= (uint32_t)(SZ_ReadByte(msg) & 0xff);
    if (test & 2)   sc1 |= (uint32_t)(SZ_ReadByte(msg) & 0xff) << 8;
    if (test & 4)   sc1 |= (uint32_t)(SZ_ReadByte(msg) & 0xff) << 16;
    if (test & 8)   sc1 |= (uint32_t)(SZ_ReadByte(msg) & 0xff) << 24;
    if (test & 16)  sc2 |= (uint32_t)(SZ_ReadByte(msg) & 0xff);
    if (test & 32)  sc2 |= (uint32_t)(SZ_ReadByte(msg) & 0xff) << 8;
    if (test & 64)  sc2 |= (uint32_t)(SZ_ReadByte(msg) & 0xff) << 16;
    if (test & 128) sc2 |= (uint32_t)(SZ_ReadByte(msg) & 0xff) << 24;

    if (sc1 & HW_SC1_HEALTH)        q1_cl.stats[Q1_STAT_HEALTH]        = SZ_ReadShort(msg);
    if (sc1 & HW_SC1_LEVEL)         q1_cl.stats[H2_STAT_LEVEL]         = SZ_ReadByte(msg);
    if (sc1 & HW_SC1_INTELLIGENCE)  q1_cl.stats[H2_STAT_INTELLIGENCE]  = SZ_ReadByte(msg);
    if (sc1 & HW_SC1_WISDOM)        q1_cl.stats[H2_STAT_WISDOM]        = SZ_ReadByte(msg);
    if (sc1 & HW_SC1_STRENGTH)      q1_cl.stats[H2_STAT_STRENGTH]      = SZ_ReadByte(msg);
    if (sc1 & HW_SC1_DEXTERITY)     q1_cl.stats[H2_STAT_DEXTERITY]     = SZ_ReadByte(msg);
    if (sc1 & HW_SC1_TELEPORT_TIME) hw_cl.teleport_time = hw_cl.realtime + 2.0;
    if (sc1 & HW_SC1_BLUEMANA)      q1_cl.stats[H2_STAT_BLUEMANA]      = SZ_ReadByte(msg);
    if (sc1 & HW_SC1_GREENMANA)     q1_cl.stats[H2_STAT_GREENMANA]     = SZ_ReadByte(msg);
    if (sc1 & HW_SC1_EXPERIENCE)    q1_cl.stats[H2_STAT_EXPERIENCE]    = SZ_ReadLong(msg);
    for (int i = 0; i < H2_NUM_ARTIFACTS; i++) {
        if (sc1 & (HW_SC1_CNT_TORCH << i)) {
            q1_cl.stats[H2_STAT_CNT_FIRST + i] = SZ_ReadByte(msg);
        }
    }
    if (sc1 & HW_SC1_ARTIFACT_ACTIVE) q1_cl.stats[H2_STAT_ARTIFACT_ACTIVE] = SZ_ReadByte(msg);
    if (sc1 & HW_SC1_ARTIFACT_LOW)    q1_cl.stats[H2_STAT_ARTIFACT_LOW]    = SZ_ReadByte(msg);
    if (sc1 & HW_SC1_MOVETYPE) {
        hw_cl.movetype = SZ_ReadByte(msg);
        q1_cl.stats[H2_STAT_MOVETYPE] = hw_cl.movetype;
    }
    if (sc1 & HW_SC1_CAMERAMODE) q1_cl.stats[H2_STAT_CAMERAMODE] = SZ_ReadByte(msg);
    if (sc1 & HW_SC1_HASTED) {
        hw_cl.hasted = Q1_MSG_ReadFloat(msg);
        q1_cl.stats[H2_STAT_HASTED] = (int)(hw_cl.hasted * 100.0f);
    }
    if (sc1 & HW_SC1_INVENTORY)    q1_cl.stats[H2_STAT_INVENTORY]    = SZ_ReadByte(msg);
    if (sc1 & HW_SC1_RINGS_ACTIVE) q1_cl.stats[H2_STAT_RINGS_ACTIVE] = SZ_ReadByte(msg);

    if (sc2 & HW_SC2_RINGS_LOW)    q1_cl.stats[H2_STAT_RINGS_LOW] = SZ_ReadByte(msg);
    if (sc2 & HW_SC2_AMULET)       q1_cl.stats[H2_STAT_ARMOUR2]   = SZ_ReadByte(msg);
    if (sc2 & HW_SC2_BRACER)       q1_cl.stats[H2_STAT_ARMOUR4]   = SZ_ReadByte(msg);
    if (sc2 & HW_SC2_BREASTPLATE)  q1_cl.stats[H2_STAT_ARMOUR3]   = SZ_ReadByte(msg);
    if (sc2 & HW_SC2_HELMET)       q1_cl.stats[H2_STAT_ARMOUR1]   = SZ_ReadByte(msg);
    if (sc2 & HW_SC2_FLIGHT_T)     q1_cl.stats[H2_STAT_FLIGHT_T]  = SZ_ReadByte(msg);
    if (sc2 & HW_SC2_WATER_T)      q1_cl.stats[H2_STAT_WATER_T]   = SZ_ReadByte(msg);
    if (sc2 & HW_SC2_TURNING_T)    q1_cl.stats[H2_STAT_TURNING_T] = SZ_ReadByte(msg);
    if (sc2 & HW_SC2_REGEN_T)      q1_cl.stats[H2_STAT_REGEN_T]   = SZ_ReadByte(msg);
    for (int i = 0; i < 8; i++) {
        if (sc2 & (HW_SC2_PUZZLE1 << i)) {
            Q1_MSG_ReadString(msg, q1_cl.h2_puzzles[i], sizeof(q1_cl.h2_puzzles[i]));
        }
    }
    if (sc2 & HW_SC2_MAXHEALTH) q1_cl.stats[H2_STAT_MAXHEALTH] = SZ_ReadShort(msg);
    if (sc2 & HW_SC2_MAXMANA)   q1_cl.stats[H2_STAT_MAXMANA]   = SZ_ReadByte(msg);
    if (sc2 & HW_SC2_FLAGS)     q1_cl.stats[H2_STAT_FLAGS]     = (int)Q1_MSG_ReadFloat(msg);
}

static void HW_CL_ParseSound(sizebuf_t *msg)
{
    int channel = (uint16_t)SZ_ReadShort(msg);
    float volume = 1.0f;
    float atten  = 1.0f;
    if (channel & HW_SND_VOLUME)      volume = (float)SZ_ReadByte(msg) / 255.0f;
    if (channel & HW_SND_ATTENUATION) atten  = (float)SZ_ReadByte(msg) / 64.0f;
    int sound_num = SZ_ReadByte(msg);
    if (channel & HW_SND_OVERFLOW) sound_num += 256;

    vec3_t pos;
    for (int i = 0; i < 3; i++) pos[i] = Q1_MSG_ReadCoord(msg, 0);

    int ent = (channel >> 3) & 0x3ff;
    int ch  = channel & 7;
    if (sound_num > 0 && sound_num < HW_MAX_SOUNDS && q1_cl.sound_precache[sound_num]) {
        S_StartSound(pos, ent, ch, q1_cl.sound_precache[sound_num], volume, atten, 0.0f);
    }
}

static void HW_CL_ParseTempEntity(sizebuf_t *msg)
{
    int type = SZ_ReadByte(msg);
    const bool efx_on = R_EnhancedFX_IsEnabled();
    vec3_t pos, pos2;
    switch (type) {
    case HW_TE_SPIKE:
    case HW_TE_SUPERSPIKE:
    case HW_TE_WIZSPIKE:
    case HW_TE_KNIGHTSPIKE:
    case HW_TE_EXPLOSION:
    case HW_TE_TAREXPLOSION:
    case HW_TE_LAVASPLASH:
    case HW_TE_TELEPORT:
    case HW_TE_LIGHTNINGBLOOD:
    case HW_TE_HWTELEPORT:
    case HW_TE_BIGGRENADE:
    case HW_TE_METEORHIT:
    case HW_TE_HWRAVENDIE:
    case HW_TE_HWRAVENEXPLODE:
    case HW_TE_ICEHIT:
    case HW_TE_ICESTORM:
    case HW_TE_HWMISSILEFLASH:
    case HW_TE_SWORD_EXPLOSION:
    case HW_TE_AXE_BOUNCE:
    case HW_TE_AXE_EXPLODE:
    case HW_TE_TIME_BOMB:
    case HW_TE_PURIFY2_EXPLODE:
    case HW_TE_PLAYER_DEATH:
    case HW_TE_PURIFY1_EFFECT:
    case HW_TE_TELEPORT_LINGER:
    case HW_TE_METEOR_CRUSH:
    case HW_TE_FIREWALL_IMPACT:
    case HW_TE_BARREL_EXPLODE:
    case HW_TE_CATAPULT_EXPLODE:
    case HW_TE_PURIFY1_HIT:
        for (int i = 0; i < 3; i++) pos[i] = Q1_MSG_ReadCoord(msg, 0);
        if (!efx_on) {
            if (type == HW_TE_EXPLOSION || type == HW_TE_SWORD_EXPLOSION || type == HW_TE_BARREL_EXPLODE ||
                type == HW_TE_CATAPULT_EXPLODE || type == HW_TE_BIGGRENADE) {
                Q1_CL_ParticleExplosion(pos);
            } else {
                Q1_CL_RunParticleEffect(pos, vec3_origin, 73, 18);
            }
            break;
        }
        switch (type) {
        case HW_TE_EXPLOSION:
        case HW_TE_SWORD_EXPLOSION:
        case HW_TE_BARREL_EXPLODE:
        case HW_TE_FIREWALL_IMPACT:
            CL_EnhancedFX_SpawnExplosion(pos, CL_FX_EXPLO_ROCKET, 1.0f, NULL);
            CL_EnhancedFX_StampExplosionDecal(pos, R_IMPACT_DECAL_EXPLOSION, NULL);
            break;
        case HW_TE_BIGGRENADE:
        case HW_TE_CATAPULT_EXPLODE:
        case HW_TE_METEORHIT:
        case HW_TE_METEOR_CRUSH:
        case HW_TE_TIME_BOMB:
            CL_EnhancedFX_SpawnExplosion(pos, CL_FX_EXPLO_BIG, 1.35f, NULL);
            CL_EnhancedFX_StampExplosionDecal(pos, R_IMPACT_DECAL_BIG_EXPLOSION, NULL);
            IN_Gamepad_HapticExplosion(Distance(pos, q1_cl.refdef_vieworg), 850.0f, 1.0f);
            break;
        case HW_TE_ICEHIT:
        case HW_TE_ICESTORM: {
            static const float ice_rgb[3] = { 0.48f, 0.88f, 1.0f };
            CL_EnhancedFX_SpawnExplosion(pos, CL_FX_EXPLO_ARCANE_ICE,
                                         (type == HW_TE_ICESTORM) ? 1.15f : 0.72f, ice_rgb);
            break;
        }
        case HW_TE_PURIFY1_EFFECT:
        case HW_TE_PURIFY1_HIT:
        case HW_TE_PURIFY2_EXPLODE:
        case HW_TE_HWMISSILEFLASH: {
            static const float holy_rgb[3] = { 1.0f, 0.88f, 0.38f };
            CL_EnhancedFX_SpawnSpecial(pos, vec3_origin, CL_FX_SPECIAL_ARCANE_RING,
                                       CL_FX_PACK_RGB(255, 225, 95), 24, 1.0f, 0.0f);
            CL_EnhancedFX_SpawnExplosion(pos, CL_FX_EXPLO_CUSTOM_RGB,
                                         (type == HW_TE_PURIFY2_EXPLODE) ? 1.15f : 0.75f, holy_rgb);
            break;
        }
        case HW_TE_HWRAVENDIE:
        case HW_TE_HWRAVENEXPLODE:
        case HW_TE_TAREXPLOSION: {
            static const float raven_rgb[3] = { 0.62f, 0.25f, 0.92f };
            CL_EnhancedFX_SpawnExplosion(pos, CL_FX_EXPLO_CUSTOM_RGB, 0.95f, raven_rgb);
            break;
        }
        case HW_TE_LAVASPLASH:
            CL_EnhancedFX_SpawnSpecial(pos, vec3_origin, CL_FX_SPECIAL_LAVASPLASH, 0, 56, 1.0f, 0.0f);
            break;
        case HW_TE_TELEPORT:
        case HW_TE_HWTELEPORT:
        case HW_TE_TELEPORT_LINGER:
            CL_EnhancedFX_SpawnTeleporter(pos, CL_FX_TELEPORT_PLAYER);
            break;
        case HW_TE_LIGHTNINGBLOOD:
            CL_EnhancedFX_SpawnImpact(pos, NULL, CL_FX_IMPACT_SPARKS, CL_FX_PACK_RGB(160, 225, 255), 24, 2);
            CL_EnhancedFX_SpawnImpact(pos, NULL, CL_FX_IMPACT_BLOOD, 73, 28, 0);
            break;
        case HW_TE_PLAYER_DEATH:
            CL_EnhancedFX_SpawnImpact(pos, NULL, CL_FX_IMPACT_BLOOD, 73, 48, 1);
            CL_EnhancedFX_SpawnSpecial(pos, vec3_origin, CL_FX_SPECIAL_ARCANE_RING,
                                       CL_FX_PACK_RGB(205, 55, 55), 20, 0.9f, 0.0f);
            break;
        case HW_TE_AXE_BOUNCE:
        case HW_TE_AXE_EXPLODE:
            CL_EnhancedFX_SpawnImpact(pos, NULL, CL_FX_IMPACT_SPARKS, CL_FX_PACK_RGB(255, 195, 85),
                                      (type == HW_TE_AXE_EXPLODE) ? 32 : 16, 0);
            if (type == HW_TE_AXE_EXPLODE)
                CL_EnhancedFX_SpawnExplosion(pos, CL_FX_EXPLO_GRENADE, 0.85f, NULL);
            break;
        default: /* SPIKE, SUPERSPIKE, WIZSPIKE, KNIGHTSPIKE */
            CL_EnhancedFX_SpawnImpact(pos, NULL, CL_FX_IMPACT_SPARKS,
                                      (type == HW_TE_WIZSPIKE) ? CL_FX_PACK_RGB(115, 235, 72) : CL_FX_PACK_RGB(255, 195, 85),
                                      20, 0);
            CL_EnhancedFX_StampImpactDecal(pos, NULL, R_IMPACT_DECAL_BULLET, NULL);
            break;
        }
        break;

    case HW_TE_GUNSHOT:
    case HW_TE_BLOOD: {
        int cnt = SZ_ReadByte(msg);
        for (int i = 0; i < 3; i++) pos[i] = Q1_MSG_ReadCoord(msg, 0);
        if (efx_on) {
            if (type == HW_TE_BLOOD)
                CL_EnhancedFX_SpawnImpact(pos, NULL, CL_FX_IMPACT_BLOOD, 73, max(cnt * 8, 8), 0);
            else {
                CL_EnhancedFX_SpawnImpact(pos, NULL, CL_FX_IMPACT_GUNSHOT, 0, max(cnt * 8, 8), 0);
                CL_EnhancedFX_StampImpactDecal(pos, NULL, R_IMPACT_DECAL_BULLET, NULL);
            }
        } else {
            Q1_CL_RunParticleEffect(pos, vec3_origin, (type == HW_TE_BLOOD) ? 73 : 0, cnt * 8);
        }
        break;
    }

    case HW_TE_LIGHTNING1:
    case HW_TE_LIGHTNING2:
    case HW_TE_LIGHTNING3:
    case HW_TE_LINE_EXPLOSION:
    case HW_TE_SUNSTAFF_CHEAT:
    case HW_TE_SUNSTAFF_POWER: {
        int ent = (type <= HW_TE_LIGHTNING3) ? SZ_ReadShort(msg) : 0;
        for (int i = 0; i < 3; i++) pos[i] = Q1_MSG_ReadCoord(msg, 0);
        for (int i = 0; i < 3; i++) pos2[i] = Q1_MSG_ReadCoord(msg, 0);
        if (efx_on) {
            static cvar_t *cv_chase_active;
            if (!cv_chase_active)
                cv_chase_active = Cvar_FindVar("chase_active");
            const bool local_fp = (ent == q1_cl.viewentity && ent > 0 &&
                                   !(cv_chase_active && cv_chase_active->integer));
            vec3_t bstart;
            VectorCopy(pos, bstart);
            if (local_fp) {
                Q1_CL_GetViewmodelBarrelTip(bstart, NULL, NULL);
            }
            const int bm_flags = local_fp ? CL_FX_MUZZLE_FIRST_PERSON : CL_FX_MUZZLE_THIRD_PERSON;
            int key = 3000 + (ent & 255) + type;
            if (type == HW_TE_SUNSTAFF_CHEAT || type == HW_TE_SUNSTAFF_POWER) {
                static const float sun_rgb[3] = { 1.0f, 0.85f, 0.25f };
                CL_EnhancedFX_UpdateEnergyBeam(key, bstart, pos2, sun_rgb, 6.5f, 1.0f);
                CL_EnhancedFX_UpdateBeamMuzzle(key, bstart, pos2, CL_FX_PACK_RGB(255, 220, 68),
                                               (type == HW_TE_SUNSTAFF_POWER) ? 1.25f : 1.0f, true, bm_flags);
                CL_EnhancedFX_SpawnExplosion(pos2, CL_FX_EXPLO_PLASMA, 0.65f, sun_rgb);
            } else if (type == HW_TE_LINE_EXPLOSION) {
                vec3_t mid;
                VectorAvg(pos, pos2, mid);
                CL_EnhancedFX_SpawnExplosion(mid, CL_FX_EXPLO_ROCKET, 0.9f, NULL);
                CL_EnhancedFX_SpawnExplosion(pos2, CL_FX_EXPLO_ROCKET, 0.8f, NULL);
            } else {
                static const float lrgb[3] = { 0.55f, 0.86f, 1.0f };
                CL_EnhancedFX_UpdateColoredLightningBeam(key, bstart, pos2, lrgb);
                CL_EnhancedFX_UpdateBeamMuzzle(key, bstart, pos2, CL_FX_PACK_RGB(140, 220, 255),
                                               1.0f, false, bm_flags);
                CL_EnhancedFX_SpawnImpact(pos2, NULL, CL_FX_IMPACT_SPARKS, CL_FX_PACK_RGB(150, 225, 255), 10, 2);
            }
        } else {
            Q1_CL_RunParticleEffect(pos2, vec3_origin, 225, 12);
        }
        break;
    }

    case HW_TE_STREAM_CHAIN:
    case HW_TE_STREAM_SUNSTAFF1:
    case HW_TE_STREAM_SUNSTAFF2:
    case HW_TE_STREAM_LIGHTNING:
    case HW_TE_STREAM_LIGHTNING_SMALL:
    case HW_TE_STREAM_COLORBEAM:
    case HW_TE_STREAM_ICECHUNKS:
    case HW_TE_STREAM_GAZE:
    case HW_TE_STREAM_FAMINE: {
        int ent = SZ_ReadShort(msg); /* ent */
        int tag_flags = SZ_ReadByte(msg);  /* tag + flags */
        (void)SZ_ReadByte(msg);  /* duration */
        int beam_skin = (type == HW_TE_STREAM_COLORBEAM) ? SZ_ReadByte(msg) : 0;
        for (int i = 0; i < 3; i++) pos[i] = Q1_MSG_ReadCoord(msg, 0);
        for (int i = 0; i < 3; i++) pos2[i] = Q1_MSG_ReadCoord(msg, 0);
        if (efx_on) {
            static cvar_t *cv_chase_active;
            if (!cv_chase_active)
                cv_chase_active = Cvar_FindVar("chase_active");
            const bool local_fp = (ent == q1_cl.viewentity && ent > 0 &&
                                   !(cv_chase_active && cv_chase_active->integer));
            vec3_t bstart;
            VectorCopy(pos, bstart);
            if (local_fp) {
                Q1_CL_GetViewmodelBarrelTip(bstart, NULL, NULL);
            }
            const int bm_flags = local_fp ? CL_FX_MUZZLE_FIRST_PERSON : CL_FX_MUZZLE_THIRD_PERSON;
            int key = 3200 + ((ent & 0xff) * 8) + (tag_flags & 7);
            if (type == HW_TE_STREAM_LIGHTNING || type == HW_TE_STREAM_LIGHTNING_SMALL) {
                static const float lrgb[3] = { 0.55f, 0.85f, 1.0f };
                CL_EnhancedFX_UpdateColoredLightningBeam(key, bstart, pos2, lrgb);
                CL_EnhancedFX_UpdateBeamMuzzle(key, bstart, pos2, CL_FX_PACK_RGB(140, 220, 255),
                                               (type == HW_TE_STREAM_LIGHTNING) ? 1.05f : 0.80f, false, bm_flags);
            } else if (type == HW_TE_STREAM_SUNSTAFF1 || type == HW_TE_STREAM_SUNSTAFF2) {
                static const float sun_rgb[3] = { 1.0f, 0.84f, 0.25f };
                CL_EnhancedFX_UpdateEnergyBeam(key, bstart, pos2, sun_rgb,
                                               (type == HW_TE_STREAM_SUNSTAFF2) ? 7.5f : 5.0f, 1.0f);
                CL_EnhancedFX_UpdateBeamMuzzle(key, bstart, pos2, CL_FX_PACK_RGB(255, 218, 66),
                                               (type == HW_TE_STREAM_SUNSTAFF2) ? 1.25f : 1.0f, true, bm_flags);
            } else if (type == HW_TE_STREAM_ICECHUNKS) {
                static const float ice_rgb[3] = { 0.45f, 0.86f, 1.0f };
                CL_EnhancedFX_UpdateEnergyBeam(key, bstart, pos2, ice_rgb, 5.5f, 0.9f);
                CL_EnhancedFX_UpdateBeamMuzzle(key, bstart, pos2, CL_FX_PACK_RGB(115, 224, 255),
                                               0.95f, true, bm_flags);
                CL_EnhancedFX_SpawnExplosion(pos2, CL_FX_EXPLO_ARCANE_ICE, 0.45f, ice_rgb);
            } else if (type == HW_TE_STREAM_COLORBEAM) {
                static const float cbeam_pal[5][3] = {
                    { 0.95f, 0.25f, 0.25f }, { 0.25f, 0.55f, 1.0f },
                    { 0.25f, 0.95f, 0.35f }, { 0.95f, 0.85f, 0.20f },
                    { 0.82f, 0.35f, 0.98f }
                };
                const float *rgb = cbeam_pal[(unsigned)beam_skin % 5u];
                CL_EnhancedFX_UpdateEnergyBeam(key, bstart, pos2, rgb, 5.0f, 1.0f);
                CL_EnhancedFX_UpdateBeamMuzzle(key, bstart, pos2,
                                               CL_FX_PACK_RGB((int)(rgb[0] * 255.0f), (int)(rgb[1] * 255.0f), (int)(rgb[2] * 255.0f)),
                                               0.95f, true, bm_flags);
            } else if (type == HW_TE_STREAM_CHAIN) {
                static const float chain_rgb[3] = { 0.96f, 0.84f, 0.24f };
                CL_EnhancedFX_UpdateEnergyBeam(key, bstart, pos2, chain_rgb, 3.8f, 0.85f);
                CL_EnhancedFX_UpdateBeamMuzzle(key, bstart, pos2, CL_FX_PACK_RGB(245, 214, 62),
                                               0.95f, true, bm_flags);
            } else {
                static const float gaze_rgb[3] = { 0.96f, 0.20f, 0.32f };
                static const float fam_rgb[3]  = { 0.38f, 0.95f, 0.26f };
                const bool is_fam = (type == HW_TE_STREAM_FAMINE);
                CL_EnhancedFX_UpdateEnergyBeam(key, bstart, pos2, is_fam ? fam_rgb : gaze_rgb, 6.0f, 1.0f);
                CL_EnhancedFX_UpdateBeamMuzzle(key, bstart, pos2,
                                               is_fam ? CL_FX_PACK_RGB(96, 242, 66) : CL_FX_PACK_RGB(245, 52, 82),
                                               1.0f, true, bm_flags);
            }
        } else {
            Q1_CL_RunParticleEffect(pos2, vec3_origin, 144, 10);
        }
        break;
    }

    default:
        /* Drain unknown/extended HW_TE_* gracefully without tearing down connection */
        msg->readcount = msg->cursize;
        break;
    }
}

static void HW_CL_ParseServerMessage(sizebuf_t *msg)
{
    hw_cl.num_missiles = 0;
    q1_cl.last_received_message = hw_cl.realtime;

    while (msg->readcount < msg->cursize) {
        int cmd = SZ_ReadByte(msg);
        if (cmd < 0) break;

        switch (cmd) {
        case HW_SVC_NOP:
            break;

        case HW_SVC_DISCONNECT:
            if (hw_cl.demoplayback) {
                HW_CL_StopPlayback();
            } else {
                Com_Printf("HexenWorld server disconnected.\n");
                HW_CL_Disconnect();
            }
            return;

        case HW_SVC_PRINT: {
            int level = SZ_ReadByte(msg);
            char s[1024];
            Q1_MSG_ReadString(msg, s, sizeof(s));
            if (level == HW_PRINT_CHAT) {
                qhandle_t talk = S_RegisterSound("misc/talk.wav");
                if (talk) S_StartLocalSoundOnce("misc/talk.wav");
            } else if (level >= HW_PRINT_SOUND) {
                if (hw_cl_talksounds && hw_cl_talksounds->integer) {
                    S_StartLocalSoundOnce(va("taunt/taunt%.3d.wav", level - HW_PRINT_SOUND + 1));
                } else {
                    break;
                }
            }
            if (s[0]) {
                Com_Printf("%s", s);
            }
            break;
        }

        case HW_SVC_INDEXED_PRINT: {
            int level = SZ_ReadByte(msg);
            int idx   = SZ_ReadShort(msg);
            if (level == HW_PRINT_CHAT) {
                S_StartLocalSoundOnce("misc/talk.wav");
            }
            if (idx > 0 && idx <= H2_Strings_Count()) {
                Com_Printf("%s", H2_Strings_Get(idx - 1));
            }
            break;
        }

        case HW_SVC_NAME_PRINT: {
            int level = SZ_ReadByte(msg);
            int slot  = SZ_ReadByte(msg);
            if (level == HW_PRINT_CHAT) {
                S_StartLocalSoundOnce("misc/talk.wav");
            }
            if (slot >= 0 && slot < HW_MAX_CLIENTS && hw_cl.players[slot].name[0]) {
                Com_Printf("%s", hw_cl.players[slot].name);
            }
            break;
        }

        case HW_SVC_CENTERPRINT: {
            char s[2048];
            Q1_MSG_ReadString(msg, s, sizeof(s));
            Q1_CL_CenterPrint(s);
            break;
        }

        case HW_SVC_PLAQUE: {
            int idx = SZ_ReadShort(msg);
            if (idx > 0 && idx <= H2_Strings_Count()) {
                H2_Sbar_SetPlaque(H2_Strings_Get(idx - 1));
            } else {
                H2_Sbar_SetPlaque("");
            }
            break;
        }

        case HW_SVC_STUFFTEXT: {
            char s[1024];
            Q1_MSG_ReadString(msg, s, sizeof(s));
            if (s[0] == '/' && s[1] == '/') {
                break;
            }
            if (s[0] && (!hw_cl.demoplayback || !Q_strncasecmp(s, "fullserverinfo", 14) ||
                         !Q_strncasecmp(s, "skins", 5))) {
                Q1_CL_AddStuffText(s);
            }
            break;
        }

        case HW_SVC_DAMAGE: {
            int armor = SZ_ReadByte(msg);
            int blood = SZ_ReadByte(msg);
            vec3_t from;
            for (int i = 0; i < 3; i++) from[i] = Q1_MSG_ReadCoord(msg, 0);
            Q1_CL_ParseDamage(armor, blood, from);
            break;
        }

        case HW_SVC_SERVERDATA:
            HW_CL_ParseServerData(msg);
            break;

        case HW_SVC_SETANGLE:
            for (int i = 0; i < 3; i++) {
                hw_cl.simangles[i] = Q1_MSG_ReadAngle(msg, 0);
            }
            VectorCopy(hw_cl.simangles, q1_cl.viewangles);
            CL_Q1_SetViewAngles(q1_cl.viewangles);
            break;

        case HW_SVC_LIGHTSTYLE: {
            int style = SZ_ReadByte(msg);
            char str[64];
            Q1_MSG_ReadString(msg, str, sizeof(str));
            if (style >= 0 && style < Q1_MAX_LIGHTSTYLES) {
                Q_strlcpy(q1_cl.lightstyles[style], str, sizeof(q1_cl.lightstyles[style]));
            }
            break;
        }

        case HW_SVC_SOUND:
            HW_CL_ParseSound(msg);
            break;

        case HW_SVC_STOPSOUND: {
            int packed = SZ_ReadShort(msg);
            (void)packed;
            break;
        }

        case HW_SVC_SOUND_UPDATE_POS: {
            (void)SZ_ReadShort(msg);
            for (int i = 0; i < 3; i++) (void)Q1_MSG_ReadCoord(msg, 0);
            break;
        }

        case HW_SVC_PLAYER_SOUND: {
            int slot = SZ_ReadByte(msg);
            vec3_t pos;
            for (int i = 0; i < 3; i++) pos[i] = Q1_MSG_ReadCoord(msg, 0);
            int snd = SZ_ReadShort(msg);
            if (snd > 0 && snd < HW_MAX_SOUNDS && q1_cl.sound_precache[snd]) {
                S_StartSound(pos, slot + 1, 1, q1_cl.sound_precache[snd], 1.0f, 1.0f, 0.0f);
            }
            break;
        }

        case HW_SVC_UPDATEFRAGS: {
            int slot = SZ_ReadByte(msg);
            int frags = SZ_ReadShort(msg);
            if (slot >= 0 && slot < HW_MAX_CLIENTS) {
                hw_cl.players[slot].frags = frags;
                if (slot < Q1_MAX_SCOREBOARD) q1_cl.scores[slot].frags = frags;
            }
            break;
        }

        case HW_SVC_UPDATEPING: {
            int slot = SZ_ReadByte(msg);
            int ping = SZ_ReadShort(msg);
            if (slot >= 0 && slot < HW_MAX_CLIENTS) {
                hw_cl.players[slot].ping = ping;
            }
            break;
        }

        case HW_SVC_UPDATEENTERTIME: {
            int slot = SZ_ReadByte(msg);
            float ago = Q1_MSG_ReadFloat(msg);
            if (slot >= 0 && slot < HW_MAX_CLIENTS) {
                hw_cl.players[slot].entertime = hw_cl.realtime - (double)ago;
            }
            break;
        }

        case HW_SVC_UPDATEPCLASS: {
            int slot = SZ_ReadByte(msg);
            int packed = SZ_ReadByte(msg);
            if (slot >= 0 && slot < HW_MAX_CLIENTS) {
                hw_cl.players[slot].playerclass = (packed >> 5) & 7;
                hw_cl.players[slot].level       = packed & 31;
                if (slot < Q1_MAX_SCOREBOARD) q1_cl.scores[slot].h2_playerclass = hw_cl.players[slot].playerclass;
                if (slot == hw_cl.playernum) {
                    q1_cl.stats[H2_STAT_PLAYERCLASS] = hw_cl.players[slot].playerclass;
                    q1_cl.stats[H2_STAT_LEVEL]       = hw_cl.players[slot].level;
                }
            }
            break;
        }

        case HW_SVC_UPDATEDMINFO: {
            int slot   = SZ_ReadByte(msg);
            int frags  = SZ_ReadShort(msg);
            int packed = SZ_ReadByte(msg);
            if (slot >= 0 && slot < HW_MAX_CLIENTS) {
                hw_cl.players[slot].frags       = frags;
                hw_cl.players[slot].playerclass = (packed >> 5) & 7;
                hw_cl.players[slot].level       = packed & 31;
                if (slot < Q1_MAX_SCOREBOARD) {
                    q1_cl.scores[slot].frags        = frags;
                    q1_cl.scores[slot].h2_playerclass = hw_cl.players[slot].playerclass;
                }
                if (slot == hw_cl.playernum) {
                    q1_cl.stats[H2_STAT_PLAYERCLASS] = hw_cl.players[slot].playerclass;
                    q1_cl.stats[H2_STAT_LEVEL]       = hw_cl.players[slot].level;
                }
            }
            break;
        }

        case HW_SVC_UPDATESIEGEINFO:
            hw_cl.siege.active        = true;
            hw_cl.siege.timelimit_sec = SZ_ReadByte(msg) * 60;
            hw_cl.siege.fraglimit     = SZ_ReadByte(msg);
            break;

        case HW_SVC_UPDATESIEGETEAM: {
            int slot = SZ_ReadByte(msg);
            int team = SZ_ReadByte(msg);
            if (slot >= 0 && slot < HW_MAX_CLIENTS) {
                hw_cl.players[slot].siege_team = team;
            }
            break;
        }

        case HW_SVC_UPDATESIEGELOSSES:
            hw_cl.siege.def_losses = SZ_ReadByte(msg);
            hw_cl.siege.att_losses = SZ_ReadByte(msg);
            break;

        case HW_SVC_HASKEY:
            hw_cl.siege.keyholder = SZ_ReadShort(msg) - 1;
            break;

        case HW_SVC_NONEHASKEY:
            hw_cl.siege.keyholder = -1;
            break;

        case HW_SVC_ISDOC:
            hw_cl.siege.doc = SZ_ReadShort(msg) - 1;
            break;

        case HW_SVC_NODOC:
            hw_cl.siege.doc = -1;
            break;

        case HW_SVC_TIME:
            hw_cl.siege.server_time_offset = (double)Q1_MSG_ReadFloat(msg) - hw_cl.time;
            break;

        case HW_SVC_PLAYERSKIPPED: {
            int slot = SZ_ReadByte(msg);
            if (slot >= 0 && slot < HW_MAX_CLIENTS) {
                hw_cl_frame_t *cur  = &hw_cl.frames[hw_cl.parsecount & HW_UPDATE_MASK];
                hw_cl_frame_t *prev = &hw_cl.frames[hw_cl.oldparsecount & HW_UPDATE_MASK];
                cur->playerstate[slot] = prev->playerstate[slot];
                cur->playerstate[slot].messagenum = hw_cl.parsecount;
            }
            break;
        }

        case HW_SVC_UPDATEUSERINFO: {
            int slot = SZ_ReadByte(msg);
            int uid  = SZ_ReadLong(msg);
            char info[HW_MAX_INFO_STRING];
            Q1_MSG_ReadString(msg, info, sizeof(info));
            if (slot >= 0 && slot < HW_MAX_CLIENTS) {
                hw_player_info_t *pi = &hw_cl.players[slot];
                pi->userid = uid;
                Q_strlcpy(pi->userinfo, info, sizeof(pi->userinfo));
                Q_strlcpy(pi->name, QW_Info_ValueForKey(pi->userinfo, "name"), sizeof(pi->name));
                Q_strlcpy(pi->team, QW_Info_ValueForKey(pi->userinfo, "team"), sizeof(pi->team));
                Q_strlcpy(pi->skin, QW_Info_ValueForKey(pi->userinfo, "skin"), sizeof(pi->skin));
                pi->topcolor    = atoi(QW_Info_ValueForKey(pi->userinfo, "topcolor"));
                pi->bottomcolor = atoi(QW_Info_ValueForKey(pi->userinfo, "bottomcolor"));
                const char *spec = QW_Info_ValueForKey(pi->userinfo, "*spectator");
                pi->spectator = (spec[0] && strcmp(spec, "0") != 0);
                const char *pc = QW_Info_ValueForKey(pi->userinfo, "playerclass");
                if (pc[0] && pi->playerclass <= 0) {
                    pi->playerclass = Q_clip(atoi(pc), 1, HW_MAX_PLAYER_CLASS);
                }
                if (slot < Q1_MAX_SCOREBOARD) {
                    Q_strlcpy(q1_cl.scores[slot].name, pi->name, sizeof(q1_cl.scores[slot].name));
                    q1_cl.scores[slot].colors = ((pi->topcolor & 15) << 4) | (pi->bottomcolor & 15);
                    q1_cl.scores[slot].h2_playerclass = pi->playerclass;
                }
            }
            break;
        }

        case HW_SVC_SPAWNBASELINE: {
            int ent = SZ_ReadShort(msg);
            hw_entity_state_t scratch;
            HW_CL_ParseBaseline(msg, (ent >= 0 && ent < HW_MAX_WIRE_EDICTS) ? &hw_cl.baselines[ent] : &scratch);
            if (ent >= 0 && ent < HW_MAX_WIRE_EDICTS) {
                hw_cl.baselines[ent].number = ent;
            }
            break;
        }

        case HW_SVC_SPAWNSTATIC: {
            hw_entity_state_t st;
            HW_CL_ParseBaseline(msg, &st);
            q1_cl_entity_t *e = Q1_CL_AllocStaticEntity();
            if (e) {
                e->modelindex = st.modelindex;
                e->frame      = e->oldframe = st.frame;
                e->colormap   = st.colormap;
                e->skinnum    = st.skinnum;
                e->scale      = HW_ScaleToQ1(st.scale);
                e->drawflags  = st.drawflags;
                e->abslight   = st.abslight;
                VectorCopy(st.origin, e->origin);
                VectorCopy(st.angles, e->angles);
                e->num_clusters = -1;
            }
            break;
        }

        case HW_SVC_SPAWNSTATICSOUND: {
            vec3_t pos;
            for (int i = 0; i < 3; i++) pos[i] = Q1_MSG_ReadCoord(msg, 0);
            int snd   = SZ_ReadByte(msg);
            float vol = (float)SZ_ReadByte(msg) / 255.0f;
            float att = (float)SZ_ReadByte(msg) / 64.0f;
            q1_static_sound_t *ss = Q1_CL_AllocStaticSound();
            if (ss && snd > 0 && snd < HW_MAX_SOUNDS) {
                VectorCopy(pos, ss->origin);
                ss->sfx   = q1_cl.sound_precache[snd];
                ss->vol   = vol;
                ss->atten = att;
            }
            break;
        }

        case HW_SVC_TEMP_ENTITY:
            HW_CL_ParseTempEntity(msg);
            break;

        case HW_SVC_KILLEDMONSTER:
            q1_cl.stats[Q1_STAT_MONSTERS]++;
            break;

        case HW_SVC_FOUNDSECRET:
            q1_cl.stats[Q1_STAT_SECRETS]++;
            break;

        case HW_SVC_UPDATESTAT:
        case HW_SVC_UPDATESTATLONG: {
            int stat = SZ_ReadByte(msg);
            int val  = (cmd == HW_SVC_UPDATESTAT) ? SZ_ReadByte(msg) : SZ_ReadLong(msg);
            if (stat >= 0 && stat < Q1_MAX_CL_STATS) {
                q1_cl.stats[stat] = val;
                if (stat == HW_STAT_ITEMS) {
                    q1_cl.items = val;
                } else if (stat == Q1_STAT_WEAPON) {
                    q1_cl.viewmodel_index = val;
                }
            }
            break;
        }

        case HW_SVC_UPDATE_INV:
            HW_CL_ParseUpdateInv(msg);
            break;

        case HW_SVC_CDTRACK:
            q1_cl.cdtrack = SZ_ReadByte(msg);
            Q1_CL_PlayCDTrack(q1_cl.cdtrack, true);
            break;

        case HW_SVC_MIDI_NAME: {
            char midi[64];
            Q1_MSG_ReadString(msg, midi, sizeof(midi));
            Q_strlcpy(q1_cl.h2_midi_name, midi, sizeof(q1_cl.h2_midi_name));
            if (midi[0]) {
                H2_CL_PlayMidiTrack(q1_cl.h2_midi_name);
            }
            break;
        }

        case HW_SVC_INTERMISSION:
            q1_cl.intermission = SZ_ReadByte(msg);
            if (q1_cl.intermission <= 0) q1_cl.intermission = 1;
            q1_cl.completed_time = q1_cl.time;
            break;

        case HW_SVC_FINALE: {
            q1_cl.intermission = 2;
            q1_cl.completed_time = q1_cl.time;
            char text[2048];
            Q1_MSG_ReadString(msg, text, sizeof(text));
            Q1_CL_CenterPrint(text);
            break;
        }

        case HW_SVC_SMALLKICK:
            q1_cl.punchangle[0] = -2.0f;
            break;

        case HW_SVC_BIGKICK:
            q1_cl.punchangle[0] = -4.0f;
            break;

        case HW_SVC_MUZZLEFLASH: {
            int ent = SZ_ReadShort(msg);
            if (ent >= 1 && ent <= HW_MAX_CLIENTS) {
                const hw_player_state_t *ps = &hw_cl.frames[hw_cl.parsecount & HW_UPDATE_MASK].playerstate[ent - 1];
                q1_dlight_t *dl = Q1_CL_AllocDlight(ent);
                if (dl) {
                    VectorCopy(ps->origin, dl->origin);
                    dl->radius = 220.0f;
                    dl->die = q1_cl.time + 0.1;
                    VectorSet(dl->color, 1.0f, 0.8f, 0.4f);
                }
                if (R_EnhancedFX_IsEnabled()) {
                    const bool is_local = (ent == q1_cl.viewentity);
                    const char *mname = (ps->modelindex > 0 && ps->modelindex < Q1_MAX_MODELS)
                                            ? q1_cl.model_names[ps->modelindex] : "";
                    Q1_CL_SpawnMuzzleFlash(ent, ps->origin,
                                           is_local ? q1_cl.refdef_viewangles : ps->viewangles,
                                           mname, dl);
                }
            }
            break;
        }

        case HW_SVC_DOWNLOAD: {
            int size    = SZ_ReadShort(msg);
            int percent = SZ_ReadByte(msg);
            if (size < 0) {
                if (hw_cl.download_file) {
                    FS_CloseFile(hw_cl.download_file);
                    hw_cl.download_file = 0;
                }
                if (hw_cl.download_temp[0]) {
                    FS_RemoveFile(hw_cl.download_temp);
                    hw_cl.download_temp[0] = '\0';
                }
                hw_cl.download_name[0] = '\0';
                break;
            }
            if ((size_t)size > msg->cursize - msg->readcount) {
                msg->readcount = msg->cursize;
                break;
            }
            if (!hw_cl.demoplayback && hw_cl.download_name[0] && QW_ValidateDownloadPath(hw_cl.download_name)) {
                if (!hw_cl.download_file) {
                    Q_snprintf(hw_cl.download_temp, sizeof(hw_cl.download_temp), "%s.tmp", hw_cl.download_name);
                    FS_OpenFile(hw_cl.download_temp, &hw_cl.download_file, FS_MODE_WRITE);
                }
                if (hw_cl.download_file && size > 0) {
                    FS_Write(msg->data + msg->readcount, (size_t)size, hw_cl.download_file);
                }
                if (percent >= 100) {
                    if (hw_cl.download_file) {
                        FS_CloseFile(hw_cl.download_file);
                        hw_cl.download_file = 0;
                    }
                    if (hw_cl.download_temp[0] &&
                        FS_RenameFile(hw_cl.download_temp, hw_cl.download_name) < 0) {
                        Com_WPrintf("HW download: failed to rename %s to %s\n",
                                    hw_cl.download_temp, hw_cl.download_name);
                        FS_RemoveFile(hw_cl.download_temp);
                    }
                    hw_cl.download_temp[0] = '\0';
                    hw_cl.download_name[0] = '\0';
                } else {
                    SZ_WriteByte(&hw_cl.netchan.message, HW_CLC_STRINGCMD);
                    SZ_WriteString(&hw_cl.netchan.message, "nextdl");
                }
            }
            msg->readcount += (size_t)size;
            break;
        }

        case HW_SVC_PLAYERINFO:
            HW_CL_ParsePlayerinfo(msg);
            break;

        case HW_SVC_NAILS: {
            /* HexenWorld overloads svc_nails for packed ravens + raven2s */
            int num_r1 = SZ_ReadByte(msg);
            for (int n = 0; n < num_r1; n++) {
                byte bits[6];
                for (int b = 0; b < 6; b++) bits[b] = (byte)SZ_ReadByte(msg);
                if (hw_cl.num_missiles < HW_MAX_CLIENT_MISSILES) {
                    hw_cl_missile_t *m = &hw_cl.missiles[hw_cl.num_missiles++];
                    int x = bits[0] + ((bits[1] & 15) << 8);
                    int y = (bits[1] >> 4) + (bits[2] << 4);
                    int z = bits[3] + ((bits[4] & 15) << 8);
                    m->origin[0] = (float)((x << 1) - 4096);
                    m->origin[1] = (float)((y << 1) - 4096);
                    m->origin[2] = (float)((z << 1) - 4096);
                    m->angles[0] = (float)(bits[4] >> 4) * (360.0f / 16.0f);
                    m->angles[1] = (float)(bits[5] & 31) * (360.0f / 32.0f);
                    m->angles[2] = 0.0f;
                    m->frame     = (bits[5] >> 5) & 7;
                    m->type      = 3;
                }
            }
            int num_r2 = SZ_ReadByte(msg);
            for (int n = 0; n < num_r2; n++) {
                byte bits[6];
                for (int b = 0; b < 6; b++) bits[b] = (byte)SZ_ReadByte(msg);
                if (hw_cl.num_missiles < HW_MAX_CLIENT_MISSILES) {
                    hw_cl_missile_t *m = &hw_cl.missiles[hw_cl.num_missiles++];
                    int x = bits[0] + ((bits[1] & 15) << 8);
                    int y = (bits[1] >> 4) + (bits[2] << 4);
                    int z = bits[3] + ((bits[4] & 15) << 8);
                    m->origin[0] = (float)((x << 1) - 4096);
                    m->origin[1] = (float)((y << 1) - 4096);
                    m->origin[2] = (float)((z << 1) - 4096);
                    m->angles[0] = (float)(bits[4] >> 4) * (360.0f / 16.0f);
                    m->angles[1] = (float)bits[5] * (360.0f / 256.0f);
                    m->angles[2] = 0.0f;
                    m->frame     = 0;
                    m->type      = 4;
                }
            }
            break;
        }

        case HW_SVC_PACKMISSILE: {
            int num = SZ_ReadByte(msg);
            for (int n = 0; n < num; n++) {
                byte bits[5];
                for (int b = 0; b < 5; b++) bits[b] = (byte)SZ_ReadByte(msg);
                if (hw_cl.num_missiles < HW_MAX_CLIENT_MISSILES) {
                    hw_cl_missile_t *m = &hw_cl.missiles[hw_cl.num_missiles++];
                    memset(m, 0, sizeof(*m));
                    HW_UnpackMissileBits(bits, m->origin, &m->type);
                }
            }
            break;
        }

        case HW_SVC_CHOKECOUNT:
            (void)SZ_ReadByte(msg);
            break;

        case HW_SVC_MODELLIST:
            HW_CL_ParseModellist(msg);
            break;

        case HW_SVC_SOUNDLIST:
            HW_CL_ParseSoundlist(msg);
            break;

        case HW_SVC_PACKETENTITIES:
            HW_CL_ParsePacketEntities(msg, false);
            break;

        case HW_SVC_DELTAPACKETENTITIES:
            HW_CL_ParsePacketEntities(msg, true);
            break;

        case HW_SVC_MAXSPEED:
            hw_cl.maxspeed = Q1_MSG_ReadFloat(msg);
            hw_cl.movevars.maxspeed = hw_cl.maxspeed;
            break;

        case HW_SVC_ENTGRAVITY:
            hw_cl.entgravity = Q1_MSG_ReadFloat(msg);
            hw_cl.movevars.entgravity = hw_cl.entgravity;
            break;

        case HW_SVC_SETVIEW:
            q1_cl.viewentity = SZ_ReadShort(msg);
            break;

        case HW_SVC_SET_VIEW_TINT:
            q1_cl.h2_view_tint = (byte)SZ_ReadByte(msg);
            break;

        case HW_SVC_SET_VIEW_FLAGS: {
            byte f = (byte)SZ_ReadByte(msg);
            hw_cl.viewent_drawflags |= f;
            q1_cl.h2_view_flags |= f;
            break;
        }

        case HW_SVC_CLEAR_VIEW_FLAGS: {
            byte f = (byte)SZ_ReadByte(msg);
            hw_cl.viewent_drawflags &= (byte)~f;
            q1_cl.h2_view_flags &= ~(int)f;
            break;
        }

        case HW_SVC_PARTICLE_EXPLOSION: {
            vec3_t org;
            for (int i = 0; i < 3; i++) org[i] = Q1_MSG_ReadCoord(msg, 0);
            int color = SZ_ReadShort(msg);
            int radius = SZ_ReadShort(msg);
            int count = SZ_ReadShort(msg);
            if (R_EnhancedFX_IsEnabled()) {
                const uint32_t rgba = Q1_Palette_RGBA_Opaque()[color & 0xff];
                float rgb[3] = {
                    (float)(rgba & 0xffu) / 255.0f,
                    (float)((rgba >> 8) & 0xffu) / 255.0f,
                    (float)((rgba >> 16) & 0xffu) / 255.0f
                };
                float sc = Q_clipf(radius > 0 ? ((float)radius / 48.0f) : 0.9f, 0.45f, 1.6f);
                CL_EnhancedFX_SpawnExplosion(org, CL_FX_EXPLO_CUSTOM_RGB, sc, rgb);
            } else {
                Q1_CL_RunParticleEffect(org, vec3_origin, color & 0xff, count);
            }
            break;
        }

        case HW_SVC_PARTICLE: {
            vec3_t org, dir;
            for (int i = 0; i < 3; i++) org[i] = Q1_MSG_ReadCoord(msg, 0);
            for (int i = 0; i < 3; i++) dir[i] = (float)Q1_MSG_ReadChar(msg) * 0.0625f;
            int cnt = SZ_ReadByte(msg);
            int col = SZ_ReadByte(msg);
            if (R_EnhancedFX_IsEnabled())
                CL_EnhancedFX_SpawnImpact(org, dir, CL_FX_IMPACT_SPARKS, col & 0xff, max(cnt, 6), 0);
            else
                Q1_CL_RunParticleEffect(org, dir, col, cnt);
            break;
        }

        case HW_SVC_PARTICLE2: {
            vec3_t org;
            for (int i = 0; i < 3; i++) org[i] = Q1_MSG_ReadCoord(msg, 0);
            for (int i = 0; i < 6; i++) (void)Q1_MSG_ReadFloat(msg);
            int col = SZ_ReadShort(msg);
            int cnt = SZ_ReadByte(msg);
            (void)SZ_ReadByte(msg);
            if (R_EnhancedFX_IsEnabled())
                CL_EnhancedFX_SpawnImpact(org, NULL, CL_FX_IMPACT_SPARKS, col & 0xff, max(cnt, 6), 0);
            else
                Q1_CL_RunParticleEffect(org, vec3_origin, col & 0xff, cnt);
            break;
        }

        case HW_SVC_PARTICLE3: {
            vec3_t org;
            for (int i = 0; i < 3; i++) org[i] = Q1_MSG_ReadCoord(msg, 0);
            for (int i = 0; i < 3; i++) (void)SZ_ReadByte(msg);
            int col = SZ_ReadShort(msg);
            int cnt = SZ_ReadByte(msg);
            (void)SZ_ReadByte(msg); /* effect */
            if (R_EnhancedFX_IsEnabled())
                CL_EnhancedFX_SpawnImpact(org, NULL, CL_FX_IMPACT_SPARKS, col & 0xff, max(cnt, 6), 0);
            else
                Q1_CL_RunParticleEffect(org, vec3_origin, col & 0xff, max(cnt, 1));
            break;
        }

        case HW_SVC_PARTICLE4: {
            vec3_t org;
            for (int i = 0; i < 3; i++) org[i] = Q1_MSG_ReadCoord(msg, 0);
            (void)SZ_ReadByte(msg);
            int col = SZ_ReadShort(msg);
            int cnt = SZ_ReadByte(msg);
            (void)SZ_ReadByte(msg); /* effect */
            if (R_EnhancedFX_IsEnabled())
                CL_EnhancedFX_SpawnImpact(org, NULL, CL_FX_IMPACT_SPARKS, col & 0xff, max(cnt, 6), 0);
            else
                Q1_CL_RunParticleEffect(org, vec3_origin, col & 0xff, max(cnt, 1));
            break;
        }

        case HW_SVC_RAINEFFECT: {
            vec3_t org, e_size;
            for (int i = 0; i < 3; i++) org[i] = Q1_MSG_ReadCoord(msg, 0);
            for (int i = 0; i < 3; i++) e_size[i] = Q1_MSG_ReadCoord(msg, 0);
            (void)Q1_MSG_ReadAngle(msg, 0);
            (void)Q1_MSG_ReadAngle(msg, 0);
            int col = SZ_ReadShort(msg);
            int cnt = SZ_ReadShort(msg);
            R_Material_NotifyRainActivity((float)q1_cl.time);
            if (R_EnhancedFX_IsEnabled()) {
                vec3_t drop_dir = { 0.0f, 0.0f, -240.0f };
                vec3_t mid;
                VectorMA(org, 0.5f, e_size, mid);
                CL_EnhancedFX_SpawnSpecial(mid, drop_dir, CL_FX_SPECIAL_WEATHER_DROP,
                                           CL_FX_PACK_RGB(175, 200, 225), Q_clip(cnt, 4, 32), 1.0f, 0.0f);
            } else {
                Q1_CL_RunParticleEffect(org, vec3_origin, col & 0xff, min(cnt, 32));
            }
            break;
        }

        case HW_SVC_START_EFFECT:
            H2_CL_ParseStartEffectMsg(msg);
            break;

        case HW_SVC_END_EFFECT:
            H2_CL_ParseEndEffectMsg(msg);
            break;

        case HW_SVC_TURN_EFFECT:
            (void)SZ_ReadByte(msg);
            (void)Q1_MSG_ReadFloat(msg);
            for (int i = 0; i < 6; i++) (void)Q1_MSG_ReadCoord(msg, 0);
            break;

        case HW_SVC_UPDATE_EFFECT:
            (void)SZ_ReadByte(msg);
            (void)SZ_ReadByte(msg);
            (void)SZ_ReadByte(msg);
            for (int i = 0; i < 6; i++) (void)Q1_MSG_ReadCoord(msg, 0);
            break;

        case HW_SVC_MULTIEFFECT:
            /* Drain variable-length multieffect payload cleanly */
            msg->readcount = msg->cursize;
            break;

        case HW_SVC_TARGETUPDATE:
            (void)SZ_ReadByte(msg);
            (void)SZ_ReadByte(msg);
            (void)SZ_ReadByte(msg);
            break;

        case HW_SVC_UPDATE_PIV:
            (void)SZ_ReadLong(msg);
            break;

        default:
            Com_DPrintf("HW_CL: unknown svc opcode %d at %u/%u\n",
                        cmd, msg->readcount, msg->cursize);
            return;
        }
    }
}

/* =========================================================================
 * Client-Side Prediction & Renderer Entity Synchronization
 * ========================================================================= */

static void HW_CL_SetSolidEntities(hw_playermove_t *pm, const hw_cl_frame_t *frame)
{
    pm->numphysent = 1;
    memset(&pm->physents[0], 0, sizeof(pm->physents[0]));
    pm->physents[0].bsp = q1_cl.worldmodel;
    pm->physents[0].submodel = 0;
    pm->physents[0].info = 0;

    if (!frame || !q1_cl.worldmodel) return;

    const hw_packet_entities_t *pe_list = &frame->packet_entities;
    for (int i = 0; i < pe_list->num_entities && pm->numphysent < HW_MAX_PHYSENTS; i++) {
        const hw_entity_state_t *st = &pe_list->entities[i];
        if (st->modelindex <= 1 || st->modelindex >= HW_MAX_MODELS) continue;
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

    for (int i = 0; i < HW_MAX_CLIENTS && pm->numphysent < HW_MAX_PHYSENTS; i++) {
        if (i == hw_cl.playernum) continue;
        const hw_player_state_t *ps = &frame->playerstate[i];
        if (ps->messagenum != hw_cl.validsequence) continue;
        if (ps->flags & HW_PF_DEAD) continue;
        if (hw_cl.players[i].spectator) continue;

        qw_physent_t *pe = &pm->physents[pm->numphysent++];
        memset(pe, 0, sizeof(*pe));
        pe->bsp = NULL;
        pe->submodel = -1;
        VectorCopy(ps->origin, pe->origin);
        VectorCopy(hw_player_mins, pe->mins);
        VectorCopy(ps->crouched ? hw_player_maxs_crouch : hw_player_maxs, pe->maxs);
        pe->info = i + 1;
    }
}

static void HW_CL_PredictMove(void)
{
    if (hw_cl.state != HW_CA_ACTIVE || hw_cl.validsequence <= 0 || q1_cl.intermission) {
        return;
    }

    const hw_cl_frame_t *from = &hw_cl.frames[hw_cl.validsequence & HW_UPDATE_MASK];
    int target_slot = hw_cl.playernum;
    if (hw_cl.spectator && hw_cl.spec_track > 0 && hw_cl.spec_track <= HW_MAX_CLIENTS) {
        target_slot = hw_cl.spec_track - 1;
    }

    const hw_player_state_t *ps = &from->playerstate[target_slot];
    if (ps->messagenum != hw_cl.validsequence) {
        return;
    }

    if (hw_cl.demoplayback || (hw_cl_nopred && hw_cl_nopred->integer) ||
        (hw_cl.spectator && hw_cl.spec_track > 0)) {
        VectorCopy(ps->origin, hw_cl.simorg);
        VectorCopy(ps->velocity, hw_cl.simvel);
        if (hw_cl.spectator && hw_cl.spec_track > 0) {
            VectorCopy(ps->viewangles, hw_cl.simangles);
        }
        hw_cl.crouched = ps->crouched;
        hw_cl.sim_valid = true;
        return;
    }

    hw_playermove_t pm;
    memset(&pm, 0, sizeof(pm));
    VectorCopy(ps->origin, pm.origin);
    VectorCopy(ps->velocity, pm.velocity);
    VectorCopy(hw_cl.simangles, pm.angles);
    pm.dead          = (q1_cl.stats[Q1_STAT_HEALTH] <= 0);
    pm.spectator     = hw_cl.spectator;
    pm.crouched      = ps->crouched;
    pm.hasted        = hw_cl.hasted;
    pm.movetype      = hw_cl.movetype;
    pm.teleport_time = hw_cl.teleport_time;
    pm.realtime      = hw_cl.realtime;

    HW_CL_SetSolidEntities(&pm, from);

    qw_movevars_t mv = hw_cl.movevars;
    mv.entgravity = hw_cl.entgravity;
    mv.maxspeed   = hw_cl.maxspeed;

    int start_seq = hw_cl.validsequence + 1;
    int end_seq   = hw_cl.netchan.outgoing_sequence;
    if (end_seq - start_seq > HW_UPDATE_BACKUP - 2) {
        start_seq = end_seq - (HW_UPDATE_BACKUP - 2);
    }
    for (int seq = start_seq; seq < end_seq; seq++) {
        hw_cl_frame_t *cf = &hw_cl.frames[seq & HW_UPDATE_MASK];
        if (cf->cmd.msec == 0) continue;
        pm.cmd = cf->cmd;
        HW_PlayerMove(&pm, &mv);
    }

    VectorCopy(pm.origin, hw_cl.simorg);
    VectorCopy(pm.velocity, hw_cl.simvel);
    hw_cl.onground = pm.onground;
    hw_cl.waterlevel = pm.waterlevel;
    hw_cl.sim_valid = true;
}

void HW_CL_SyncRenderEntities(void)
{
    if (hw_cl.state != HW_CA_ACTIVE) {
        return;
    }

    q1_cl.mtime[1] = q1_cl.mtime[0];
    q1_cl.mtime[0] = q1_cl.time;

    const hw_cl_frame_t *frame = (hw_cl.validsequence > 0)
                                     ? &hw_cl.frames[hw_cl.validsequence & HW_UPDATE_MASK]
                                     : NULL;

    int view_slot = hw_cl.playernum;
    if (hw_cl.spectator && hw_cl.spec_track > 0 && hw_cl.spec_track <= HW_MAX_CLIENTS) {
        view_slot = hw_cl.spec_track - 1;
    }
    q1_cl.viewentity = view_slot + 1;
    q1_cl.viewheight = hw_cl.crouched ? 22.0f : 50.0f;

    if (hw_cl.sim_valid) {
        q1_cl_entity_t *ve = Q1_CL_EnsureEntity(q1_cl.viewentity);
        if (ve) {
            VectorCopy(hw_cl.simorg, ve->origin);
            VectorCopy(hw_cl.simangles, ve->angles);
            ve->msgtime = q1_cl.mtime[0];
        }
        VectorCopy(hw_cl.simvel, q1_cl.velocity);
        q1_cl.onground = (hw_cl.onground != -1);
        q1_cl.inwater = (hw_cl.waterlevel >= 2);
        if (!hw_cl.demoplayback && !q1_cl.intermission) {
            VectorCopy(hw_cl.simangles, q1_cl.viewangles);
        }
    }

    if (!frame) return;

    /* 1. Sync active players (slots 1..32) */
    for (int i = 0; i < HW_MAX_CLIENTS; i++) {
        const hw_player_state_t *ps = &frame->playerstate[i];
        if (ps->messagenum != hw_cl.validsequence || hw_cl.players[i].spectator) {
            continue;
        }
        q1_cl_entity_t *ent = Q1_CL_EnsureEntity(i + 1);
        if (!ent) continue;

        if (i == view_slot && hw_cl.sim_valid) {
            VectorCopy(hw_cl.simorg, ent->origin);
            VectorCopy(hw_cl.simangles, ent->angles);
        } else {
            VectorCopy(ps->origin, ent->origin);
            VectorCopy(ps->viewangles, ent->angles);
        }
        ent->angles[0] /= -3.0f;
        ent->angles[2] = 0.0f;
        ent->modelindex = ps->modelindex;
        if (ent->frame != ps->onground) {
            ent->oldframe = ent->frame;
            ent->frame = ps->onground;
            ent->frame_start_time = q1_cl.time;
            ent->frame_interval = 0.1f;
        }
        ent->colormap  = i + 1;
        ent->skinnum   = ps->skinnum;
        ent->effects   = ps->effects;
        ent->scale     = HW_ScaleToQ1(ps->scale);
        ent->drawflags = (byte)ps->drawflags;
        ent->abslight  = ps->abslight;
        ent->msgtime   = q1_cl.mtime[0];
        if (R_EnhancedFX_IsEnabled()) {
            CL_EnhancedFX_TrackEntityMuzzleFlashes(i + 1, ent->origin, ent->angles,
                                                   ent->scale ? ((float)ent->scale / 16.0f) : 1.0f, NULL);
        }
    }

    /* 2. Sync packet entities (slots 33..511) */
    const bool efx_on = R_EnhancedFX_IsEnabled();
    const hw_packet_entities_t *pe_list = &frame->packet_entities;
    for (int i = 0; i < pe_list->num_entities; i++) {
        const hw_entity_state_t *st = &pe_list->entities[i];
        if (st->number <= HW_MAX_CLIENTS || st->number >= HW_MAX_WIRE_EDICTS) continue;
        q1_cl_entity_t *ent = Q1_CL_EnsureEntity(st->number);
        if (!ent) continue;

        vec3_t old_org;
        VectorCopy(ent->origin, old_org);
        bool had_prev = (ent->msgtime == q1_cl.mtime[1]);

        VectorCopy(st->origin, ent->origin);
        VectorCopy(st->angles, ent->angles);
        ent->modelindex = st->modelindex;
        if (ent->frame != st->frame) {
            ent->oldframe = ent->frame;
            ent->frame = st->frame;
            ent->frame_start_time = q1_cl.time;
            ent->frame_interval = 0.1f;
        }
        ent->colormap  = st->colormap;
        ent->skinnum   = st->skinnum;
        ent->effects   = st->effects;
        ent->scale     = HW_ScaleToQ1(st->scale);
        ent->drawflags = st->drawflags;
        ent->abslight  = st->abslight;
        ent->msgtime   = q1_cl.mtime[0];

        if (efx_on && st->modelindex > 1 && st->modelindex < HW_MAX_MODELS) {
            const char *mname = q1_cl.model_names[st->modelindex];
            CL_EnhancedFX_TrackEntityMuzzleFlashes(st->number, ent->origin, ent->angles,
                                                   ent->scale ? ((float)ent->scale / 16.0f) : 1.0f, NULL);
            CL_LiquidSplash_TrackEntity(st->number, (uint32_t)st->effects, 0u, mname,
                                        ent->origin, hw_cl.validsequence, (float)q1_cl.time);
            if (had_prev && VectorDistance(old_org, ent->origin) > 1.0f && VectorDistance(old_org, ent->origin) < 256.0f) {
                uint32_t mf = (uint32_t)Q1_ModelMeta_Flags(mname);
                if (mf & H2_MF_FIREBALL) {
                    CL_EnhancedFX_UpdateEntityTrail(st->number, old_org, ent->origin, CL_FX_TRAIL_FIREBALL, 0, 1.0f, NULL);
                    CL_EnhancedFX_UpdateEntityEmitter(st->number, ent->origin, CL_FX_EMITTER_ROCKET_GLOW, NULL);
                } else if (mf & H2_MF_ICE) {
                    static const float ice_rgb[3] = { 0.45f, 0.86f, 1.0f };
                    CL_EnhancedFX_UpdateEntityTrail(st->number, old_org, ent->origin, CL_FX_TRAIL_MAGIC,
                                                    CL_FX_PACK_RGB(115, 220, 255), 1.0f, ice_rgb);
                } else if (mf & (H2_MF_ACIDBALL | H2_MF_SPIT)) {
                    static const float acid_rgb[3] = { 0.28f, 0.96f, 0.24f };
                    CL_EnhancedFX_UpdateEntityTrail(st->number, old_org, ent->origin, CL_FX_TRAIL_MAGIC,
                                                    CL_FX_PACK_RGB(70, 245, 60), 0.9f, acid_rgb);
                } else if (mf & (H2_MF_VORP_MISSILE | H2_MF_MAGICMISSILE | H2_MF_SPELL)) {
                    static const float arcane_rgb[3] = { 0.42f, 0.65f, 1.0f };
                    CL_EnhancedFX_UpdateEntityTrail(st->number, old_org, ent->origin, CL_FX_TRAIL_MAGIC,
                                                    CL_FX_PACK_RGB(110, 165, 255), 1.0f, arcane_rgb);
                } else if (mf & (H2_MF_SET_STAFF | H2_MF_SCARAB)) {
                    static const float gold_rgb[3] = { 1.0f, 0.78f, 0.24f };
                    CL_EnhancedFX_UpdateEntityTrail(st->number, old_org, ent->origin, CL_FX_TRAIL_MAGIC,
                                                    CL_FX_PACK_RGB(255, 200, 60), 0.95f, gold_rgb);
                }
            }
        }
    }

    /* 3. Sync packed missiles / ravens into transient entity slots 512.. */
    for (int i = 0; i < hw_cl.num_missiles; i++) {
        const hw_cl_missile_t *m = &hw_cl.missiles[i];
        int midx = (m->type == 3) ? hw_cl.raven_model_idx
                 : (m->type == 4) ? hw_cl.raven2_model_idx
                 : hw_cl.ball_model_idx;
        if (midx <= 0) continue;
        q1_cl_entity_t *ent = Q1_CL_EnsureEntity(HW_MAX_WIRE_EDICTS + i);
        if (!ent) continue;
        vec3_t prev_m;
        VectorCopy(ent->origin, prev_m);
        bool had_m = (ent->msgtime == q1_cl.mtime[1]);
        VectorCopy(m->origin, ent->origin);
        VectorCopy(m->angles, ent->angles);
        ent->modelindex = midx;
        ent->frame = m->frame;
        ent->scale = HW_ScaleToQ1((m->type == 1) ? 10 : 100);
        ent->msgtime = q1_cl.mtime[0];
        if (efx_on && had_m && VectorDistance(prev_m, ent->origin) > 1.0f && VectorDistance(prev_m, ent->origin) < 192.0f) {
            static const float ice_rgb[3]    = { 0.48f, 0.88f, 1.0f };
            static const float magic_rgb[3]  = { 0.42f, 0.65f, 1.0f };
            static const float raven_rgb[3]  = { 0.65f, 0.30f, 0.92f };
            const float *tcol = (m->type == 1) ? ice_rgb : (m->type == 2 ? magic_rgb : raven_rgb);
            CL_EnhancedFX_UpdateEntityTrail(HW_MAX_WIRE_EDICTS + i, prev_m, ent->origin,
                                            CL_FX_TRAIL_MAGIC, 0, 0.85f, tcol);
        }
    }
    if (efx_on) {
        CL_LiquidSplash_FinishFrame(hw_cl.validsequence, (float)q1_cl.time);
    }
}

/* =========================================================================
 * Connectionless & Connected Packet Loop, Input Sampling
 * ========================================================================= */

static void HW_CL_SendConnectPacket(void)
{
    HW_CL_UpdateUserinfoFromCvars(false);
    hw_cl.connect_time = hw_cl.realtime;

    int has_portals = FS_FileExists("portals/pak3.pak") ? 1 : 0;
    HW_Netchan_OutOfBandPrint(QW_NS_CLIENT, &hw_cl.server_addr,
                              "connect %d \"%s\"\n", has_portals, hw_cl.userinfo);
    Com_Printf("Connecting to HexenWorld server %s...\n", hw_cl.servername);
}

static void HW_CL_ConnectionlessPacket(const qw_netadr_t *from, sizebuf_t *msg)
{
    msg->readcount = 4; /* skip -1 */
    int c = SZ_ReadByte(msg);
    if (c == HW_S2C_CONNECTION) {
        if (hw_cl.state >= HW_CA_CONNECTED) return;
        hw_cl.state = HW_CA_CONNECTED;
        q1_cls.state = Q1_CA_CONNECTED;
        hw_cl.connect_time = -1.0;
        HW_Netchan_Setup(QW_NS_CLIENT, &hw_cl.netchan, from);
        hw_cl.netchan.last_received = hw_cl.realtime;

        SZ_WriteByte(&hw_cl.netchan.message, HW_CLC_STRINGCMD);
        SZ_WriteString(&hw_cl.netchan.message, "new");
        Com_Printf("HexenWorld connection accepted by %s.\n", QW_NET_AdrToString(from));
    } else if (c == HW_A2C_PRINT) {
        const char *text = (const char *)(msg->data + msg->readcount);
        int rem = (int)(msg->cursize - msg->readcount);
        if (rem > 0) {
            Com_Printf("%.*s", rem, text);
        }
    } else if (c == HW_A2A_PING) {
        byte ack = HW_A2A_ACK;
        HW_NET_SendPacket(QW_NS_CLIENT, 1, &ack, from);
    }
}

static void HW_CL_ReadPackets(void)
{
    byte pkt_buf[HW_MAX_MSGLEN + HW_PACKET_HEADER];
    sizebuf_t msg;
    qw_netadr_t from;

    SZ_InitWrite(&msg, pkt_buf, sizeof(pkt_buf));
    while (HW_NET_GetPacket(QW_NS_CLIENT, &from, &msg)) {
        if (msg.cursize >= 4 && (int32_t)RL32(msg.data) == -1) {
            HW_CL_ConnectionlessPacket(&from, &msg);
            continue;
        }
        if (hw_cl.state < HW_CA_CONNECTED) continue;
        if (!QW_NET_CompareAdr(&from, &hw_cl.netchan.remote_address)) continue;

        if (!HW_Netchan_Process(&hw_cl.netchan, &msg, hw_cl.realtime)) {
            continue;
        }

        hw_cl.oldparsecount = hw_cl.parsecount;
        hw_cl.parsecount = hw_cl.netchan.incoming_sequence;
        hw_cl_frame_t *frame = &hw_cl.frames[hw_cl.parsecount & HW_UPDATE_MASK];
        frame->receivedtime = hw_cl.realtime;

        if (hw_cl.demorecording && msg.cursize > msg.readcount) {
            sizebuf_t payload;
            SZ_InitRead(&payload, msg.data + msg.readcount, msg.cursize - msg.readcount);
            HW_CL_WriteDemoMessage(&payload);
        }

        HW_CL_ParseServerMessage(&msg);
    }
}

static void HW_CL_SendCmd(double frametime)
{
    if (hw_cl.demoplayback || hw_cl.state < HW_CA_CONNECTED) {
        return;
    }

    int maxfps = hw_cl_maxfps ? Q_clip(hw_cl_maxfps->integer, 10, 200) : 72;
    double interval = 1.0 / (double)maxfps;
    if (hw_cl.state == HW_CA_ACTIVE && hw_cl.realtime - hw_cl.last_cmd_time < interval) {
        return;
    }

    double cmd_dt = (hw_cl.last_cmd_time > 0.0) ? (hw_cl.realtime - hw_cl.last_cmd_time) : frametime;
    int ms = Q_clip((int)floor(cmd_dt * 1000.0), 1, 250);
    if (hw_cl.last_cmd_time > 0.0 && cmd_dt <= 0.25) {
        hw_cl.last_cmd_time += (double)ms * 0.001;
    } else {
        hw_cl.last_cmd_time = hw_cl.realtime;
    }

    int slot = hw_cl.netchan.outgoing_sequence & HW_UPDATE_MASK;
    hw_cl_frame_t *frame = &hw_cl.frames[slot];
    frame->senttime = hw_cl.realtime;
    frame->receivedtime = -1.0;

    hw_usercmd_t *cmd = &frame->cmd;
    memset(cmd, 0, sizeof(*cmd));

    /* Sample shared Q1 client input state */
    vec3_t angles;
    float fwd = 0.0f, side = 0.0f, up = 0.0f;
    int buttons = 0, impulse = 0;
    CL_Q1_SampleInput(angles, &fwd, &side, &up, &buttons, &impulse);

    VectorCopy(angles, hw_cl.simangles);
    VectorCopy(angles, q1_cl.viewangles);
    VectorCopy(angles, cmd->angles);
    for (int i = 0; i < 3; i++) {
        cmd->angles[i] = (float)(((int)(cmd->angles[i] * 65536.0f / 360.0f)) & 65535) * (360.0f / 65536.0f);
    }

    if (++hw_cl.movemessages > 2 && !(q1_cl.stats[H2_STAT_ARTIFACT_ACTIVE] & HW_ARTFLAG_FROZEN)) {
        cmd->forwardmove = (int16_t)(Q_clip((int)fwd,  -508, 508) & ~3);
        cmd->sidemove    = (int16_t)(Q_clip((int)side, -508, 508) & ~3);
        cmd->upmove      = (int16_t)(Q_clip((int)up,   -508, 508) & ~3);
        cmd->buttons     = (byte)(buttons & 0xff);
        if (up < 0.0f) cmd->buttons |= 4; /* HexenWorld crouch button bit */
    }

    cmd->msec = (byte)ms;
    cmd->impulse = (byte)(impulse & 0xff);
    cmd->light_level = 128;

    byte buf_data[128];
    sizebuf_t buf;
    SZ_InitWrite(&buf, buf_data, sizeof(buf_data));

    SZ_WriteByte(&buf, HW_CLC_MOVE);
    HW_MSG_WriteUsercmd(&buf, &hw_cl.frames[(hw_cl.netchan.outgoing_sequence - 2) & HW_UPDATE_MASK].cmd, false);
    HW_MSG_WriteUsercmd(&buf, &hw_cl.frames[(hw_cl.netchan.outgoing_sequence - 1) & HW_UPDATE_MASK].cmd, false);
    HW_MSG_WriteUsercmd(&buf, cmd, true);

    if (hw_cl.netchan.outgoing_sequence - hw_cl.validsequence >= HW_UPDATE_BACKUP - 1) {
        hw_cl.validsequence = 0;
    }
    if (hw_cl.validsequence && !(hw_cl_nodelta && hw_cl_nodelta->integer) &&
        hw_cl.state == HW_CA_ACTIVE && !hw_cl.demorecording) {
        frame->delta_sequence = hw_cl.validsequence;
        SZ_WriteByte(&buf, HW_CLC_DELTA);
        SZ_WriteByte(&buf, hw_cl.validsequence & 255);
    } else {
        frame->delta_sequence = -1;
    }

    if (hw_cl.demorecording) {
        HW_CL_WriteDemoCmd(cmd);
    }

    HW_Netchan_Transmit(&hw_cl.netchan, (int)buf.cursize, buf.data, hw_cl.realtime);
}

/* =========================================================================
 * Public Client Lifecycle, Commands & Accessors
 * ========================================================================= */

void HW_CL_Connect(const char *host)
{
    if (!hw_cl.inited) HW_CL_Init();
    if (!host || !host[0]) {
        Com_Printf("Usage: connect <server[:port]>\n");
        return;
    }
    HW_CL_Disconnect();

    qw_netadr_t adr;
    if (!Q_stricmp(host, "local") || !Q_stricmp(host, "loopback")) {
        memset(&adr, 0, sizeof(adr));
        adr.type = QW_NA_LOOPBACK;
    } else if (!QW_NET_StringToAdr(host, &adr, HW_PORT_SERVER)) {
        Com_EPrintf("HW connect: bad address '%s'\n", host);
        return;
    }

    Q_strlcpy(hw_cl.servername, host, sizeof(hw_cl.servername));
    hw_cl.server_addr = adr;
    if (adr.type == QW_NA_IP) {
        HW_NET_EnsureClientSocket();
    }
    HW_CL_SendConnectPacket();
}

void HW_CL_Disconnect(void)
{
    if (!hw_cl.inited) return;

    hw_cl.connect_time = -1.0;
    if (hw_cl.download_file) {
        FS_CloseFile(hw_cl.download_file);
        hw_cl.download_file = 0;
    }
    if (hw_cl.demorecording) {
        HW_CL_StopDemo();
    }
    if (hw_cl.demoplayback) {
        HW_CL_StopPlayback();
    } else if (hw_cl.state >= HW_CA_CONNECTED) {
        byte final_pkt[8];
        final_pkt[0] = HW_CLC_STRINGCMD;
        memcpy(final_pkt + 1, "drop", 5);
        for (int i = 0; i < 3; i++) {
            HW_Netchan_Transmit(&hw_cl.netchan, 6, final_pkt, hw_cl.realtime);
        }
    }

    hw_cl.state = HW_CA_DISCONNECTED;
    hw_cl.siege.active = false;
    q1_cls.state = Q1_CA_DISCONNECTED;
    q1_cls.signon = 0;
    q1_cls.demoplayback = false;
    CL_Q1_SyncState(false, false, -1);
    S_StopAllSounds();
    Q1_CL_StopCDTrack();
}

void HW_CL_Frame(double frametime)
{
    if (!hw_cl.inited) return;
    if (frametime < 0.0) frametime = 0.0;
    if (frametime > 0.25) frametime = 0.25;

    hw_cl.realtime += frametime;
    if (hw_cl.demoplayback) {
        if (!hw_cl.demo_paused) {
            hw_cl.demo_time += frametime * (hw_cl.demo_speed > 0.0 ? hw_cl.demo_speed : 1.0);
        }
        hw_cl.time = hw_cl.demo_time;
        q1_cl.time = hw_cl.demo_time;
        HW_CL_ReadDemoPackets();
    } else {
        hw_cl.time += frametime;
        q1_cl.time = hw_cl.time;

        if (hw_cl.state == HW_CA_DISCONNECTED && hw_cl.connect_time >= 0.0 &&
            hw_cl.realtime - hw_cl.connect_time > 3.0) {
            HW_CL_SendConnectPacket();
        }
        HW_CL_ReadPackets();
        HW_CL_SendCmd(frametime);
    }

    if (hw_cl.state == HW_CA_ACTIVE) {
        HW_CL_PredictMove();
        HW_CL_SyncRenderEntities();
        H2_CL_RunEffects();
    }
}

bool HW_CL_IsConnected(void) { return hw_cl.state >= HW_CA_CONNECTED; }
bool HW_CL_IsActive(void)    { return hw_cl.state == HW_CA_ACTIVE; }

void HW_CL_ForwardToServer(void)
{
    if (hw_cl.state < HW_CA_CONNECTED || hw_cl.demoplayback) {
        Com_Printf("Can't \"%s\", not connected to a HexenWorld server.\n", Cmd_Argv(0));
        return;
    }
    char line[512];
    if (Cmd_Argc() > 1) {
        Q_snprintf(line, sizeof(line), "%s %s", Cmd_Argv(0), Cmd_Args());
    } else {
        Q_strlcpy(line, Cmd_Argv(0), sizeof(line));
    }
    SZ_WriteByte(&hw_cl.netchan.message, HW_CLC_STRINGCMD);
    SZ_WriteString(&hw_cl.netchan.message, line);
}

void HW_CL_Rcon_f(void)
{
    cvar_t *pass = Cvar_FindVar("rcon_password");
    if (!pass || !pass->string[0]) {
        Com_Printf("You must set 'rcon_password' before issuing an rcon command.\n");
        return;
    }
    qw_netadr_t to;
    if (hw_cl.state >= HW_CA_CONNECTED) {
        to = hw_cl.netchan.remote_address;
    } else {
        cvar_t *addr = Cvar_FindVar("rcon_address");
        if (!addr || !addr->string[0] || !QW_NET_StringToAdr(addr->string, &to, HW_PORT_SERVER)) {
            Com_Printf("Connect to a server or set 'rcon_address' first.\n");
            return;
        }
        HW_NET_EnsureClientSocket();
    }
    HW_Netchan_OutOfBandPrint(QW_NS_CLIENT, &to, "rcon %s %s", pass->string, Cmd_Args());
}

void HW_CL_OnGameChanged(void) {}
void HW_CL_RegisterMedia(void) {}

void HW_CL_SelectInventory(int inv_slot)
{
    if (hw_cl.state == HW_CA_ACTIVE && !hw_cl.demoplayback) {
        SZ_WriteByte(&hw_cl.netchan.message, HW_CLC_INV_SELECT);
        SZ_WriteByte(&hw_cl.netchan.message, inv_slot & 0xff);
    }
}

int HW_CL_GetMaxPlayers(void) { return HW_MAX_CLIENTS; }

const hw_player_info_t *HW_CL_GetPlayerInfo(int slot)
{
    if (slot < 0 || slot >= HW_MAX_CLIENTS) return NULL;
    return &hw_cl.players[slot];
}

const hw_siege_state_t *HW_CL_GetSiegeState(void)
{
    return &hw_cl.siege;
}

const char *HW_CL_GetServerInfoValue(const char *key)
{
    return QW_Info_ValueForKey(hw_cl.serverinfo, key);
}

bool   HW_CL_IsSpectator(void)      { return hw_cl.spectator; }
int    HW_CL_GetSpectatorTrack(void){ return hw_cl.spec_track; }
double HW_CL_GetRealTime(void)      { return hw_cl.realtime; }

/* =========================================================================
 * Client Console Commands (stuffed by server or invoked by user)
 * ========================================================================= */

static void HW_Cmd_FullServerInfo_f(void)
{
    if (Cmd_Argc() < 2) return;
    Q_strlcpy(hw_cl.serverinfo, Cmd_Argv(1), sizeof(hw_cl.serverinfo));
}

static void HW_Cmd_Skins_f(void)
{
    if (hw_cl.state < HW_CA_ONSERVER) return;
    hw_cl.state = HW_CA_ACTIVE;
    q1_cls.state = Q1_CA_CONNECTED;
    q1_cls.signon = Q1_SIGNONS;
    q1_cl.mapname_banner_time = 2.5;
    CL_Q1_SyncState(true, hw_cl.demoplayback, hw_cl.playernum);
    Con_Close(true);
    Q1_Menu_Close();
    H2_Menu_Close();
    SCR_EndLoadingPlaque();

    if (!hw_cl.demoplayback) {
        SZ_WriteByte(&hw_cl.netchan.message, HW_CLC_STRINGCMD);
        SZ_WriteString(&hw_cl.netchan.message, va("begin %i", hw_cl.servercount));
    }
}

static void HW_Cmd_Cmd_f(void)
{
    if (hw_cl.state < HW_CA_CONNECTED || hw_cl.demoplayback) return;
    SZ_WriteByte(&hw_cl.netchan.message, HW_CLC_STRINGCMD);
    SZ_WriteString(&hw_cl.netchan.message, Cmd_Args());
}

static void HW_Cmd_Changing_f(void)
{
    S_StopAllSounds();
    q1_cl.intermission = 0;
    hw_cl.state = HW_CA_CONNECTED;
    Com_Printf("Changing map...\n");
}

static void HW_Cmd_Reconnect_f(void)
{
    S_StopAllSounds();
    if (hw_cl.state == HW_CA_CONNECTED && !hw_cl.demoplayback) {
        SZ_WriteByte(&hw_cl.netchan.message, HW_CLC_STRINGCMD);
        SZ_WriteString(&hw_cl.netchan.message, "new");
        return;
    }
    if (hw_cl.servername[0]) {
        char host[256];
        Q_strlcpy(host, hw_cl.servername, sizeof(host));
        HW_CL_Connect(host);
    }
}

static void HW_Cmd_SetInfo_f(void)
{
    if (Cmd_Argc() == 1) {
        Com_Printf("HexenWorld userinfo:\n");
        Info_Print(hw_cl.userinfo);
        return;
    }
    if (Cmd_Argc() != 3) {
        Com_Printf("Usage: setinfo <key> <value>\n");
        return;
    }
    QW_Info_SetValueForKey(hw_cl.userinfo, Cmd_Argv(1), Cmd_Argv(2), sizeof(hw_cl.userinfo));
    if (hw_cl.state >= HW_CA_CONNECTED && !hw_cl.demoplayback) {
        HW_CL_ForwardToServer();
    }
}

static void HW_Cmd_Users_f(void)
{
    Com_Printf("userid frags ping class      team name\n");
    Com_Printf("------ ----- ---- ---------- ---- ----\n");
    for (int i = 0; i < HW_MAX_CLIENTS; i++) {
        const hw_player_info_t *pi = &hw_cl.players[i];
        if (!pi->name[0]) continue;
        Com_Printf("%6d %5d %4d %-10s %4d %s%s\n",
                   pi->userid, pi->frags, pi->ping,
                   H2_ClassName(pi->playerclass), pi->siege_team,
                   pi->name, pi->spectator ? " (s)" : "");
    }
}

static void HW_Cmd_Color_f(void)
{
    if (Cmd_Argc() == 1) {
        Com_Printf("\"color\" is \"%d %d\"\n",
                   hw_cl_topcolor ? hw_cl_topcolor->integer : 0,
                   hw_cl_bottomcolor ? hw_cl_bottomcolor->integer : 0);
        return;
    }
    int top = Q_clip(atoi(Cmd_Argv(1)), 0, 13);
    int bot = (Cmd_Argc() >= 3) ? Q_clip(atoi(Cmd_Argv(2)), 0, 13) : top;
    Cvar_SetInteger(hw_cl_topcolor, top, FROM_CONSOLE);
    Cvar_SetInteger(hw_cl_bottomcolor, bot, FROM_CONSOLE);
}

static void HW_Cmd_Download_f(void)
{
    if (Cmd_Argc() < 2 || hw_cl.state < HW_CA_ONSERVER || hw_cl.demoplayback) return;
    const char *path = Cmd_Argv(1);
    if (!QW_ValidateDownloadPath(path)) {
        Com_Printf("HW download: rejected unsafe path '%s'\n", path);
        return;
    }
    Q_strlcpy(hw_cl.download_name, path, sizeof(hw_cl.download_name));
    SZ_WriteByte(&hw_cl.netchan.message, HW_CLC_STRINGCMD);
    SZ_WriteString(&hw_cl.netchan.message, va("download %s", path));
}

static void HW_Cmd_Ptrack_f(void)
{
    hw_cl.spec_track = (Cmd_Argc() >= 2) ? Q_clip(atoi(Cmd_Argv(1)), 0, HW_MAX_CLIENTS) : 0;
    if (!hw_cl.demoplayback && hw_cl.state >= HW_CA_ONSERVER) {
        SZ_WriteByte(&hw_cl.netchan.message, HW_CLC_STRINGCMD);
        SZ_WriteString(&hw_cl.netchan.message, va("ptrack %d", hw_cl.spec_track));
    }
}

static void HW_Cmd_PlayerClass_f(void)
{
    if (Cmd_Argc() < 2) {
        int pc = hw_cl_playerclass ? hw_cl_playerclass->integer : 1;
        Com_Printf("playerclass is %d (%s)\n", pc, H2_ClassName(pc));
        return;
    }
    int pc = Q_clip(atoi(Cmd_Argv(1)), 1, HW_MAX_PLAYER_CLASS);
    Cvar_SetInteger(hw_cl_playerclass, pc, FROM_CONSOLE);
}

void HW_CL_Init(void)
{
    if (hw_cl.inited) return;
    memset(&hw_cl, 0, sizeof(hw_cl));
    HW_Netchan_Init();
    HW_Pmove_DefaultMovevars(&hw_cl.movevars);
    hw_cl.connect_time = -1.0;
    hw_cl.entgravity = 1.0f;
    hw_cl.maxspeed = 320.0f;
    hw_cl.hasted = 1.0f;
    hw_cl.movetype = Q1_MOVETYPE_WALK;
    hw_cl.demo_speed = 1.0;
    hw_cl.siege.keyholder = -1;
    hw_cl.siege.doc = -1;

    hw_cl_name        = Cvar_Get("name", "player", CVAR_ARCHIVE | CVAR_USERINFO);
    hw_cl_team        = Cvar_Get("team", "", CVAR_ARCHIVE | CVAR_USERINFO);
    hw_cl_skin        = Cvar_Get("skin", "", CVAR_ARCHIVE | CVAR_USERINFO);
    hw_cl_topcolor    = Cvar_Get("topcolor", "0", CVAR_ARCHIVE | CVAR_USERINFO);
    hw_cl_bottomcolor = Cvar_Get("bottomcolor", "0", CVAR_ARCHIVE | CVAR_USERINFO);
    hw_cl_playerclass = Cvar_Get("cl_playerclass", "1", CVAR_ARCHIVE | CVAR_USERINFO);
    hw_cl_rate        = Cvar_Get("rate", "10000", CVAR_ARCHIVE | CVAR_USERINFO);
    hw_cl_msg         = Cvar_Get("msg", "1", CVAR_ARCHIVE | CVAR_USERINFO);
    hw_cl_spectator   = Cvar_Get("spectator", "0", CVAR_USERINFO);
    hw_cl_password    = Cvar_Get("password", "", 0);
    hw_cl_nopred      = Cvar_Get("cl_nopred", "0", 0);
    hw_cl_nodelta     = Cvar_Get("cl_nodelta", "0", 0);
    hw_cl_maxfps      = Cvar_Get("cl_maxfps", "72", CVAR_ARCHIVE);
    hw_cl_talksounds  = Cvar_Get("talksounds", "1", CVAR_ARCHIVE);

    hw_cl_name->changed        = HW_CL_UserinfoCvarChanged;
    hw_cl_team->changed        = HW_CL_UserinfoCvarChanged;
    hw_cl_skin->changed        = HW_CL_UserinfoCvarChanged;
    hw_cl_topcolor->changed    = HW_CL_UserinfoCvarChanged;
    hw_cl_bottomcolor->changed = HW_CL_UserinfoCvarChanged;
    hw_cl_playerclass->changed = HW_CL_PlayerClassCvarChanged;
    hw_cl_rate->changed        = HW_CL_UserinfoCvarChanged;
    hw_cl_msg->changed         = HW_CL_UserinfoCvarChanged;

    static const struct {
        const char *name;
        xcommand_t  func;
    } hw_cl_cmds[] = {
        { "fullserverinfo", HW_Cmd_FullServerInfo_f },
        { "skins",          HW_Cmd_Skins_f },
        { "cmd",            HW_Cmd_Cmd_f },
        { "changing",       HW_Cmd_Changing_f },
        { "reconnect",      HW_Cmd_Reconnect_f },
        { "setinfo",        HW_Cmd_SetInfo_f },
        { "userinfo",       HW_Cmd_SetInfo_f },
        { "users",          HW_Cmd_Users_f },
        { "color",          HW_Cmd_Color_f },
        { "download",       HW_Cmd_Download_f },
        { "ptrack",         HW_Cmd_Ptrack_f },
        { "playerclass",    HW_Cmd_PlayerClass_f },
    };
    for (size_t i = 0; i < q_countof(hw_cl_cmds); i++) {
        Cmd_RemoveCommand(hw_cl_cmds[i].name);
        Cmd_AddCommand(hw_cl_cmds[i].name, hw_cl_cmds[i].func);
    }

    hw_cl.inited = true;
    HW_CL_UpdateUserinfoFromCvars(false);
}

void HW_CL_Shutdown(void)
{
    if (!hw_cl.inited) return;
    HW_CL_Disconnect();
    hw_cl.inited = false;
}

#endif /* USE_CLIENT */
