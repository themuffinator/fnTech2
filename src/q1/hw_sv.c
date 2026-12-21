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
#include "system/system.h"

#include <ctype.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define HW_STAT_ITEMS           15
#define HW_MAX_SIGNON_BUFFERS   64
#define HW_SIGNON_BUF_SIZE      512
#define HW_MAX_BACK_BUFFERS     16
#define HW_MAX_EFFECTS          256

typedef enum {
    HW_CS_FREE      = 0,
    HW_CS_ZOMBIE    = 1,
    HW_CS_CONNECTED = 2,
    HW_CS_SPAWNED   = 3,
} hw_client_state_t;

typedef struct {
    double                  senttime;
    float                   ping_time;
    int                     sent_seq;
    bool                    valid;
    hw_packet_entities_t    entities;
} hw_sv_frame_t;

typedef struct {
    float   health;
    float   level;
    float   intelligence;
    float   wisdom;
    float   strength;
    float   dexterity;
    float   bluemana;
    float   greenmana;
    float   experience;
    float   cnt_artifacts[H2_NUM_ARTIFACTS];
    float   artifact_active;
    float   artifact_low;
    float   movetype;
    float   cameramode;
    float   hasted;
    float   inventory;
    float   rings_active;
    float   rings_low;
    float   armor[4];
    float   ring_t[4];
    char    puzzles[8][16];
    float   max_health;
    float   max_mana;
    float   flags;
} hw_old_inv_t;

typedef struct {
    hw_client_state_t   state;
    int                 userid;
    int                 protocol;
    int                 portals;
    char                userinfo[HW_MAX_INFO_STRING];
    char                name[HW_MAX_SCOREBOARDNAME];
    int                 messagelevel;
    bool                spectator;
    int                 spec_track;
    int                 playerclass;
    int                 next_playerclass;
    int                 siege_team;

    hw_netchan_t        netchan;
    bool                send_message;
    bool                drop;
    bool                sendinfo;
    bool                send_all_v;
    double              connection_started;
    double              localtime;
    int                 chokecount;
    int                 delta_sequence;
    int                 old_frags;
    int                 oldbuttons;
    float               entgravity;
    float               maxspeed;

    hw_usercmd_t        lastcmd;
    q1_edict_t          *edict;
    float               spawn_parms[Q1_NUM_SPAWN_PARMS];
    int                 stats[32];
    hw_old_inv_t        old_v;

    sizebuf_t           datagram;
    byte                datagram_buf[HW_MAX_DATAGRAM];

    int                 num_backbuf;
    int                 backbuf_size[HW_MAX_BACK_BUFFERS];
    byte                backbuf_data[HW_MAX_BACK_BUFFERS][HW_MAX_MSGLEN];

    hw_sv_frame_t       frames[HW_UPDATE_BACKUP];

    byte                *download;
    int                 downloadsize;
    int                 downloadcount;
} hw_sv_client_t;

static struct {
    bool                inited;
    bool                signon_overflow_warned;
    int                 spawncount;
    int                 next_userid;
    double              realtime;
    double              next_physics_time;
    double              next_ping_update;

    char                info[HW_MAX_SERVERINFO_STRING];
    char                localinfo[HW_MAX_LOCALINFO_STRING];
    char                midi_name[64];
    int                 cd_track;
    int                 playermodel_idx[HW_MAX_PLAYER_CLASS];
    int                 magicmiss_idx;

    int                 num_signon_buffers;
    int                 signon_buffer_size[HW_MAX_SIGNON_BUFFERS];
    byte                signon_buffers[HW_MAX_SIGNON_BUFFERS][HW_SIGNON_BUF_SIZE];
    sizebuf_t           signon;

    sizebuf_t           datagram;
    byte                datagram_buf[HW_MAX_DATAGRAM];

    sizebuf_t           reliable_datagram;
    byte                reliable_datagram_buf[HW_MAX_MSGLEN];

    sizebuf_t           multicast;
    byte                multicast_buf[HW_MAX_MSGLEN];

    hw_entity_state_t   baselines[HW_MAX_WIRE_EDICTS];
    hw_sv_client_t      clients[HW_MAX_CLIENTS];
    qw_movevars_t       movevars;

    /* Siege state tracking */
    int                 def_losses;
    int                 att_losses;
    int                 keyholder;
    int                 doc;
    uint32_t            seed;
    int                 next_effect_id;
    int                 next_multieffect_id;

    /* Active RCON / OOB output redirection */
    int                 redirect_mode;      /* 0=none, 1=client, 2=packet */
    hw_sv_client_t      *redirect_client;
    qw_netadr_t         redirect_adr;
    char                redirect_buf[4096];

    /* Cached effect payloads for clc_get_effect */
    byte                effect_payload[HW_MAX_EFFECTS][128];
    int                 effect_len[HW_MAX_EFFECTS];
} hw_sv;

/* HexenWorld server cvars */
static cvar_t *hw_sv_hostname;
static cvar_t *hw_sv_maxclients;
static cvar_t *hw_sv_maxspectators;
static cvar_t *hw_sv_password;
static cvar_t *hw_sv_spectator_password;
static cvar_t *hw_sv_rcon_password;
static cvar_t *hw_sv_deathmatch;
static cvar_t *hw_sv_coop;
static cvar_t *hw_sv_teamplay;
static cvar_t *hw_sv_timelimit;
static cvar_t *hw_sv_fraglimit;
static cvar_t *hw_sv_dmMode;
static cvar_t *hw_sv_randomclass;
static cvar_t *hw_sv_damageScale;
static cvar_t *hw_sv_meleeDamScale;
static cvar_t *hw_sv_shyRespawn;
static cvar_t *hw_sv_spartanPrint;
static cvar_t *hw_sv_manaScale;
static cvar_t *hw_sv_tomeMode;
static cvar_t *hw_sv_tomeRespawn;
static cvar_t *hw_sv_w2Respawn;
static cvar_t *hw_sv_altRespawn;
static cvar_t *hw_sv_fixedLevel;
static cvar_t *hw_sv_autoItems;
static cvar_t *hw_sv_easyFourth;
static cvar_t *hw_sv_patternRunner;
static cvar_t *hw_sv_exp_mult;
static cvar_t *hw_sv_maxspeed;
static cvar_t *hw_sv_spectatormaxspeed;
static cvar_t *hw_sv_gravity;
static cvar_t *hw_sv_stopspeed;
static cvar_t *hw_sv_accelerate;
static cvar_t *hw_sv_airaccelerate;
static cvar_t *hw_sv_wateraccelerate;
static cvar_t *hw_sv_friction;
static cvar_t *hw_sv_waterfriction;
static cvar_t *hw_sv_mintic;
static cvar_t *hw_sv_maxtic;
static cvar_t *hw_sv_timeout;
static cvar_t *hw_sv_zombietime;
static cvar_t *hw_sv_allow_download;
static cvar_t *hw_sv_allow_download_maps;
static cvar_t *hw_sv_allow_download_models;
static cvar_t *hw_sv_allow_download_sounds;
static cvar_t *hw_sv_allow_download_skins;
static cvar_t *hw_sv_spectalk;
static cvar_t *hw_sv_protocol;

static hw_sv_client_t *hw_host_client = NULL;

/* =========================================================================
 * Helpers: Redirect Print, Reliable Queueing, Ping, Serverinfo
 * ========================================================================= */

static void HW_SV_ClientReliableCheckBlock(hw_sv_client_t *cl, int maxsize)
{
    if (!cl) return;
    if (cl->num_backbuf > 0 || cl->netchan.message.cursize + (size_t)maxsize > cl->netchan.message.maxsize) {
        int idx = cl->num_backbuf - 1;
        if (idx >= 0 && cl->backbuf_size[idx] + maxsize <= HW_MAX_MSGLEN) {
            return;
        }
        if (cl->num_backbuf >= HW_MAX_BACK_BUFFERS) {
            cl->drop = true;
            return;
        }
        cl->backbuf_size[cl->num_backbuf] = 0;
        cl->num_backbuf++;
    }
}

static sizebuf_t *HW_SV_ClientReliableWriteBuf(hw_sv_client_t *cl, int maxsize, sizebuf_t *tmp)
{
    HW_SV_ClientReliableCheckBlock(cl, maxsize);
    if (cl->num_backbuf > 0) {
        int idx = cl->num_backbuf - 1;
        SZ_InitWrite(tmp, cl->backbuf_data[idx], HW_MAX_MSGLEN);
        tmp->cursize = (uint32_t)cl->backbuf_size[idx];
        return tmp;
    }
    return &cl->netchan.message;
}

static void HW_SV_ClientReliableCommit(hw_sv_client_t *cl, sizebuf_t *sb)
{
    if (cl->num_backbuf > 0 && sb != &cl->netchan.message) {
        cl->backbuf_size[cl->num_backbuf - 1] = (int)sb->cursize;
    }
}

static void HW_SV_ClientWriteReliableBytes(hw_sv_client_t *cl, const byte *data, size_t len)
{
    if (!cl || !data || len == 0 || len > HW_MAX_MSGLEN) return;
    sizebuf_t tmp;
    sizebuf_t *sb = HW_SV_ClientReliableWriteBuf(cl, (int)len, &tmp);
    if (sb->maxsize - sb->cursize >= len) {
        SZ_Write(sb, data, len);
        HW_SV_ClientReliableCommit(cl, sb);
    }
}

static void HW_SV_RedirectPrintf(const char *fmt, ...) q_printf(1, 2);
static void HW_SV_RedirectPrintf(const char *fmt, ...)
{
    char text[1024];
    va_list args;
    va_start(args, fmt);
    Q_vsnprintf(text, sizeof(text), fmt, args);
    va_end(args);

    if (hw_sv.redirect_mode == 1 || hw_sv.redirect_mode == 2) {
        Q_strlcat(hw_sv.redirect_buf, text, sizeof(hw_sv.redirect_buf));
    } else {
        Com_Printf("%s", text);
    }
}

static void HW_SV_BeginRedirect(int mode, hw_sv_client_t *cl, const qw_netadr_t *adr)
{
    hw_sv.redirect_mode = mode;
    hw_sv.redirect_client = cl;
    if (adr) {
        hw_sv.redirect_adr = *adr;
    }
    hw_sv.redirect_buf[0] = '\0';
}

static void HW_SV_EndRedirect(void)
{
    if (hw_sv.redirect_mode == 1 && hw_sv.redirect_client && hw_sv.redirect_buf[0]) {
        HW_SV_ClientPrint((int)(hw_sv.redirect_client - hw_sv.clients),
                          HW_PRINT_HIGH, hw_sv.redirect_buf);
    } else if (hw_sv.redirect_mode == 2 && hw_sv.redirect_buf[0]) {
        HW_Netchan_OutOfBandPrint(QW_NS_SERVER, &hw_sv.redirect_adr,
                                  "%c%s", HW_A2C_PRINT, hw_sv.redirect_buf);
    }
    hw_sv.redirect_mode = 0;
    hw_sv.redirect_client = NULL;
    hw_sv.redirect_buf[0] = '\0';
}

static int HW_SV_CalcPing(const hw_sv_client_t *cl)
{
    if (!cl) return 0;
    if (cl->netchan.remote_address.type == QW_NA_LOOPBACK) {
        return 0;
    }
    float total = 0.0f;
    int count = 0;
    for (int i = 0; i < HW_UPDATE_BACKUP; i++) {
        if (cl->frames[i].ping_time > 0.0f) {
            total += cl->frames[i].ping_time;
            count++;
        }
    }
    if (!count) return 9999;
    return Q_clip((int)((total / (float)count) * 1000.0f), 0, 9999);
}

static void HW_SV_RefreshServerInfo(void)
{
    QW_Info_SetValueForStarKey(hw_sv.info, "*version", "0.15 fnTech2", sizeof(hw_sv.info));
    QW_Info_SetValueForStarKey(hw_sv.info, "*gamedir", FS_ServerGameDir(), sizeof(hw_sv.info));
    QW_Info_SetValueForKey(hw_sv.info, "hostname",
                           hw_sv_hostname ? hw_sv_hostname->string : "fnTech2 HexenWorld",
                           sizeof(hw_sv.info));
    QW_Info_SetValueForKey(hw_sv.info, "map", q1_sv.name, sizeof(hw_sv.info));
    QW_Info_SetValueForKey(hw_sv.info, "maxclients",
                           va("%d", hw_sv_maxclients ? hw_sv_maxclients->integer : 16),
                           sizeof(hw_sv.info));
    QW_Info_SetValueForKey(hw_sv.info, "deathmatch",
                           va("%d", hw_sv_deathmatch ? hw_sv_deathmatch->integer : 1),
                           sizeof(hw_sv.info));
    QW_Info_SetValueForKey(hw_sv.info, "teamplay",
                           va("%d", hw_sv_teamplay ? hw_sv_teamplay->integer : 0),
                           sizeof(hw_sv.info));
    QW_Info_SetValueForKey(hw_sv.info, "timelimit",
                           va("%d", hw_sv_timelimit ? hw_sv_timelimit->integer : 0),
                           sizeof(hw_sv.info));
    QW_Info_SetValueForKey(hw_sv.info, "fraglimit",
                           va("%d", hw_sv_fraglimit ? hw_sv_fraglimit->integer : 0),
                           sizeof(hw_sv.info));
    if (hw_sv_dmMode && hw_sv_dmMode->integer > 0) {
        QW_Info_SetValueForKey(hw_sv.info, "dmMode", va("%d", hw_sv_dmMode->integer), sizeof(hw_sv.info));
    } else {
        QW_Info_RemoveKey(hw_sv.info, "dmMode");
    }
}

static q_unused bool HW_SV_HasSiegeProgs(void)
{
    return q1_pr.h2_g.dmMode >= 0 && q1_pr.h2_f.siege_team >= 0;
}

static bool HW_SV_IsSiegeMode(void)
{
    return hw_sv_dmMode && hw_sv_dmMode->integer == HW_DM_SIEGE;
}

static void HW_SV_SyncMovevars(void)
{
    hw_sv.movevars.gravity           = hw_sv_gravity ? hw_sv_gravity->value : 800.0f;
    hw_sv.movevars.stopspeed         = hw_sv_stopspeed ? hw_sv_stopspeed->value : 100.0f;
    hw_sv.movevars.maxspeed          = hw_sv_maxspeed ? hw_sv_maxspeed->value : 320.0f;
    hw_sv.movevars.spectatormaxspeed = hw_sv_spectatormaxspeed ? hw_sv_spectatormaxspeed->value : 500.0f;
    hw_sv.movevars.accelerate        = hw_sv_accelerate ? hw_sv_accelerate->value : 10.0f;
    hw_sv.movevars.airaccelerate     = hw_sv_airaccelerate ? hw_sv_airaccelerate->value : 0.7f;
    hw_sv.movevars.wateraccelerate   = hw_sv_wateraccelerate ? hw_sv_wateraccelerate->value : 10.0f;
    hw_sv.movevars.friction          = hw_sv_friction ? hw_sv_friction->value : 6.0f;
    hw_sv.movevars.waterfriction     = hw_sv_waterfriction ? hw_sv_waterfriction->value : 1.0f;
    hw_sv.movevars.entgravity        = 1.0f;
}

static void HW_SV_SetGlobalFloat(int32_t ofs, float val)
{
    if (ofs >= 0 && q1_pr.globals && q1_pr.progs && ofs < q1_pr.progs->numglobals) {
        q1_pr.globals[ofs] = val;
    }
}

static float HW_SV_GetGlobalFloat(int32_t ofs, float def_val)
{
    if (ofs >= 0 && q1_pr.globals && q1_pr.progs && ofs < q1_pr.progs->numglobals) {
        return q1_pr.globals[ofs];
    }
    return def_val;
}

static void HW_SV_SyncHwGlobalsToVM(void)
{
    if (!q1_pr.progs || !q1_pr.globals) return;
    HW_SV_SetGlobalFloat(q1_pr.h2_g.dmMode,        hw_sv_dmMode ? hw_sv_dmMode->value : 0.0f);
    HW_SV_SetGlobalFloat(q1_pr.h2_g.max_players,   hw_sv_maxclients ? hw_sv_maxclients->value : 16.0f);
    HW_SV_SetGlobalFloat(q1_pr.h2_g.randomclass,   hw_sv_randomclass ? hw_sv_randomclass->value : 0.0f);
    HW_SV_SetGlobalFloat(q1_pr.h2_g.damageScale,   hw_sv_damageScale ? hw_sv_damageScale->value : 1.0f);
    HW_SV_SetGlobalFloat(q1_pr.h2_g.meleeDamScale, hw_sv_meleeDamScale ? hw_sv_meleeDamScale->value : 0.66f);
    HW_SV_SetGlobalFloat(q1_pr.h2_g.shyRespawn,    hw_sv_shyRespawn ? hw_sv_shyRespawn->value : 0.0f);
    HW_SV_SetGlobalFloat(q1_pr.h2_g.spartanPrint,  hw_sv_spartanPrint ? hw_sv_spartanPrint->value : 1.0f);
    HW_SV_SetGlobalFloat(q1_pr.h2_g.manaScale,     hw_sv_manaScale ? hw_sv_manaScale->value : 1.0f);
    HW_SV_SetGlobalFloat(q1_pr.h2_g.tomeMode,      hw_sv_tomeMode ? hw_sv_tomeMode->value : 0.0f);
    HW_SV_SetGlobalFloat(q1_pr.h2_g.tomeRespawn,   hw_sv_tomeRespawn ? hw_sv_tomeRespawn->value : 0.0f);
    HW_SV_SetGlobalFloat(q1_pr.h2_g.w2Respawn,     hw_sv_w2Respawn ? hw_sv_w2Respawn->value : 0.0f);
    HW_SV_SetGlobalFloat(q1_pr.h2_g.altRespawn,    hw_sv_altRespawn ? hw_sv_altRespawn->value : 0.0f);
    HW_SV_SetGlobalFloat(q1_pr.h2_g.fixedLevel,    hw_sv_fixedLevel ? hw_sv_fixedLevel->value : 0.0f);
    HW_SV_SetGlobalFloat(q1_pr.h2_g.autoItems,     hw_sv_autoItems ? hw_sv_autoItems->value : 0.0f);
    HW_SV_SetGlobalFloat(q1_pr.h2_g.easyFourth,    hw_sv_easyFourth ? hw_sv_easyFourth->value : 0.0f);
    HW_SV_SetGlobalFloat(q1_pr.h2_g.patternRunner, hw_sv_patternRunner ? hw_sv_patternRunner->value : 0.0f);
    HW_SV_SetGlobalFloat(q1_pr.h2_g.exp_mult,      hw_sv_exp_mult ? hw_sv_exp_mult->value : 1.0f);
    HW_SV_SetGlobalFloat(q1_pr.h2_g.defLosses,     (float)hw_sv.def_losses);
    HW_SV_SetGlobalFloat(q1_pr.h2_g.attLosses,     (float)hw_sv.att_losses);
}

static const char *HW_SV_GetLevelname(void)
{
    if (q1_sv.edicts && q1_pr.progs) {
        q1_edict_t *world = Q1_EDICT_NUM(0);
        int msg_idx = (int)world->v.message;
        if (msg_idx > 0 && msg_idx <= H2_Strings_Count()) {
            const char *s = H2_Strings_Get(msg_idx - 1);
            if (s && s[0]) return s;
        }
        const char *nn = Q1_PR_GetString(world->v.netname);
        if (nn && nn[0]) return nn;
    }
    return q1_sv.name;
}

static void HW_SV_FullClientUpdate(hw_sv_client_t *client, sizebuf_t *buf)
{
    if (!client || !buf) return;
    int slot = (int)(client - hw_sv.clients);
    int level = 1;
    if (client->edict && q1_pr.progs) {
        level = Q_clip((int)H2_E_GetFloat(client->edict, q1_pr.h2_f.level, 1.0f), 0, 31);
    }
    int pclass = Q_clip(client->playerclass, 0, 7);

    SZ_WriteByte(buf, HW_SVC_UPDATEDMINFO);
    SZ_WriteByte(buf, slot);
    SZ_WriteShort(buf, client->old_frags);
    SZ_WriteByte(buf, ((pclass & 7) << 5) | (level & 31));

    if (HW_SV_IsSiegeMode()) {
        int tl = hw_sv_timelimit ? (int)ceilf(hw_sv_timelimit->value) : 0;
        int fl = hw_sv_fraglimit ? (int)ceilf(hw_sv_fraglimit->value) : 0;
        SZ_WriteByte(buf, HW_SVC_UPDATESIEGEINFO);
        SZ_WriteByte(buf, Q_clip(tl, 0, 255));
        SZ_WriteByte(buf, Q_clip(fl, 0, 255));

        SZ_WriteByte(buf, HW_SVC_UPDATESIEGETEAM);
        SZ_WriteByte(buf, slot);
        SZ_WriteByte(buf, client->siege_team & 0xff);

        int dl = (int)HW_SV_GetGlobalFloat(q1_pr.h2_g.defLosses, (float)hw_sv.def_losses);
        int al = (int)HW_SV_GetGlobalFloat(q1_pr.h2_g.attLosses, (float)hw_sv.att_losses);
        SZ_WriteByte(buf, HW_SVC_UPDATESIEGELOSSES);
        SZ_WriteByte(buf, Q_clip(dl, 0, 255));
        SZ_WriteByte(buf, Q_clip(al, 0, 255));

        SZ_WriteByte(buf, HW_SVC_TIME);
        Q1_MSG_WriteFloat(buf, (float)q1_sv.time);
    }

    SZ_WriteByte(buf, HW_SVC_UPDATEPING);
    SZ_WriteByte(buf, slot);
    SZ_WriteShort(buf, HW_SV_CalcPing(client));

    SZ_WriteByte(buf, HW_SVC_UPDATEENTERTIME);
    SZ_WriteByte(buf, slot);
    Q1_MSG_WriteFloat(buf, (float)(hw_sv.realtime - client->connection_started));

    char clean_info[HW_MAX_INFO_STRING];
    Q_strlcpy(clean_info, client->userinfo, sizeof(clean_info));
    QW_Info_RemovePrefixedKeys(clean_info, '_');

    SZ_WriteByte(buf, HW_SVC_UPDATEUSERINFO);
    SZ_WriteByte(buf, slot);
    SZ_WriteLong(buf, client->userid);
    SZ_WriteString(buf, clean_info);
}

static void HW_SV_ExtractFromUserinfo(hw_sv_client_t *cl)
{
    const char *val = QW_Info_ValueForKey(cl->userinfo, "name");
    if (!val[0]) {
        val = "unnamed";
        QW_Info_SetValueForKey(cl->userinfo, "name", val, sizeof(cl->userinfo));
    }
    Q_strlcpy(cl->name, val, sizeof(cl->name));
    if (cl->edict && q1_pr.progs) {
        cl->edict->v.netname = Q1_PR_SetEngineString(cl->name);
    }

    val = QW_Info_ValueForKey(cl->userinfo, "rate");
    if (val[0]) {
        int r = Q_clip(atoi(val), 500, 100000);
        cl->netchan.rate = 1.0 / (double)r;
    }

    val = QW_Info_ValueForKey(cl->userinfo, "msg");
    if (val[0]) {
        cl->messagelevel = atoi(val);
    }

    val = QW_Info_ValueForKey(cl->userinfo, "playerclass");
    if (val[0]) {
        int pc = Q_clip(atoi(val), 1, HW_MAX_PLAYER_CLASS);
        cl->next_playerclass = pc;
        if (cl->playerclass <= 0) {
            cl->playerclass = pc;
        }
        if (cl->edict && q1_pr.progs) {
            if (q1_pr.h2_f.next_playerclass >= 0) {
                H2_E_SetFloat(cl->edict, q1_pr.h2_f.next_playerclass, (float)pc);
            }
            if (q1_pr.h2_f.playerclass >= 0 && H2_E_GetFloat(cl->edict, q1_pr.h2_f.playerclass, 0.0f) <= 0.0f) {
                H2_E_SetFloat(cl->edict, q1_pr.h2_f.playerclass, (float)cl->playerclass);
            }
        }
    } else if (cl->playerclass <= 0) {
        cl->playerclass = 1;
        cl->next_playerclass = 1;
    }
}

static void HW_SV_DropClient(hw_sv_client_t *drop)
{
    if (!drop || drop->state == HW_CS_FREE || drop->state == HW_CS_ZOMBIE) {
        return;
    }

    byte disc[2] = { HW_SVC_DISCONNECT, 0 };
    HW_SV_ClientWriteReliableBytes(drop, disc, 1);

    if (drop->state == HW_CS_SPAWNED && q1_pr.progs && drop->edict) {
        q1_pr.global_struct->time = (float)q1_sv.time;
        q1_pr.global_struct->self = Q1_EDICT_TO_PROG(drop->edict);
        if (drop->spectator) {
            if (q1_pr.fn_SpectatorDisconnect) {
                Q1_PR_ExecuteProgram(q1_pr.fn_SpectatorDisconnect);
            }
        } else if (q1_pr.global_struct->ClientDisconnect) {
            Q1_PR_ExecuteProgram(q1_pr.global_struct->ClientDisconnect);
        }
    }

    Com_Printf("HexenWorld %s '%s' removed\n",
               drop->spectator ? "Spectator" : "Client", drop->name);

    if (drop->download) {
        Z_Free(drop->download);
        drop->download = NULL;
    }

    drop->state = HW_CS_ZOMBIE;
    drop->connection_started = hw_sv.realtime;
    drop->old_frags = 0;
    if (drop->edict) {
        drop->edict->v.frags = 0.0f;
    }
    drop->name[0] = '\0';
    drop->userinfo[0] = '\0';
    drop->siege_team = 0;
    drop->playerclass = 0;

    HW_SV_FullClientUpdate(drop, &hw_sv.reliable_datagram);
}

/* =========================================================================
 * Builtin Server Hooks (called by hw_pr_cmds.c)
 * ========================================================================= */

sizebuf_t *HW_SV_WriteDest(int dest)
{
    switch (dest) {
    case Q1_MSG_BROADCAST:
        return &hw_sv.datagram;
    case Q1_MSG_ONE: {
        int entnum = Q1_NUM_FOR_EDICT(Q1_PROG_TO_EDICT(q1_pr.global_struct->msg_entity));
        if (entnum >= 1 && entnum <= HW_MAX_CLIENTS) {
            hw_sv_client_t *cl = &hw_sv.clients[entnum - 1];
            if (cl->state >= HW_CS_CONNECTED) {
                return &cl->netchan.message;
            }
        }
        return &hw_sv.datagram;
    }
    case Q1_MSG_ALL:
        return &hw_sv.reliable_datagram;
    case Q1_MSG_INIT:
        return &hw_sv.signon;
    case QW_MSG_MULTICAST:
        return &hw_sv.multicast;
    default:
        return &hw_sv.datagram;
    }
}

/* PVS / PHS helpers using shared BSP_PointLeaf / BSP_ClusterVis */
static visrow_t hw_fatpvs;
static int      hw_fatbytes;

static void HW_SV_AddToFatPVS(const vec3_t org, const mnode_t *node)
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
                for (; i + 8 <= hw_fatbytes; i += 8) {
                    uint64_t a, b;
                    memcpy(&a, hw_fatpvs.b + i, 8);
                    memcpy(&b, src + i, 8);
                    a |= b;
                    memcpy(hw_fatpvs.b + i, &a, 8);
                }
                for (; i < hw_fatbytes; i++) {
                    hw_fatpvs.b[i] |= src[i];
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
            HW_SV_AddToFatPVS(org, node->children[0]);
            node = node->children[1];
        }
    }
}

static const byte *HW_SV_FatPVS(const vec3_t org)
{
    if (!q1_sv.worldmodel || !q1_sv.worldmodel->vis) {
        memset(hw_fatpvs.b, 0xff, sizeof(hw_fatpvs.b));
        return hw_fatpvs.b;
    }
    hw_fatbytes = q1_sv.worldmodel->visrowsize;
    if (hw_fatbytes > (int)sizeof(hw_fatpvs.b)) {
        hw_fatbytes = (int)sizeof(hw_fatpvs.b);
    }
    memset(hw_fatpvs.b, 0, (size_t)hw_fatbytes);
    HW_SV_AddToFatPVS(org, q1_sv.worldmodel->nodes);
    return hw_fatpvs.b;
}

void HW_SV_Multicast(const vec3_t origin, int to)
{
    if (hw_sv.multicast.cursize == 0) {
        return;
    }

    bool reliable = (to == QW_MULTICAST_ALL_R || to == QW_MULTICAST_PHS_R || to == QW_MULTICAST_PVS_R);
    bool check_vis = (to == QW_MULTICAST_PVS || to == QW_MULTICAST_PVS_R ||
                      to == QW_MULTICAST_PHS || to == QW_MULTICAST_PHS_R);
    int vis_type = (to == QW_MULTICAST_PHS || to == QW_MULTICAST_PHS_R) ? DVIS_PHS : DVIS_PVS;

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

    for (int i = 0; i < HW_MAX_CLIENTS; i++) {
        hw_sv_client_t *cl = &hw_sv.clients[i];
        if (cl->state != HW_CS_SPAWNED) {
            continue;
        }
        if (vis_bits && cl->edict) {
            vec3_t org;
            VectorAdd(cl->edict->v.origin, cl->edict->v.view_ofs, org);
            const mleaf_t *l2 = BSP_PointLeaf(q1_sv.worldmodel->nodes, org);
            if (l2 && l2->cluster >= 0 && !Q_IsBitSet(vis_bits, l2->cluster)) {
                continue;
            }
        }
        if (reliable) {
            HW_SV_ClientWriteReliableBytes(cl, hw_sv.multicast.data, hw_sv.multicast.cursize);
        } else if (cl->datagram.maxsize - cl->datagram.cursize >= hw_sv.multicast.cursize) {
            SZ_Write(&cl->datagram, hw_sv.multicast.data, hw_sv.multicast.cursize);
        }
    }

    SZ_Clear(&hw_sv.multicast);
}

void HW_SV_StartSound(q1_edict_t *entity, int channel, const char *sample,
                      int volume, float attenuation)
{
    if (!entity || !sample || !sample[0]) {
        return;
    }
    int sound_num = Q1_SV_SoundIndex(sample);
    if (sound_num <= 0) {
        return;
    }

    int ent = Q1_NUM_FOR_EDICT(entity);
    bool reliable = false;
    if (channel & 8) {
        reliable = true;
        channel &= ~8;
    }
    channel &= 7;

    int field_mask = 0;
    volume = Q_clip(volume, 0, 255);
    if (volume != 255) field_mask |= HW_SND_VOLUME;
    if (attenuation != 1.0f) field_mask |= HW_SND_ATTENUATION;
    if (sound_num > 255) field_mask |= HW_SND_OVERFLOW;

    vec3_t origin;
    for (int i = 0; i < 3; i++) {
        origin[i] = entity->v.origin[i] + 0.5f * (entity->v.mins[i] + entity->v.maxs[i]);
    }

    int packed = ((ent & 0x3ff) << 3) | channel | field_mask;
    SZ_WriteByte(&hw_sv.multicast, HW_SVC_SOUND);
    SZ_WriteShort(&hw_sv.multicast, packed);
    if (field_mask & HW_SND_VOLUME) {
        SZ_WriteByte(&hw_sv.multicast, volume);
    }
    if (field_mask & HW_SND_ATTENUATION) {
        SZ_WriteByte(&hw_sv.multicast, Q_clip((int)(attenuation * 64.0f), 0, 255));
    }
    SZ_WriteByte(&hw_sv.multicast, sound_num & 0xff);
    for (int i = 0; i < 3; i++) {
        Q1_MSG_WriteCoord(&hw_sv.multicast, origin[i], 0);
    }

    HW_SV_Multicast(origin, reliable ? QW_MULTICAST_PHS_R : QW_MULTICAST_PHS);
}

void HW_SV_StopSound(q1_edict_t *entity, int channel)
{
    if (!entity) return;
    int ent = Q1_NUM_FOR_EDICT(entity);
    int packed = ((ent & 0x1fff) << 3) | (channel & 7);
    SZ_WriteByte(&hw_sv.reliable_datagram, HW_SVC_STOPSOUND);
    SZ_WriteShort(&hw_sv.reliable_datagram, packed);
}

void HW_SV_UpdateSoundPos(q1_edict_t *entity, int channel)
{
    if (!entity) return;
    int ent = Q1_NUM_FOR_EDICT(entity);
    int packed = ((ent & 0x1fff) << 3) | (channel & 7);
    SZ_WriteByte(&hw_sv.datagram, HW_SVC_SOUND_UPDATE_POS);
    SZ_WriteShort(&hw_sv.datagram, packed);
    for (int i = 0; i < 3; i++) {
        Q1_MSG_WriteCoord(&hw_sv.datagram, entity->v.origin[i], 0);
    }
}

void HW_SV_BroadcastPrint(int level, const char *text)
{
    if (!text) return;
    if (COM_DEDICATED) {
        Com_Printf("%s", text);
    }

    byte buf[2048];
    sizebuf_t sb;
    SZ_InitWrite(&sb, buf, sizeof(buf));
    SZ_WriteByte(&sb, HW_SVC_PRINT);
    SZ_WriteByte(&sb, level & 0xff);
    SZ_WriteString(&sb, text);

    for (int i = 0; i < HW_MAX_CLIENTS; i++) {
        hw_sv_client_t *cl = &hw_sv.clients[i];
        if (cl->state < HW_CS_CONNECTED) continue;
        if (level < cl->messagelevel) continue;
        HW_SV_ClientWriteReliableBytes(cl, sb.data, sb.cursize);
    }
}

void HW_SV_ClientPrint(int slot, int level, const char *text)
{
    if (slot < 0 || slot >= HW_MAX_CLIENTS || !text) return;
    hw_sv_client_t *cl = &hw_sv.clients[slot];
    if (cl->state < HW_CS_CONNECTED || level < cl->messagelevel) return;

    byte buf[2048];
    sizebuf_t sb;
    SZ_InitWrite(&sb, buf, sizeof(buf));
    SZ_WriteByte(&sb, HW_SVC_PRINT);
    SZ_WriteByte(&sb, level & 0xff);
    SZ_WriteString(&sb, text);
    HW_SV_ClientWriteReliableBytes(cl, sb.data, sb.cursize);
}

void HW_SV_IndexedPrint(int slot, int level, int str_index, bool broadcast)
{
    byte buf[8];
    sizebuf_t sb;
    SZ_InitWrite(&sb, buf, sizeof(buf));
    SZ_WriteByte(&sb, HW_SVC_INDEXED_PRINT);
    SZ_WriteByte(&sb, level & 0xff);
    SZ_WriteShort(&sb, str_index);

    if (broadcast) {
        for (int i = 0; i < HW_MAX_CLIENTS; i++) {
            hw_sv_client_t *cl = &hw_sv.clients[i];
            if (cl->state < HW_CS_CONNECTED || level < cl->messagelevel) continue;
            HW_SV_ClientWriteReliableBytes(cl, sb.data, sb.cursize);
        }
    } else if (slot >= 0 && slot < HW_MAX_CLIENTS) {
        hw_sv_client_t *cl = &hw_sv.clients[slot];
        if (cl->state >= HW_CS_CONNECTED && level >= cl->messagelevel) {
            HW_SV_ClientWriteReliableBytes(cl, sb.data, sb.cursize);
        }
    }
}

void HW_SV_NamePrint(int slot, int level, int name_slot, bool broadcast)
{
    byte buf[8];
    sizebuf_t sb;
    SZ_InitWrite(&sb, buf, sizeof(buf));
    SZ_WriteByte(&sb, HW_SVC_NAME_PRINT);
    SZ_WriteByte(&sb, level & 0xff);
    SZ_WriteByte(&sb, name_slot & 0xff);

    if (broadcast) {
        for (int i = 0; i < HW_MAX_CLIENTS; i++) {
            hw_sv_client_t *cl = &hw_sv.clients[i];
            if (cl->state < HW_CS_CONNECTED || level < cl->messagelevel) continue;
            HW_SV_ClientWriteReliableBytes(cl, sb.data, sb.cursize);
        }
    } else if (slot >= 0 && slot < HW_MAX_CLIENTS) {
        hw_sv_client_t *cl = &hw_sv.clients[slot];
        if (cl->state >= HW_CS_CONNECTED && level >= cl->messagelevel) {
            HW_SV_ClientWriteReliableBytes(cl, sb.data, sb.cursize);
        }
    }
}

void HW_SV_StuffCmd(int slot, const char *text)
{
    if (slot < 0 || slot >= HW_MAX_CLIENTS || !text) return;
    hw_sv_client_t *cl = &hw_sv.clients[slot];
    if (cl->state < HW_CS_CONNECTED) return;

    byte buf[1024];
    sizebuf_t sb;
    SZ_InitWrite(&sb, buf, sizeof(buf));
    SZ_WriteByte(&sb, HW_SVC_STUFFTEXT);
    SZ_WriteString(&sb, text);
    HW_SV_ClientWriteReliableBytes(cl, sb.data, sb.cursize);
}

void HW_SV_CenterPrint(int slot, const char *text)
{
    if (slot < 0 || slot >= HW_MAX_CLIENTS || !text) return;
    hw_sv_client_t *cl = &hw_sv.clients[slot];
    if (cl->state < HW_CS_CONNECTED) return;

    byte buf[1024];
    sizebuf_t sb;
    SZ_InitWrite(&sb, buf, sizeof(buf));
    SZ_WriteByte(&sb, HW_SVC_CENTERPRINT);
    SZ_WriteString(&sb, text);
    HW_SV_ClientWriteReliableBytes(cl, sb.data, sb.cursize);
}

void HW_SV_BroadcastCenterPrint(const char *text)
{
    if (!text) return;
    for (int i = 0; i < HW_MAX_CLIENTS; i++) {
        if (hw_sv.clients[i].state >= HW_CS_CONNECTED) {
            HW_SV_CenterPrint(i, text);
        }
    }
}

void HW_SV_PlaqueDraw(int slot, int str_index)
{
    if (slot < 0 || slot >= HW_MAX_CLIENTS) return;
    hw_sv_client_t *cl = &hw_sv.clients[slot];
    if (cl->state < HW_CS_CONNECTED) return;

    byte buf[8];
    sizebuf_t sb;
    SZ_InitWrite(&sb, buf, sizeof(buf));
    SZ_WriteByte(&sb, HW_SVC_PLAQUE);
    SZ_WriteShort(&sb, str_index);
    HW_SV_ClientWriteReliableBytes(cl, sb.data, sb.cursize);
}

void HW_SV_ChangeLevel(const char *mapname)
{
    if (!mapname || !mapname[0]) return;
    Com_Printf("HexenWorld changelevel -> %s\n", mapname);
    Cbuf_AddText(&cmd_buffer, va("map %s\n", mapname));
}

void HW_SV_SetSpawnParms(q1_edict_t *ent)
{
    int entnum = Q1_NUM_FOR_EDICT(ent);
    if (entnum < 1 || entnum > HW_MAX_CLIENTS) return;
    hw_sv_client_t *cl = &hw_sv.clients[entnum - 1];
    float *parms = &q1_pr.global_struct->parm1;
    for (int i = 0; i < Q1_NUM_SPAWN_PARMS; i++) {
        parms[i] = cl->spawn_parms[i];
    }
}

void HW_SV_LogFrag(q1_edict_t *killer, q1_edict_t *victim)
{
    int k = killer ? Q1_NUM_FOR_EDICT(killer) : 0;
    int v = victim ? Q1_NUM_FOR_EDICT(victim) : 0;
    if (k < 1 || k > HW_MAX_CLIENTS || v < 1 || v > HW_MAX_CLIENTS) return;
    Com_DPrintf("HW logfrag: %s -> %s\n",
                hw_sv.clients[k - 1].name, hw_sv.clients[v - 1].name);
}

const char *HW_SV_InfoKey(q1_edict_t *ent, const char *key)
{
    if (!key || !key[0]) return "";
    int entnum = ent ? Q1_NUM_FOR_EDICT(ent) : 0;
    if (entnum == 0) {
        const char *val = QW_Info_ValueForKey(hw_sv.info, key);
        if (!val[0]) {
            val = QW_Info_ValueForKey(hw_sv.localinfo, key);
        }
        return val;
    }
    if (entnum >= 1 && entnum <= HW_MAX_CLIENTS) {
        hw_sv_client_t *cl = &hw_sv.clients[entnum - 1];
        if (!strcmp(key, "ip")) {
            return QW_NET_BaseAdrToString(&cl->netchan.remote_address);
        }
        if (!strcmp(key, "ping")) {
            static char pbuf[16];
            Q_snprintf(pbuf, sizeof(pbuf), "%d", HW_SV_CalcPing(cl));
            return pbuf;
        }
        return QW_Info_ValueForKey(cl->userinfo, key);
    }
    return "";
}

static bool HW_SV_FlushSignon(size_t needed)
{
    if (hw_sv.signon.cursize + needed <= hw_sv.signon.maxsize) {
        if (hw_sv.signon.cursize < hw_sv.signon.maxsize - 96) {
            return true;
        }
    }
    if (hw_sv.num_signon_buffers >= HW_MAX_SIGNON_BUFFERS) {
        if (hw_sv.signon.cursize + needed <= hw_sv.signon.maxsize) {
            return true;
        }
        if (!hw_sv.signon_overflow_warned) {
            hw_sv.signon_overflow_warned = true;
            Com_WPrintf("HW_SV_FlushSignon: signon buffer pool (%d x %d) exhausted; dropping excess signon entries\n",
                        HW_MAX_SIGNON_BUFFERS, HW_SIGNON_BUF_SIZE);
        }
        return false;
    }
    hw_sv.signon_buffer_size[hw_sv.num_signon_buffers - 1] = (int)hw_sv.signon.cursize;
    SZ_InitWrite(&hw_sv.signon, hw_sv.signon_buffers[hw_sv.num_signon_buffers], HW_SIGNON_BUF_SIZE);
    hw_sv.num_signon_buffers++;
    return true;
}

void HW_SV_MakeStatic(q1_edict_t *ent)
{
    if (!ent) return;
    int modelidx = (int)ent->v.modelindex;
    if (modelidx <= 0 && ent->v.model) {
        modelidx = Q1_SV_ModelIndex(Q1_PR_GetString(ent->v.model));
    }
    if (!HW_SV_FlushSignon(24))
        return;
    SZ_WriteByte(&hw_sv.signon, HW_SVC_SPAWNSTATIC);
    SZ_WriteShort(&hw_sv.signon, modelidx);
    SZ_WriteByte(&hw_sv.signon, (int)ent->v.frame & 0xff);
    SZ_WriteByte(&hw_sv.signon, (int)ent->v.colormap & 0xff);
    SZ_WriteByte(&hw_sv.signon, (int)ent->v.skin & 0xff);
    SZ_WriteByte(&hw_sv.signon, (int)(H2_E_GetFloat(ent, q1_pr.h2_f.scale, 0.0f) * 100.0f) & 0xff);
    SZ_WriteByte(&hw_sv.signon, (int)H2_E_GetFloat(ent, q1_pr.h2_f.drawflags, 0.0f) & 0xff);
    SZ_WriteByte(&hw_sv.signon, (int)(H2_E_GetFloat(ent, q1_pr.h2_f.abslight, 0.0f) * 255.0f) & 0xff);
    for (int i = 0; i < 3; i++) {
        Q1_MSG_WriteCoord(&hw_sv.signon, ent->v.origin[i], 0);
        Q1_MSG_WriteAngle(&hw_sv.signon, ent->v.angles[i], 0);
    }
}

void HW_SV_AmbientSound(const vec3_t pos, const char *sample, float vol, float atten)
{
    if (!pos || !sample || !sample[0]) return;
    int soundnum = Q1_SV_SoundIndex(sample);
    if (soundnum <= 0) return;

    if (!HW_SV_FlushSignon(16))
        return;
    SZ_WriteByte(&hw_sv.signon, HW_SVC_SPAWNSTATICSOUND);
    for (int i = 0; i < 3; i++) {
        Q1_MSG_WriteCoord(&hw_sv.signon, pos[i], 0);
    }
    SZ_WriteByte(&hw_sv.signon, soundnum & 0xff);
    SZ_WriteByte(&hw_sv.signon, Q_clip((int)(vol * 255.0f), 0, 255));
    SZ_WriteByte(&hw_sv.signon, Q_clip((int)(atten * 64.0f), 0, 255));
}

void HW_SV_SetPlayerClass(q1_edict_t *ent, int playerclass)
{
    if (!ent) return;
    int entnum = Q1_NUM_FOR_EDICT(ent);
    if (entnum < 1 || entnum > HW_MAX_CLIENTS) return;
    hw_sv_client_t *cl = &hw_sv.clients[entnum - 1];
    cl->playerclass = Q_clip(playerclass, 1, HW_MAX_PLAYER_CLASS);
    H2_E_SetFloat(ent, q1_pr.h2_f.playerclass, (float)cl->playerclass);

    int level = Q_clip((int)H2_E_GetFloat(ent, q1_pr.h2_f.level, 1.0f), 0, 31);
    SZ_WriteByte(&hw_sv.reliable_datagram, HW_SVC_UPDATEPCLASS);
    SZ_WriteByte(&hw_sv.reliable_datagram, entnum - 1);
    SZ_WriteByte(&hw_sv.reliable_datagram, ((cl->playerclass & 7) << 5) | (level & 31));
}

void HW_SV_SetSiegeTeam(q1_edict_t *ent, int team)
{
    if (!ent) return;
    int entnum = Q1_NUM_FOR_EDICT(ent);
    if (entnum < 1 || entnum > HW_MAX_CLIENTS) return;
    hw_sv_client_t *cl = &hw_sv.clients[entnum - 1];
    cl->siege_team = Q_clip(team, 0, 2);
    H2_E_SetFloat(ent, q1_pr.h2_f.siege_team, (float)cl->siege_team);

    SZ_WriteByte(&hw_sv.reliable_datagram, HW_SVC_UPDATESIEGETEAM);
    SZ_WriteByte(&hw_sv.reliable_datagram, entnum - 1);
    SZ_WriteByte(&hw_sv.reliable_datagram, cl->siege_team & 0xff);
}

void HW_SV_UpdateSiegeInfo(void)
{
    int tl = hw_sv_timelimit ? (int)ceilf(hw_sv_timelimit->value) : 0;
    int fl = hw_sv_fraglimit ? (int)ceilf(hw_sv_fraglimit->value) : 0;
    hw_sv.def_losses = (int)HW_SV_GetGlobalFloat(q1_pr.h2_g.defLosses, (float)hw_sv.def_losses);
    hw_sv.att_losses = (int)HW_SV_GetGlobalFloat(q1_pr.h2_g.attLosses, (float)hw_sv.att_losses);

    SZ_WriteByte(&hw_sv.reliable_datagram, HW_SVC_UPDATESIEGEINFO);
    SZ_WriteByte(&hw_sv.reliable_datagram, Q_clip(tl, 0, 255));
    SZ_WriteByte(&hw_sv.reliable_datagram, Q_clip(fl, 0, 255));

    SZ_WriteByte(&hw_sv.reliable_datagram, HW_SVC_UPDATESIEGELOSSES);
    SZ_WriteByte(&hw_sv.reliable_datagram, Q_clip(hw_sv.def_losses, 0, 255));
    SZ_WriteByte(&hw_sv.reliable_datagram, Q_clip(hw_sv.att_losses, 0, 255));
}

void HW_SV_SendParticleExplosion(const vec3_t org, int color, int radius, int counter)
{
    SZ_WriteByte(&hw_sv.multicast, HW_SVC_PARTICLE_EXPLOSION);
    for (int i = 0; i < 3; i++) Q1_MSG_WriteCoord(&hw_sv.multicast, org[i], 0);
    SZ_WriteShort(&hw_sv.multicast, color);
    SZ_WriteShort(&hw_sv.multicast, radius);
    SZ_WriteShort(&hw_sv.multicast, Q_clip(counter, 1, 255));
    HW_SV_Multicast(org, QW_MULTICAST_PVS);
}

void HW_SV_SendParticle2(const vec3_t org, const vec3_t dmin, const vec3_t dmax,
                         int color, int type, int count)
{
    SZ_WriteByte(&hw_sv.multicast, HW_SVC_PARTICLE2);
    for (int i = 0; i < 3; i++) Q1_MSG_WriteCoord(&hw_sv.multicast, org[i], 0);
    for (int i = 0; i < 3; i++) Q1_MSG_WriteFloat(&hw_sv.multicast, dmin[i]);
    for (int i = 0; i < 3; i++) Q1_MSG_WriteFloat(&hw_sv.multicast, dmax[i]);
    SZ_WriteShort(&hw_sv.multicast, color);
    SZ_WriteByte(&hw_sv.multicast, Q_clip(count, 1, 255));
    SZ_WriteByte(&hw_sv.multicast, type & 0xff);
    HW_SV_Multicast(org, QW_MULTICAST_PVS);
}

void HW_SV_SendParticle3(const vec3_t org, const vec3_t box, int color, int type, int count)
{
    SZ_WriteByte(&hw_sv.multicast, HW_SVC_PARTICLE3);
    for (int i = 0; i < 3; i++) Q1_MSG_WriteCoord(&hw_sv.multicast, org[i], 0);
    for (int i = 0; i < 3; i++) SZ_WriteByte(&hw_sv.multicast, Q_clip((int)box[i], 0, 255));
    SZ_WriteShort(&hw_sv.multicast, color);
    SZ_WriteByte(&hw_sv.multicast, Q_clip(count, 1, 255));
    SZ_WriteByte(&hw_sv.multicast, type & 0xff);
    HW_SV_Multicast(org, QW_MULTICAST_PVS);
}

void HW_SV_SendParticle4(const vec3_t org, float radius, int color, int type, int count)
{
    SZ_WriteByte(&hw_sv.multicast, HW_SVC_PARTICLE4);
    for (int i = 0; i < 3; i++) Q1_MSG_WriteCoord(&hw_sv.multicast, org[i], 0);
    SZ_WriteByte(&hw_sv.multicast, Q_clip((int)radius, 0, 255));
    SZ_WriteShort(&hw_sv.multicast, color);
    SZ_WriteByte(&hw_sv.multicast, Q_clip(count, 1, 255));
    SZ_WriteByte(&hw_sv.multicast, type & 0xff);
    HW_SV_Multicast(org, QW_MULTICAST_PVS);
}

void HW_SV_SendRainEffect(const vec3_t org, const vec3_t e_size, float x_dir, float y_dir,
                          int color, int count)
{
    SZ_WriteByte(&hw_sv.datagram, HW_SVC_RAINEFFECT);
    for (int i = 0; i < 3; i++) Q1_MSG_WriteCoord(&hw_sv.datagram, org[i], 0);
    for (int i = 0; i < 3; i++) Q1_MSG_WriteCoord(&hw_sv.datagram, e_size[i], 0);
    Q1_MSG_WriteAngle(&hw_sv.datagram, x_dir, 0);
    Q1_MSG_WriteAngle(&hw_sv.datagram, y_dir, 0);
    SZ_WriteShort(&hw_sv.datagram, color);
    SZ_WriteShort(&hw_sv.datagram, Q_clip(count, 1, 512));
}

void HW_SV_SetSeed(int seed)
{
    hw_sv.seed = (uint32_t)seed;
}

float HW_SV_SeedRand(void)
{
    hw_sv.seed = hw_sv.seed * 0x15a4e35u + 1u;
    return (float)((hw_sv.seed >> 16) & 0x7fffu) / 32768.0f;
}

int HW_SV_GetMultiEffectId(void)
{
    int id = hw_sv.next_multieffect_id;
    hw_sv.next_multieffect_id = (hw_sv.next_multieffect_id + 1) & 0xff;
    return id;
}

void HW_SV_StartEffectFromMulticast(void)
{
    if (hw_sv.multicast.cursize == 0) {
        return;
    }
    int idx = (hw_sv.next_effect_id++) & 0xff;
    if (idx == 0) idx = (hw_sv.next_effect_id++) & 0xff;

    byte out[256];
    sizebuf_t sb;
    SZ_InitWrite(&sb, out, sizeof(out));
    SZ_WriteByte(&sb, HW_SVC_START_EFFECT);
    SZ_WriteByte(&sb, idx);
    size_t copy_len = min(hw_sv.multicast.cursize, sizeof(out) - 4u);
    SZ_Write(&sb, hw_sv.multicast.data, copy_len);

    if (sb.cursize <= sizeof(hw_sv.effect_payload[idx])) {
        memcpy(hw_sv.effect_payload[idx], sb.data, sb.cursize);
        hw_sv.effect_len[idx] = (int)sb.cursize;
    }
    SZ_Clear(&hw_sv.multicast);

    for (int i = 0; i < HW_MAX_CLIENTS; i++) {
        if (hw_sv.clients[i].state == HW_CS_SPAWNED) {
            HW_SV_ClientWriteReliableBytes(&hw_sv.clients[i], sb.data, sb.cursize);
        }
    }
}

void HW_SV_EndEffect(int idx)
{
    idx &= 0xff;
    hw_sv.effect_len[idx] = 0;
    SZ_WriteByte(&hw_sv.reliable_datagram, HW_SVC_END_EFFECT);
    SZ_WriteByte(&hw_sv.reliable_datagram, idx);
}

void HW_SV_TurnEffect(int idx, const vec3_t pos, const vec3_t vel)
{
    SZ_WriteByte(&hw_sv.reliable_datagram, HW_SVC_TURN_EFFECT);
    SZ_WriteByte(&hw_sv.reliable_datagram, idx & 0xff);
    Q1_MSG_WriteFloat(&hw_sv.reliable_datagram, (float)q1_sv.time);
    for (int i = 0; i < 3; i++) Q1_MSG_WriteCoord(&hw_sv.reliable_datagram, pos[i], 0);
    for (int i = 0; i < 3; i++) Q1_MSG_WriteCoord(&hw_sv.reliable_datagram, vel[i], 0);
}

void HW_SV_UpdateEffect(int idx, int type, int flags, const vec3_t pos, const vec3_t vel)
{
    SZ_WriteByte(&hw_sv.reliable_datagram, HW_SVC_UPDATE_EFFECT);
    SZ_WriteByte(&hw_sv.reliable_datagram, idx & 0xff);
    SZ_WriteByte(&hw_sv.reliable_datagram, type & 0xff);
    SZ_WriteByte(&hw_sv.reliable_datagram, flags & 0xff);
    for (int i = 0; i < 3; i++) Q1_MSG_WriteCoord(&hw_sv.reliable_datagram, pos[i], 0);
    for (int i = 0; i < 3; i++) Q1_MSG_WriteCoord(&hw_sv.reliable_datagram, vel[i], 0);
}

void HW_SV_MultiEffect(void)
{
    if (hw_sv.multicast.cursize == 0) {
        return;
    }
    byte out[512];
    sizebuf_t sb;
    SZ_InitWrite(&sb, out, sizeof(out));
    SZ_WriteByte(&sb, HW_SVC_MULTIEFFECT);
    size_t copy_len = min(hw_sv.multicast.cursize, sizeof(out) - 4u);
    SZ_Write(&sb, hw_sv.multicast.data, copy_len);
    SZ_Clear(&hw_sv.multicast);

    for (int i = 0; i < HW_MAX_CLIENTS; i++) {
        if (hw_sv.clients[i].state == HW_CS_SPAWNED) {
            HW_SV_ClientWriteReliableBytes(&hw_sv.clients[i], sb.data, sb.cursize);
        }
    }
}

/* =========================================================================
 * Inventory & Entity Delta Serialization (Protocol 24/25/26)
 * ========================================================================= */

static void HW_SV_WriteInventory(hw_sv_client_t *cl, q1_edict_t *ent, sizebuf_t *msg)
{
    if (!cl || !ent || !msg || !q1_pr.progs) {
        return;
    }

    hw_old_inv_t cur;
    memset(&cur, 0, sizeof(cur));
    cur.health         = ent->v.health;
    cur.level          = H2_E_GetFloat(ent, q1_pr.h2_f.level, 1.0f);
    cur.intelligence   = H2_E_GetFloat(ent, q1_pr.h2_f.intelligence, 10.0f);
    cur.wisdom         = H2_E_GetFloat(ent, q1_pr.h2_f.wisdom, 10.0f);
    cur.strength       = H2_E_GetFloat(ent, q1_pr.h2_f.strength, 10.0f);
    cur.dexterity      = H2_E_GetFloat(ent, q1_pr.h2_f.dexterity, 10.0f);
    cur.bluemana       = H2_E_GetFloat(ent, q1_pr.h2_f.bluemana, 0.0f);
    cur.greenmana      = H2_E_GetFloat(ent, q1_pr.h2_f.greenmana, 0.0f);
    cur.experience     = H2_E_GetFloat(ent, q1_pr.h2_f.experience, 0.0f);
    for (int i = 0; i < H2_NUM_ARTIFACTS; i++) {
        cur.cnt_artifacts[i] = H2_E_GetFloat(ent, q1_pr.h2_f.cnt_artifacts[i], 0.0f);
    }
    cur.artifact_active = H2_E_GetFloat(ent, q1_pr.h2_f.artifact_active, 0.0f);
    cur.artifact_low    = H2_E_GetFloat(ent, q1_pr.h2_f.artifact_low, 0.0f);
    cur.movetype        = ent->v.movetype;
    cur.cameramode      = H2_E_GetFloat(ent, q1_pr.h2_f.cameramode, 0.0f);
    cur.hasted          = H2_E_GetFloat(ent, q1_pr.h2_f.hasted, 0.0f);
    cur.inventory       = H2_E_GetFloat(ent, q1_pr.h2_f.inventory, 0.0f);
    cur.rings_active    = H2_E_GetFloat(ent, q1_pr.h2_f.rings_active, 0.0f);
    cur.rings_low       = H2_E_GetFloat(ent, q1_pr.h2_f.rings_low, 0.0f);
    for (int i = 0; i < 4; i++) {
        cur.armor[i]  = H2_E_GetFloat(ent, q1_pr.h2_f.armor[i], 0.0f);
        cur.ring_t[i] = H2_E_GetFloat(ent, q1_pr.h2_f.ring_t[i], 0.0f);
    }
    for (int i = 0; i < 8; i++) {
        const char *pz = H2_E_GetString(ent, q1_pr.h2_f.puzzle_inv[i]);
        Q_strlcpy(cur.puzzles[i], pz ? pz : "", sizeof(cur.puzzles[i]));
    }
    cur.max_health = ent->v.max_health > 0.0f ? ent->v.max_health : 100.0f;
    cur.max_mana   = H2_E_GetFloat(ent, q1_pr.h2_f.max_mana, 100.0f);
    cur.flags      = ent->v.flags;

    uint32_t sc1 = 0, sc2 = 0;
    if (cl->send_all_v) {
        sc1 = 0xffffffffu & ~HW_SC1_TELEPORT_TIME;
        sc2 = 0x003fffffu & ~(HW_SC2_HASTE_T | HW_SC2_TOME_T);
        if (ent->v.teleport_time > (float)q1_sv.time) {
            sc1 |= HW_SC1_TELEPORT_TIME;
        }
        cl->send_all_v = false;
    } else {
        if (cur.health != cl->old_v.health)                     sc1 |= HW_SC1_HEALTH;
        if (cur.level != cl->old_v.level)                       sc1 |= HW_SC1_LEVEL;
        if (cur.intelligence != cl->old_v.intelligence)         sc1 |= HW_SC1_INTELLIGENCE;
        if (cur.wisdom != cl->old_v.wisdom)                     sc1 |= HW_SC1_WISDOM;
        if (cur.strength != cl->old_v.strength)                 sc1 |= HW_SC1_STRENGTH;
        if (cur.dexterity != cl->old_v.dexterity)               sc1 |= HW_SC1_DEXTERITY;
        if (ent->v.teleport_time > (float)q1_sv.time)           sc1 |= HW_SC1_TELEPORT_TIME;
        if (cur.bluemana != cl->old_v.bluemana)                 sc1 |= HW_SC1_BLUEMANA;
        if (cur.greenmana != cl->old_v.greenmana)               sc1 |= HW_SC1_GREENMANA;
        if (cur.experience != cl->old_v.experience)             sc1 |= HW_SC1_EXPERIENCE;
        for (int i = 0; i < H2_NUM_ARTIFACTS; i++) {
            if (cur.cnt_artifacts[i] != cl->old_v.cnt_artifacts[i]) {
                sc1 |= (HW_SC1_CNT_TORCH << i);
            }
        }
        if (cur.artifact_active != cl->old_v.artifact_active)   sc1 |= HW_SC1_ARTIFACT_ACTIVE;
        if (cur.artifact_low != cl->old_v.artifact_low)         sc1 |= HW_SC1_ARTIFACT_LOW;
        if (cur.movetype != cl->old_v.movetype)                 sc1 |= HW_SC1_MOVETYPE;
        if (cur.cameramode != cl->old_v.cameramode)             sc1 |= HW_SC1_CAMERAMODE;
        if (cur.hasted != cl->old_v.hasted)                     sc1 |= HW_SC1_HASTED;
        if (cur.inventory != cl->old_v.inventory)               sc1 |= HW_SC1_INVENTORY;
        if (cur.rings_active != cl->old_v.rings_active)         sc1 |= HW_SC1_RINGS_ACTIVE;

        if (cur.rings_low != cl->old_v.rings_low)               sc2 |= HW_SC2_RINGS_LOW;
        if (cur.armor[1] != cl->old_v.armor[1])                 sc2 |= HW_SC2_AMULET;
        if (cur.armor[3] != cl->old_v.armor[3])                 sc2 |= HW_SC2_BRACER;
        if (cur.armor[2] != cl->old_v.armor[2])                 sc2 |= HW_SC2_BREASTPLATE;
        if (cur.armor[0] != cl->old_v.armor[0])                 sc2 |= HW_SC2_HELMET;
        if (cur.ring_t[0] != cl->old_v.ring_t[0])               sc2 |= HW_SC2_FLIGHT_T;
        if (cur.ring_t[1] != cl->old_v.ring_t[1])               sc2 |= HW_SC2_WATER_T;
        if (cur.ring_t[2] != cl->old_v.ring_t[2])               sc2 |= HW_SC2_TURNING_T;
        if (cur.ring_t[3] != cl->old_v.ring_t[3])               sc2 |= HW_SC2_REGEN_T;
        for (int i = 0; i < 8; i++) {
            if (strcmp(cur.puzzles[i], cl->old_v.puzzles[i]) != 0) {
                sc2 |= (HW_SC2_PUZZLE1 << i);
            }
        }
        if (cur.max_health != cl->old_v.max_health)             sc2 |= HW_SC2_MAXHEALTH;
        if (cur.max_mana != cl->old_v.max_mana)                 sc2 |= HW_SC2_MAXMANA;
        if (cur.flags != cl->old_v.flags)                       sc2 |= HW_SC2_FLAGS;
    }

    if (!sc1 && !sc2) {
        return;
    }

    byte test = 0;
    if (sc1 & 0x000000ffu) test |= 1;
    if (sc1 & 0x0000ff00u) test |= 2;
    if (sc1 & 0x00ff0000u) test |= 4;
    if (sc1 & 0xff000000u) test |= 8;
    if (sc2 & 0x000000ffu) test |= 16;
    if (sc2 & 0x0000ff00u) test |= 32;
    if (sc2 & 0x00ff0000u) test |= 64;
    if (sc2 & 0xff000000u) test |= 128;

    SZ_WriteByte(msg, HW_SVC_UPDATE_INV);
    SZ_WriteByte(msg, test);
    if (test & 1)   SZ_WriteByte(msg, (int)(sc1 & 0xffu));
    if (test & 2)   SZ_WriteByte(msg, (int)((sc1 >> 8) & 0xffu));
    if (test & 4)   SZ_WriteByte(msg, (int)((sc1 >> 16) & 0xffu));
    if (test & 8)   SZ_WriteByte(msg, (int)((sc1 >> 24) & 0xffu));
    if (test & 16)  SZ_WriteByte(msg, (int)(sc2 & 0xffu));
    if (test & 32)  SZ_WriteByte(msg, (int)((sc2 >> 8) & 0xffu));
    if (test & 64)  SZ_WriteByte(msg, (int)((sc2 >> 16) & 0xffu));
    if (test & 128) SZ_WriteByte(msg, (int)((sc2 >> 24) & 0xffu));

    if (sc1 & HW_SC1_HEALTH)            SZ_WriteShort(msg, (int)cur.health);
    if (sc1 & HW_SC1_LEVEL)             SZ_WriteByte(msg, (int)cur.level & 0xff);
    if (sc1 & HW_SC1_INTELLIGENCE)      SZ_WriteByte(msg, (int)cur.intelligence & 0xff);
    if (sc1 & HW_SC1_WISDOM)            SZ_WriteByte(msg, (int)cur.wisdom & 0xff);
    if (sc1 & HW_SC1_STRENGTH)          SZ_WriteByte(msg, (int)cur.strength & 0xff);
    if (sc1 & HW_SC1_DEXTERITY)         SZ_WriteByte(msg, (int)cur.dexterity & 0xff);
    if (sc1 & HW_SC1_BLUEMANA)          SZ_WriteByte(msg, (int)cur.bluemana & 0xff);
    if (sc1 & HW_SC1_GREENMANA)         SZ_WriteByte(msg, (int)cur.greenmana & 0xff);
    if (sc1 & HW_SC1_EXPERIENCE)        SZ_WriteLong(msg, (int)cur.experience);
    for (int i = 0; i < H2_NUM_ARTIFACTS; i++) {
        if (sc1 & (HW_SC1_CNT_TORCH << i)) {
            SZ_WriteByte(msg, (int)cur.cnt_artifacts[i] & 0xff);
        }
    }
    if (sc1 & HW_SC1_ARTIFACT_ACTIVE)   SZ_WriteByte(msg, (int)cur.artifact_active & 0xff);
    if (sc1 & HW_SC1_ARTIFACT_LOW)      SZ_WriteByte(msg, (int)cur.artifact_low & 0xff);
    if (sc1 & HW_SC1_MOVETYPE)          SZ_WriteByte(msg, (int)cur.movetype & 0xff);
    if (sc1 & HW_SC1_CAMERAMODE)        SZ_WriteByte(msg, (int)cur.cameramode & 0xff);
    if (sc1 & HW_SC1_HASTED)            Q1_MSG_WriteFloat(msg, cur.hasted);
    if (sc1 & HW_SC1_INVENTORY)         SZ_WriteByte(msg, (int)cur.inventory & 0xff);
    if (sc1 & HW_SC1_RINGS_ACTIVE)      SZ_WriteByte(msg, (int)cur.rings_active & 0xff);

    if (sc2 & HW_SC2_RINGS_LOW)         SZ_WriteByte(msg, (int)cur.rings_low & 0xff);
    if (sc2 & HW_SC2_AMULET)            SZ_WriteByte(msg, (int)cur.armor[1] & 0xff);
    if (sc2 & HW_SC2_BRACER)            SZ_WriteByte(msg, (int)cur.armor[3] & 0xff);
    if (sc2 & HW_SC2_BREASTPLATE)       SZ_WriteByte(msg, (int)cur.armor[2] & 0xff);
    if (sc2 & HW_SC2_HELMET)            SZ_WriteByte(msg, (int)cur.armor[0] & 0xff);
    if (sc2 & HW_SC2_FLIGHT_T)          SZ_WriteByte(msg, (int)cur.ring_t[0] & 0xff);
    if (sc2 & HW_SC2_WATER_T)           SZ_WriteByte(msg, (int)cur.ring_t[1] & 0xff);
    if (sc2 & HW_SC2_TURNING_T)         SZ_WriteByte(msg, (int)cur.ring_t[2] & 0xff);
    if (sc2 & HW_SC2_REGEN_T)           SZ_WriteByte(msg, (int)cur.ring_t[3] & 0xff);
    for (int i = 0; i < 8; i++) {
        if (sc2 & (HW_SC2_PUZZLE1 << i)) {
            SZ_WriteString(msg, cur.puzzles[i]);
        }
    }
    if (sc2 & HW_SC2_MAXHEALTH)         SZ_WriteShort(msg, (int)cur.max_health);
    if (sc2 & HW_SC2_MAXMANA)           SZ_WriteByte(msg, (int)cur.max_mana & 0xff);
    if (sc2 & HW_SC2_FLAGS)             Q1_MSG_WriteFloat(msg, cur.flags);

    cl->old_v = cur;
}

static void HW_SV_WriteDeltaEntity(const hw_entity_state_t *from, const hw_entity_state_t *to,
                                   sizebuf_t *msg, bool force, q1_edict_t *ent,
                                   const hw_sv_client_t *client)
{
    uint32_t bits = 0;
    for (int i = 0; i < 3; i++) {
        float miss = to->origin[i] - from->origin[i];
        if (miss < -0.1f || miss > 0.1f) {
            bits |= (HW_U_ORIGIN1 << i);
        }
    }
    if (to->angles[0] != from->angles[0])       bits |= HW_U_ANGLE1;
    if (to->angles[1] != from->angles[1])       bits |= HW_U_ANGLE2;
    if (to->angles[2] != from->angles[2])       bits |= HW_U_ANGLE3;
    if (to->colormap != from->colormap)         bits |= HW_U_COLORMAP;
    if (to->skinnum != from->skinnum)           bits |= HW_U_SKIN;
    if (to->drawflags != from->drawflags)       bits |= HW_U_DRAWFLAGS;
    if (to->frame != from->frame)               bits |= HW_U_FRAME;
    if (to->effects != from->effects)           bits |= HW_U_EFFECTS;

    int temp_index = to->modelindex;
    if (ent && client && (((int)ent->v.flags) & HW_FL_CLASS_DEPENDENT) && ent->v.model) {
        char mname[MAX_QPATH];
        Q_strlcpy(mname, Q1_PR_GetString(ent->v.model), sizeof(mname));
        size_t mlen = strlen(mname);
        if (mlen >= 5) {
            int pc = (client->playerclass >= 1 && client->playerclass <= HW_MAX_PLAYER_CLASS)
                         ? client->playerclass : 1;
            mname[mlen - 5] = (char)('0' + pc);
            int sub = Q1_SV_ModelIndex(mname);
            if (sub > 0) {
                temp_index = sub;
            }
        }
    }

    if (temp_index != from->modelindex) {
        bits |= HW_U_MODEL;
        if (temp_index > 255) {
            bits |= HW_U_MODEL16;
        }
    }
    if (to->scale != from->scale)               bits |= HW_U_SCALE;
    if (to->abslight != from->abslight)         bits |= HW_U_ABSLIGHT;
    if (to->wpn_sound != 0)                     bits |= HW_U_SOUND;

    if (bits & 0xff0000u) bits |= HW_U_MOREBITS2;
    if (bits & 511u)      bits |= HW_U_MOREBITS;

    if (!bits && !force) return;
    if (to->number <= 0 || to->number >= HW_MAX_WIRE_EDICTS) return;

    int word = (to->number & 511) | (int)(bits & ~511u & 0xffffu);
    SZ_WriteShort(msg, word);
    if (bits & HW_U_MOREBITS)  SZ_WriteByte(msg, (int)(bits & 0xffu));
    if (bits & HW_U_MOREBITS2) SZ_WriteByte(msg, (int)((bits >> 16) & 0xffu));

    if (bits & HW_U_MODEL) {
        if (bits & HW_U_MODEL16) SZ_WriteShort(msg, temp_index);
        else                     SZ_WriteByte(msg, temp_index & 0xff);
    }
    if (bits & HW_U_FRAME)      SZ_WriteByte(msg, to->frame & 0xff);
    if (bits & HW_U_COLORMAP)   SZ_WriteByte(msg, to->colormap & 0xff);
    if (bits & HW_U_SKIN)       SZ_WriteByte(msg, to->skinnum & 0xff);
    if (bits & HW_U_DRAWFLAGS)  SZ_WriteByte(msg, to->drawflags);
    if (bits & HW_U_EFFECTS)    SZ_WriteLong(msg, to->effects);
    if (bits & HW_U_ORIGIN1)    Q1_MSG_WriteCoord(msg, to->origin[0], 0);
    if (bits & HW_U_ANGLE1)     Q1_MSG_WriteAngle(msg, to->angles[0], 0);
    if (bits & HW_U_ORIGIN2)    Q1_MSG_WriteCoord(msg, to->origin[1], 0);
    if (bits & HW_U_ANGLE2)     Q1_MSG_WriteAngle(msg, to->angles[1], 0);
    if (bits & HW_U_ORIGIN3)    Q1_MSG_WriteCoord(msg, to->origin[2], 0);
    if (bits & HW_U_ANGLE3)     Q1_MSG_WriteAngle(msg, to->angles[2], 0);
    if (bits & HW_U_SCALE)      SZ_WriteByte(msg, to->scale);
    if (bits & HW_U_ABSLIGHT)   SZ_WriteByte(msg, to->abslight);
    if (bits & HW_U_SOUND)      SZ_WriteShort(msg, to->wpn_sound);
}

static void HW_SV_WritePlayersToClient(hw_sv_client_t *client, const q1_edict_t *clent,
                                       const byte *pvs, sizebuf_t *msg)
{
    for (int j = 0; j < HW_MAX_CLIENTS; j++) {
        hw_sv_client_t *cl = &hw_sv.clients[j];
        if (cl->state != HW_CS_SPAWNED || !cl->edict) {
            continue;
        }
        q1_edict_t *ent = cl->edict;

        int invis_level = 0;
        if (ent != clent && !(client->spec_track && client->spec_track - 1 == j)) {
            if (((int)ent->v.effects) & HW_EF_NODRAW) {
                if (!(HW_SV_IsSiegeMode() && client->playerclass == HW_CLASS_DWARF)) {
                    invis_level = 1;
                }
            }
            if (cl->spectator) {
                invis_level = 2;
            } else if (pvs && ent->num_leafs > 0 && ent->num_leafs < Q1_MAX_ENT_LEAFS) {
                int i;
                for (i = 0; i < ent->num_leafs; i++) {
                    int c = ent->leafnums[i];
                    if (c >= 0 && (pvs[c >> 3] & (1 << (c & 7)))) {
                        break;
                    }
                }
                if (i == ent->num_leafs) {
                    invis_level = 2;
                }
            }
        }

        uint16_t wpn_snd = (uint16_t)H2_E_GetFloat(ent, q1_pr.h2_f.wpn_sound, 0.0f);
        if (invis_level == 1 && wpn_snd) {
            SZ_WriteByte(msg, HW_SVC_PLAYER_SOUND);
            SZ_WriteByte(msg, j);
            for (int i = 0; i < 3; i++) Q1_MSG_WriteCoord(msg, ent->v.origin[i], 0);
            SZ_WriteShort(msg, wpn_snd);
        }
        if (invis_level > 0) {
            continue;
        }

        uint32_t pflags = HW_PF_MSEC | HW_PF_COMMAND;
        int modelidx = (int)ent->v.modelindex;
        bool is_playermodel = false;
        for (int k = 0; k < HW_MAX_PLAYER_CLASS; k++) {
            if (hw_sv.playermodel_idx[k] > 0 && modelidx == hw_sv.playermodel_idx[k]) {
                is_playermodel = true;
                break;
            }
        }
        if (!is_playermodel) {
            pflags |= HW_PF_MODEL;
        }

        for (int i = 0; i < 3; i++) {
            if (ent->v.velocity[i] != 0.0f) {
                pflags |= (HW_PF_VELOCITY1 << i);
            }
        }
        uint32_t eff = (uint32_t)(int)ent->v.effects;
        if (eff & 0x00ffu) pflags |= HW_PF_EFFECTS;
        if (eff & 0xff00u) pflags |= HW_PF_EFFECTS2;
        if ((int)ent->v.skin != 0) {
            if (!(HW_SV_IsSiegeMode() && is_playermodel && (int)ent->v.skin == 1)) {
                pflags |= HW_PF_SKINNUM;
            }
        }
        if (ent->v.health <= 0.0f) pflags |= HW_PF_DEAD;
        if ((int)H2_E_GetFloat(ent, q1_pr.h2_f.hull, 0.0f) == HW_HULL_CROUCH) {
            pflags |= HW_PF_CROUCH;
        }

        if (cl->spectator) {
            pflags &= (HW_PF_VELOCITY1 | HW_PF_VELOCITY2 | HW_PF_VELOCITY3);
        } else if (ent == clent) {
            pflags &= ~(HW_PF_MSEC | HW_PF_COMMAND);
            if ((int)ent->v.weaponframe != 0) {
                pflags |= HW_PF_WEAPONFRAME;
            }
        }

        int dflags = (int)H2_E_GetFloat(ent, q1_pr.h2_f.drawflags, 0.0f);
        float scale = H2_E_GetFloat(ent, q1_pr.h2_f.scale, 0.0f);
        float abslight = H2_E_GetFloat(ent, q1_pr.h2_f.abslight, 0.0f);
        if (dflags)                             pflags |= HW_PF_DRAWFLAGS;
        if (scale != 0.0f && scale != 1.0f)     pflags |= HW_PF_SCALE;
        if (abslight != 0.0f)                   pflags |= HW_PF_ABSLIGHT;
        if (wpn_snd)                            pflags |= HW_PF_SOUND;

        SZ_WriteByte(msg, HW_SVC_PLAYERINFO);
        SZ_WriteByte(msg, j);
        SZ_WriteShort(msg, (int)(pflags & 0xffffu));

        for (int i = 0; i < 3; i++) {
            Q1_MSG_WriteCoord(msg, ent->v.origin[i], 0);
        }
        SZ_WriteByte(msg, (int)ent->v.frame & 0xff);

        if (pflags & HW_PF_MSEC) {
            int msec = Q_clip((int)(1000.0 * (q1_sv.time - cl->localtime)), 0, 255);
            SZ_WriteByte(msg, msec);
        }
        if (pflags & HW_PF_COMMAND) {
            hw_usercmd_t cmd = cl->lastcmd;
            if (ent->v.health <= 0.0f) {
                cmd.angles[0] = 0.0f;
                cmd.angles[1] = ent->v.angles[1];
                cmd.angles[2] = 0.0f;
            }
            cmd.buttons = 0;
            cmd.impulse = 0;
            HW_MSG_WriteUsercmd(msg, &cmd, false);
        }
        for (int i = 0; i < 3; i++) {
            if (pflags & (HW_PF_VELOCITY1 << i)) {
                SZ_WriteShort(msg, (int)ent->v.velocity[i]);
            }
        }
        if (pflags & HW_PF_MODEL)       SZ_WriteShort(msg, modelidx);
        if (pflags & HW_PF_SKINNUM)     SZ_WriteByte(msg, (int)ent->v.skin & 0xff);
        if (pflags & HW_PF_EFFECTS)     SZ_WriteByte(msg, (int)(eff & 0xffu));
        if (pflags & HW_PF_EFFECTS2)    SZ_WriteByte(msg, (int)((eff >> 8) & 0xffu));
        if (pflags & HW_PF_WEAPONFRAME) SZ_WriteByte(msg, (int)ent->v.weaponframe & 0xff);
        if (pflags & HW_PF_DRAWFLAGS)   SZ_WriteByte(msg, dflags & 0xff);
        if (pflags & HW_PF_SCALE)       SZ_WriteByte(msg, ((int)(scale * 100.0f)) & 0xff);
        if (pflags & HW_PF_ABSLIGHT)    SZ_WriteByte(msg, Q_clip((int)roundf(abslight * 255.0f), 0, 255));
        if (pflags & HW_PF_SOUND)       SZ_WriteShort(msg, wpn_snd);
    }
}

static void HW_SV_WriteEntitiesToClient(hw_sv_client_t *client, sizebuf_t *msg)
{
    int cur_seq = client->netchan.incoming_sequence;
    hw_sv_frame_t *frame = &client->frames[cur_seq & HW_UPDATE_MASK];
    q1_edict_t *clent = client->edict;
    if (!clent) return;

    /* Validate delta_sequence before overwriting frame->entities */
    const hw_packet_entities_t *from = NULL;
    int oldmax = 0;
    int valid_delta_seq = -1;
    if (client->delta_sequence != -1) {
        int diff = (cur_seq - client->delta_sequence) & 255;
        const hw_sv_frame_t *fromframe = &client->frames[client->delta_sequence & HW_UPDATE_MASK];
        if (diff > 0 && diff < HW_UPDATE_BACKUP && fromframe != frame &&
            fromframe->valid && (fromframe->sent_seq & 255) == (client->delta_sequence & 255)) {
            from = &fromframe->entities;
            oldmax = from->num_entities;
            valid_delta_seq = client->delta_sequence;
        } else {
            client->delta_sequence = -1;
        }
    }
    frame->sent_seq = cur_seq;
    frame->valid = false;

    const byte *pvs = NULL;
    if (q1_sv.worldmodel && q1_sv.worldmodel->vis) {
        vec3_t org;
        VectorAdd(clent->v.origin, clent->v.view_ofs, org);
        pvs = HW_SV_FatPVS(org);
    }

    HW_SV_WritePlayersToClient(client, clent, pvs, msg);

    hw_packet_entities_t *pack = &frame->entities;
    pack->num_entities = 0;

    q1_edict_t *missiles[HW_MAX_MISSILES];
    int num_missiles = 0;

    int max_e = min(q1_sv.num_edicts, HW_MAX_WIRE_EDICTS);
    for (int e = HW_MAX_CLIENTS + 1; e < max_e; e++) {
        q1_edict_t *ent = Q1_EDICT_NUM(e);
        if (ent->free) continue;
        if (!ent->v.modelindex || !Q1_PR_GetString(ent->v.model)[0]) continue;
        if (((int)ent->v.effects) & HW_EF_NODRAW) continue;

        if (pvs && ent->num_leafs > 0 && ent->num_leafs < Q1_MAX_ENT_LEAFS) {
            int i;
            for (i = 0; i < ent->num_leafs; i++) {
                int c = ent->leafnums[i];
                if (c >= 0 && (pvs[c >> 3] & (1 << (c & 7)))) {
                    break;
                }
            }
            if (i == ent->num_leafs) continue;
        }

        if (hw_sv.magicmiss_idx > 0 && (int)ent->v.modelindex == hw_sv.magicmiss_idx) {
            if (num_missiles < HW_MAX_MISSILES) {
                missiles[num_missiles++] = ent;
            }
            continue;
        }

        if (pack->num_entities >= HW_MAX_PACKET_ENTITIES) {
            continue;
        }

        hw_entity_state_t *st = &pack->entities[pack->num_entities++];
        memset(st, 0, sizeof(*st));
        st->number     = e;
        VectorCopy(ent->v.origin, st->origin);
        VectorCopy(ent->v.angles, st->angles);
        st->modelindex = (int)ent->v.modelindex;
        st->frame      = (int)ent->v.frame;
        st->colormap   = (int)ent->v.colormap;
        st->skinnum    = (int)ent->v.skin;
        st->effects    = (int)ent->v.effects;
        st->scale      = (byte)(((int)(H2_E_GetFloat(ent, q1_pr.h2_f.scale, 0.0f) * 100.0f)) & 0xff);
        st->drawflags  = (byte)(((int)H2_E_GetFloat(ent, q1_pr.h2_f.drawflags, 0.0f)) & 0xff);
        st->abslight   = (byte)(((int)(H2_E_GetFloat(ent, q1_pr.h2_f.abslight, 0.0f) * 255.0f)) & 0xff);
        st->wpn_sound  = (uint16_t)H2_E_GetFloat(ent, q1_pr.h2_f.wpn_sound, 0.0f);
    }

    /* Emit packetentities or deltapacketentities */
    if (valid_delta_seq != -1 && from) {
        SZ_WriteByte(msg, HW_SVC_DELTAPACKETENTITIES);
        SZ_WriteByte(msg, valid_delta_seq & 0xff);
    } else {
        SZ_WriteByte(msg, HW_SVC_PACKETENTITIES);
    }

    int oldindex = 0, newindex = 0;
    while (newindex < pack->num_entities || oldindex < oldmax) {
        int newnum = (newindex >= pack->num_entities) ? 9999 : pack->entities[newindex].number;
        int oldnum = (oldindex >= oldmax) ? 9999 : from->entities[oldindex].number;

        if (newnum == oldnum) {
            HW_SV_WriteDeltaEntity(&from->entities[oldindex], &pack->entities[newindex],
                                   msg, false, Q1_EDICT_NUM(newnum), client);
            oldindex++;
            newindex++;
        } else if (newnum < oldnum) {
            HW_SV_WriteDeltaEntity(&hw_sv.baselines[newnum], &pack->entities[newindex],
                                   msg, true, Q1_EDICT_NUM(newnum), client);
            newindex++;
        } else {
            SZ_WriteShort(msg, oldnum | HW_U_REMOVE);
            oldindex++;
        }
    }
    SZ_WriteShort(msg, 0);

    if (num_missiles > 0) {
        SZ_WriteByte(msg, HW_SVC_PACKMISSILE);
        SZ_WriteByte(msg, num_missiles);
        for (int n = 0; n < num_missiles; n++) {
            q1_edict_t *m = missiles[n];
            float sc = H2_E_GetFloat(m, q1_pr.h2_f.scale, 1.0f);
            int type = (fabsf(sc - 0.1f) < 0.05f) ? 1 : 2;
            byte bits[5];
            HW_PackMissileBits(m->v.origin, type, bits);
            SZ_Write(msg, bits, 5);
        }
    }
}

/* =========================================================================
 * Client Signon & String Commands (clc_stringcmd)
 * ========================================================================= */

static void HW_SV_New_f(void)
{
    if (!hw_host_client || hw_host_client->state == HW_CS_SPAWNED) {
        return;
    }

    hw_host_client->state = HW_CS_CONNECTED;
    hw_host_client->connection_started = hw_sv.realtime;
    hw_host_client->sendinfo = true;

    const char *gamedir = QW_Info_ValueForKey(hw_sv.info, "*gamedir");
    if (!gamedir[0]) gamedir = "hw";

    sizebuf_t *msg = &hw_host_client->netchan.message;
    SZ_WriteByte(msg, HW_SVC_SERVERDATA);
    SZ_WriteLong(msg, hw_host_client->protocol);
    SZ_WriteLong(msg, hw_sv.spawncount);
    SZ_WriteString(msg, gamedir);

    int slot = (int)(hw_host_client - hw_sv.clients);
    if (hw_host_client->spectator) {
        slot |= 128;
    }
    SZ_WriteByte(msg, slot);
    SZ_WriteString(msg, HW_SV_GetLevelname());

    if (hw_host_client->protocol >= HW_PROTOCOL_VERSION) {
        HW_SV_SyncMovevars();
        Q1_MSG_WriteFloat(msg, hw_sv.movevars.gravity);
        Q1_MSG_WriteFloat(msg, hw_sv.movevars.stopspeed);
        Q1_MSG_WriteFloat(msg, hw_sv.movevars.maxspeed);
        Q1_MSG_WriteFloat(msg, hw_sv.movevars.spectatormaxspeed);
        Q1_MSG_WriteFloat(msg, hw_sv.movevars.accelerate);
        Q1_MSG_WriteFloat(msg, hw_sv.movevars.airaccelerate);
        Q1_MSG_WriteFloat(msg, hw_sv.movevars.wateraccelerate);
        Q1_MSG_WriteFloat(msg, hw_sv.movevars.friction);
        Q1_MSG_WriteFloat(msg, hw_sv.movevars.waterfriction);
        Q1_MSG_WriteFloat(msg, hw_sv.movevars.entgravity);
    }

    SZ_WriteByte(msg, HW_SVC_CDTRACK);
    SZ_WriteByte(msg, hw_sv.cd_track & 0xff);

    SZ_WriteByte(msg, HW_SVC_MIDI_NAME);
    SZ_WriteString(msg, hw_sv.midi_name);

    SZ_WriteByte(msg, HW_SVC_STUFFTEXT);
    SZ_WriteString(msg, va("fullserverinfo \"%s\"\n", hw_sv.info));
}

static void HW_SV_Soundlist_f(void)
{
    if (!hw_host_client || hw_host_client->state != HW_CS_CONNECTED) return;
    if (atoi(Cmd_Argv(1)) != hw_sv.spawncount) {
        HW_SV_New_f();
        return;
    }

    sizebuf_t *msg = &hw_host_client->netchan.message;
    if (hw_host_client->protocol >= HW_PROTOCOL_VERSION_EXT) {
        int n = (Cmd_Argc() >= 3) ? atoi(Cmd_Argv(2)) : 0;
        if (n < 0 || n >= HW_MAX_SOUNDS - 1) {
            HW_SV_New_f();
            return;
        }
        SZ_WriteByte(msg, HW_SVC_SOUNDLIST);
        SZ_WriteLong(msg, n);
        int i = n + 1;
        while (i < HW_MAX_SOUNDS && q1_sv.sound_precache[i][0] && msg->cursize < (HW_MAX_DATAGRAM / 2)) {
            SZ_WriteString(msg, q1_sv.sound_precache[i]);
            i++;
        }
        SZ_WriteByte(msg, 0);
        if (i < HW_MAX_SOUNDS && q1_sv.sound_precache[i][0]) {
            SZ_WriteLong(msg, i - 1);
        } else {
            SZ_WriteLong(msg, 0);
        }
    } else {
        SZ_WriteByte(msg, HW_SVC_SOUNDLIST);
        for (int i = 1; i < HW_MAX_SOUNDS && q1_sv.sound_precache[i][0]; i++) {
            SZ_WriteString(msg, q1_sv.sound_precache[i]);
        }
        SZ_WriteByte(msg, 0);
    }
}

static void HW_SV_Modellist_f(void)
{
    if (!hw_host_client || hw_host_client->state != HW_CS_CONNECTED) return;
    if (atoi(Cmd_Argv(1)) != hw_sv.spawncount) {
        HW_SV_New_f();
        return;
    }

    sizebuf_t *msg = &hw_host_client->netchan.message;
    if (hw_host_client->protocol >= HW_PROTOCOL_VERSION_EXT) {
        int n = (Cmd_Argc() >= 3) ? atoi(Cmd_Argv(2)) : 0;
        if (n < 0 || n >= HW_MAX_MODELS - 1) {
            HW_SV_New_f();
            return;
        }
        SZ_WriteByte(msg, HW_SVC_MODELLIST);
        SZ_WriteLong(msg, n);
        int i = n + 1;
        while (i < HW_MAX_MODELS && q1_sv.model_precache[i][0] && msg->cursize < (HW_MAX_DATAGRAM / 2)) {
            SZ_WriteString(msg, q1_sv.model_precache[i]);
            i++;
        }
        SZ_WriteByte(msg, 0);
        if (i < HW_MAX_MODELS && q1_sv.model_precache[i][0]) {
            SZ_WriteLong(msg, i - 1);
        } else {
            SZ_WriteLong(msg, 0);
        }
    } else {
        SZ_WriteByte(msg, HW_SVC_MODELLIST);
        for (int i = 1; i < HW_MAX_MODELS && q1_sv.model_precache[i][0]; i++) {
            SZ_WriteString(msg, q1_sv.model_precache[i]);
        }
        SZ_WriteByte(msg, 0);
    }
}

static void HW_SV_PreSpawn_f(void)
{
    if (!hw_host_client || hw_host_client->state != HW_CS_CONNECTED) return;
    if (atoi(Cmd_Argv(1)) != hw_sv.spawncount) {
        HW_SV_New_f();
        return;
    }

    int buf = (Cmd_Argc() >= 3) ? atoi(Cmd_Argv(2)) : 0;
    if (buf < 0 || buf >= hw_sv.num_signon_buffers) {
        buf = 0;
    }

    if (hw_sv.signon_buffer_size[buf] > 0) {
        HW_SV_ClientWriteReliableBytes(hw_host_client, hw_sv.signon_buffers[buf],
                                       (size_t)hw_sv.signon_buffer_size[buf]);
    }

    buf++;
    if (buf >= hw_sv.num_signon_buffers) {
        HW_SV_StuffCmd((int)(hw_host_client - hw_sv.clients),
                       va("cmd spawn %i\n", hw_sv.spawncount));
    } else {
        HW_SV_StuffCmd((int)(hw_host_client - hw_sv.clients),
                       va("cmd prespawn %i %i\n", hw_sv.spawncount, buf));
    }
}

static void HW_SV_Spawn_f(void)
{
    if (!hw_host_client || hw_host_client->state != HW_CS_CONNECTED) return;
    if (atoi(Cmd_Argv(1)) != hw_sv.spawncount) {
        HW_SV_New_f();
        return;
    }

    q1_edict_t *ent = hw_host_client->edict;
    if (ent && q1_pr.progs) {
        Q1_ED_ClearEdict(ent);
        ent->v.colormap = (float)Q1_NUM_FOR_EDICT(ent);
        ent->v.netname  = Q1_PR_SetEngineString(hw_host_client->name);
        H2_E_SetFloat(ent, q1_pr.h2_f.next_playerclass, (float)hw_host_client->next_playerclass);
        H2_E_SetFloat(ent, q1_pr.h2_f.playerclass, (float)hw_host_client->playerclass);
        H2_E_SetFloat(ent, q1_pr.h2_f.has_portals, (float)hw_host_client->portals);
        if (q1_pr.ofs_gravity >= 0) {
            H2_E_SetFloat(ent, q1_pr.ofs_gravity, 1.0f);
        }
        if (q1_pr.ofs_maxspeed >= 0) {
            H2_E_SetFloat(ent, q1_pr.ofs_maxspeed, hw_sv.movevars.maxspeed);
        }
    }
    hw_host_client->entgravity = 1.0f;
    hw_host_client->maxspeed   = hw_sv.movevars.maxspeed;

    /* Send full client roster, lightstyles, stats, and request skins -> begin */
    byte tmpbuf[HW_MAX_MSGLEN];
    sizebuf_t sb;
    SZ_InitWrite(&sb, tmpbuf, sizeof(tmpbuf));
    for (int i = 0; i < HW_MAX_CLIENTS; i++) {
        if (hw_sv.clients[i].state >= HW_CS_CONNECTED) {
            HW_SV_FullClientUpdate(&hw_sv.clients[i], &sb);
            if (sb.cursize > HW_MAX_DATAGRAM / 2) {
                HW_SV_ClientWriteReliableBytes(hw_host_client, sb.data, sb.cursize);
                SZ_Clear(&sb);
            }
        }
    }
    for (int i = 0; i < Q1_MAX_LIGHTSTYLES; i++) {
        if (q1_sv.lightstyles[i][0]) {
            SZ_WriteByte(&sb, HW_SVC_LIGHTSTYLE);
            SZ_WriteByte(&sb, i);
            SZ_WriteString(&sb, q1_sv.lightstyles[i]);
            if (sb.cursize > HW_MAX_DATAGRAM / 2) {
                HW_SV_ClientWriteReliableBytes(hw_host_client, sb.data, sb.cursize);
                SZ_Clear(&sb);
            }
        }
    }

    memset(hw_host_client->stats, 0, sizeof(hw_host_client->stats));
    if (q1_pr.progs) {
        SZ_WriteByte(&sb, HW_SVC_UPDATESTATLONG);
        SZ_WriteByte(&sb, Q1_STAT_TOTALSECRETS);
        SZ_WriteLong(&sb, (int)q1_pr.global_struct->total_secrets);

        SZ_WriteByte(&sb, HW_SVC_UPDATESTATLONG);
        SZ_WriteByte(&sb, Q1_STAT_TOTALMONSTERS);
        SZ_WriteLong(&sb, (int)q1_pr.global_struct->total_monsters);

        SZ_WriteByte(&sb, HW_SVC_UPDATESTATLONG);
        SZ_WriteByte(&sb, Q1_STAT_SECRETS);
        SZ_WriteLong(&sb, (int)q1_pr.global_struct->found_secrets);

        SZ_WriteByte(&sb, HW_SVC_UPDATESTATLONG);
        SZ_WriteByte(&sb, Q1_STAT_MONSTERS);
        SZ_WriteLong(&sb, (int)q1_pr.global_struct->killed_monsters);
    }

    SZ_WriteByte(&sb, HW_SVC_STUFFTEXT);
    SZ_WriteString(&sb, "skins\n");

    HW_SV_ClientWriteReliableBytes(hw_host_client, sb.data, sb.cursize);
}

static void HW_SV_SpawnSpectator(q1_edict_t *ent)
{
    VectorClear(ent->v.origin);
    VectorSet(ent->v.view_ofs, 0.0f, 0.0f, 22.0f);
    for (int i = HW_MAX_CLIENTS + 1; i < q1_sv.num_edicts; i++) {
        q1_edict_t *e = Q1_EDICT_NUM(i);
        if (!e->free && !strcmp(Q1_PR_GetString(e->v.classname), "info_player_start")) {
            VectorCopy(e->v.origin, ent->v.origin);
            return;
        }
    }
}

static void HW_SV_Begin_f(void)
{
    if (!hw_host_client) return;
    if (hw_host_client->state == HW_CS_SPAWNED) {
        return;
    }
    if (atoi(Cmd_Argv(1)) != hw_sv.spawncount) {
        HW_SV_New_f();
        return;
    }

    hw_host_client->state = HW_CS_SPAWNED;
    hw_host_client->send_all_v = true;
    memset(&hw_host_client->old_v, 0, sizeof(hw_host_client->old_v));

    q1_edict_t *ent = hw_host_client->edict;
    if (ent && q1_pr.progs) {
        float *parms = &q1_pr.global_struct->parm1;
        for (int i = 0; i < Q1_NUM_SPAWN_PARMS; i++) {
            parms[i] = hw_host_client->spawn_parms[i];
        }
        q1_pr.global_struct->time = (float)q1_sv.time;
        q1_pr.global_struct->self = Q1_EDICT_TO_PROG(ent);

        if (hw_host_client->spectator) {
            HW_SV_SpawnSpectator(ent);
            if (q1_pr.fn_SpectatorConnect) {
                Q1_PR_ExecuteProgram(q1_pr.fn_SpectatorConnect);
            }
        } else {
            if (q1_pr.global_struct->ClientConnect) {
                Q1_PR_ExecuteProgram(q1_pr.global_struct->ClientConnect);
            }
            q1_pr.global_struct->time = (float)q1_sv.time;
            q1_pr.global_struct->self = Q1_EDICT_TO_PROG(ent);
            if (q1_pr.global_struct->PutClientInServer) {
                Q1_PR_ExecuteProgram(q1_pr.global_struct->PutClientInServer);
            }
            /* Default player health/hull/view_ofs if minimal fixture progs didn't set them */
            if (ent->v.health <= 0.0f) {
                ent->v.health = 100.0f;
            }
            if (ent->v.max_health <= 0.0f) {
                ent->v.max_health = 100.0f;
            }
            if (ent->v.view_ofs[2] == 0.0f) {
                ent->v.view_ofs[2] = 50.0f;
            }
            int pc = (int)H2_E_GetFloat(ent, q1_pr.h2_f.playerclass, (float)hw_host_client->playerclass);
            if (pc >= 1 && pc <= HW_MAX_PLAYER_CLASS) {
                hw_host_client->playerclass = pc;
            }
            int st = (int)H2_E_GetFloat(ent, q1_pr.h2_f.siege_team, (float)hw_host_client->siege_team);
            if (st >= 0 && st <= 2) {
                hw_host_client->siege_team = st;
            }
        }
        Q1_SV_LinkEdict(ent, false);
    }

    HW_SV_FullClientUpdate(hw_host_client, &hw_sv.reliable_datagram);
    hw_host_client->netchan.good_count = 0;
}

static void HW_SV_Say(bool team_only)
{
    if (!hw_host_client || Cmd_Argc() < 2) return;
    const char *args = Cmd_Args();
    if (!args || !args[0]) return;

    char clean[512];
    if (args[0] == '"' && strlen(args) >= 2) {
        Q_strlcpy(clean, args + 1, sizeof(clean));
        size_t l = strlen(clean);
        if (l > 0 && clean[l - 1] == '"') clean[l - 1] = '\0';
    } else {
        Q_strlcpy(clean, args, sizeof(clean));
    }

    char text[768];
    if (hw_host_client->spectator && (!(hw_sv_spectalk && hw_sv_spectalk->integer) || team_only)) {
        Q_snprintf(text, sizeof(text), "[SPEC] %s: %s\n", hw_host_client->name, clean);
    } else if (team_only) {
        Q_snprintf(text, sizeof(text), "(%s): %s\n", hw_host_client->name, clean);
    } else {
        Q_snprintf(text, sizeof(text), "%s: %s\n", hw_host_client->name, clean);
    }

    Com_Printf("%s", text);
    const char *sender_team = QW_Info_ValueForKey(hw_host_client->userinfo, "team");

    for (int i = 0; i < HW_MAX_CLIENTS; i++) {
        hw_sv_client_t *cl = &hw_sv.clients[i];
        if (cl->state != HW_CS_SPAWNED) continue;
        if (hw_host_client->spectator && !(hw_sv_spectalk && hw_sv_spectalk->integer) && !cl->spectator) {
            continue;
        }
        if (team_only) {
            if (HW_SV_IsSiegeMode()) {
                if (cl->siege_team != hw_host_client->siege_team) continue;
            } else {
                const char *t = QW_Info_ValueForKey(cl->userinfo, "team");
                if (Q_stricmp(t, sender_team) != 0) continue;
            }
        }
        HW_SV_ClientPrint(i, HW_PRINT_CHAT, text);
    }
}

static void HW_SV_NextDownload_f(void)
{
    if (!hw_host_client || !hw_host_client->download) return;
    int r = hw_host_client->downloadsize - hw_host_client->downloadcount;
    if (r > 1024) r = 1024;

    int size = hw_host_client->downloadsize > 0 ? hw_host_client->downloadsize : 1;
    int percent = (int)(((int64_t)hw_host_client->downloadcount + (int64_t)r) * 100 / (int64_t)size);

    byte tmp[1100];
    sizebuf_t sb;
    SZ_InitWrite(&sb, tmp, sizeof(tmp));
    SZ_WriteByte(&sb, HW_SVC_DOWNLOAD);
    SZ_WriteShort(&sb, r);
    SZ_WriteByte(&sb, percent);
    if (r > 0) {
        SZ_Write(&sb, hw_host_client->download + hw_host_client->downloadcount, (size_t)r);
    }
    HW_SV_ClientWriteReliableBytes(hw_host_client, sb.data, sb.cursize);

    hw_host_client->downloadcount += r;
    if (hw_host_client->downloadcount >= hw_host_client->downloadsize) {
        Z_Free(hw_host_client->download);
        hw_host_client->download = NULL;
    }
}

static void HW_SV_BeginDownload_f(void)
{
    if (!hw_host_client) return;
    const char *name = Cmd_Argv(1);
    bool allowed = (hw_sv_allow_download && hw_sv_allow_download->integer) &&
                   QW_ValidateDownloadPath(name);
    if (allowed) {
        if (!Q_strncasecmp(name, "maps/", 5) && !(hw_sv_allow_download_maps && hw_sv_allow_download_maps->integer)) allowed = false;
        if (!Q_strncasecmp(name, "models/", 7) && !(hw_sv_allow_download_models && hw_sv_allow_download_models->integer)) allowed = false;
        if (!Q_strncasecmp(name, "sound/", 6) && !(hw_sv_allow_download_sounds && hw_sv_allow_download_sounds->integer)) allowed = false;
        if (!Q_strncasecmp(name, "skins/", 6) && !(hw_sv_allow_download_skins && hw_sv_allow_download_skins->integer)) allowed = false;
    }

    if (hw_host_client->download) {
        Z_Free(hw_host_client->download);
        hw_host_client->download = NULL;
    }

    if (allowed) {
        void *data = NULL;
        int len = FS_LoadFile(name, &data);
        if (len > 0 && data) {
            hw_host_client->download = (byte *)data;
            hw_host_client->downloadsize = len;
            hw_host_client->downloadcount = 0;
            HW_SV_NextDownload_f();
            return;
        }
        if (data) {
            FS_FreeFile(data);
        }
    }

    byte deny[4] = { HW_SVC_DOWNLOAD, 0xff, 0xff, 0 };
    HW_SV_ClientWriteReliableBytes(hw_host_client, deny, sizeof(deny));
}

static void HW_SV_ExecuteUserCommand(const char *s)
{
    if (!hw_host_client || !s || !s[0]) return;
    Cmd_TokenizeString(s, false);
    const char *cmd = Cmd_Argv(0);
    if (!cmd[0]) return;

    HW_SV_BeginRedirect(1, hw_host_client, NULL);

    if (!strcmp(cmd, "new")) {
        HW_SV_New_f();
    } else if (!strcmp(cmd, "soundlist")) {
        HW_SV_Soundlist_f();
    } else if (!strcmp(cmd, "modellist")) {
        HW_SV_Modellist_f();
    } else if (!strcmp(cmd, "prespawn")) {
        HW_SV_PreSpawn_f();
    } else if (!strcmp(cmd, "spawn")) {
        HW_SV_Spawn_f();
    } else if (!strcmp(cmd, "begin")) {
        HW_SV_Begin_f();
    } else if (!strcmp(cmd, "drop")) {
        hw_host_client->drop = true;
    } else if (!strcmp(cmd, "pings")) {
        for (int i = 0; i < HW_MAX_CLIENTS; i++) {
            if (hw_sv.clients[i].state == HW_CS_SPAWNED) {
                byte p[4];
                p[0] = HW_SVC_UPDATEPING;
                p[1] = (byte)i;
                WL16(p + 2, (uint16_t)HW_SV_CalcPing(&hw_sv.clients[i]));
                HW_SV_ClientWriteReliableBytes(hw_host_client, p, 4);
            }
        }
    } else if (!strcmp(cmd, "rate")) {
        if (Cmd_Argc() >= 2) {
            int r = Q_clip(atoi(Cmd_Argv(1)), 500, 100000);
            hw_host_client->netchan.rate = 1.0 / (double)r;
            QW_Info_SetValueForKey(hw_host_client->userinfo, "rate", va("%d", r), sizeof(hw_host_client->userinfo));
        }
        HW_SV_RedirectPrintf("Current rate is %d\n", (int)(1.0 / hw_host_client->netchan.rate + 0.5));
    } else if (!strcmp(cmd, "msg")) {
        if (Cmd_Argc() >= 2) {
            hw_host_client->messagelevel = atoi(Cmd_Argv(1));
        }
        HW_SV_RedirectPrintf("Msg level is %d\n", hw_host_client->messagelevel);
    } else if (!strcmp(cmd, "kill")) {
        if (!hw_host_client->spectator && hw_host_client->edict && q1_pr.progs && q1_pr.global_struct->ClientKill) {
            q1_pr.global_struct->time = (float)q1_sv.time;
            q1_pr.global_struct->self = Q1_EDICT_TO_PROG(hw_host_client->edict);
            Q1_PR_ExecuteProgram(q1_pr.global_struct->ClientKill);
        }
    } else if (!strcmp(cmd, "say")) {
        HW_SV_Say(false);
    } else if (!strcmp(cmd, "say_team")) {
        HW_SV_Say(true);
    } else if (!strcmp(cmd, "setinfo")) {
        if (Cmd_Argc() == 3 && Cmd_Argv(1)[0] != '*') {
            QW_Info_SetValueForKey(hw_host_client->userinfo, Cmd_Argv(1), Cmd_Argv(2), sizeof(hw_host_client->userinfo));
            HW_SV_ExtractFromUserinfo(hw_host_client);
            hw_host_client->sendinfo = true;
        }
    } else if (!strcmp(cmd, "serverinfo")) {
        HW_SV_RedirectPrintf("%s\n", hw_sv.info);
    } else if (!strcmp(cmd, "download")) {
        HW_SV_BeginDownload_f();
    } else if (!strcmp(cmd, "nextdl")) {
        HW_SV_NextDownload_f();
    } else if (!strcmp(cmd, "ptrack")) {
        hw_host_client->spec_track = (Cmd_Argc() >= 2) ? Q_clip(atoi(Cmd_Argv(1)), 0, HW_MAX_CLIENTS) : 0;
    } else if (!strcmp(cmd, "playerclass")) {
        if (Cmd_Argc() >= 2) {
            int pc = Q_clip(atoi(Cmd_Argv(1)), 1, HW_MAX_PLAYER_CLASS);
            hw_host_client->next_playerclass = pc;
            QW_Info_SetValueForKey(hw_host_client->userinfo, "playerclass", va("%d", pc), sizeof(hw_host_client->userinfo));
            if (hw_host_client->edict && q1_pr.progs) {
                H2_E_SetFloat(hw_host_client->edict, q1_pr.h2_f.next_playerclass, (float)pc);
                if (q1_pr.h2_g.fn_ClassChangeWeapon) {
                    HW_SV_SetPlayerClass(hw_host_client->edict, pc);
                    q1_pr.global_struct->time = (float)q1_sv.time;
                    q1_pr.global_struct->self = Q1_EDICT_TO_PROG(hw_host_client->edict);
                    Q1_PR_ExecuteProgram(q1_pr.h2_g.fn_ClassChangeWeapon);
                }
            }
            hw_host_client->sendinfo = true;
        }
    } else if (q1_pr.fn_SV_ParseClientCommand && hw_host_client->edict) {
        q1_pr.global_struct->time = (float)q1_sv.time;
        q1_pr.global_struct->self = Q1_EDICT_TO_PROG(hw_host_client->edict);
        Q1_G_INT(Q1_OFS_PARM0) = Q1_PR_TempString(s);
        Q1_PR_ExecuteProgram(q1_pr.fn_SV_ParseClientCommand);
    }

    HW_SV_EndRedirect();
}

/* =========================================================================
 * Client Movement Execution (clc_move -> HW_PlayerMove)
 * ========================================================================= */

static void HW_SV_BuildPhysentsForPlayer(hw_playermove_t *pm, const q1_edict_t *player)
{
    pm->numphysent = 0;
    if (q1_sv.worldmodel) {
        qw_physent_t *w = &pm->physents[pm->numphysent++];
        memset(w, 0, sizeof(*w));
        w->bsp = q1_sv.worldmodel;
        w->submodel = 0;
        w->info = 0;
    }

    vec3_t pmin, pmax;
    for (int i = 0; i < 3; i++) {
        pmin[i] = pm->origin[i] - 256.0f;
        pmax[i] = pm->origin[i] + 256.0f;
    }

    q1_edict_t *area_ents[HW_MAX_PHYSENTS * 2];
    int num_area = Q1_SV_AreaSolidEdicts(pmin, pmax, area_ents, (int)q_countof(area_ents));
    int pl_prog = Q1_EDICT_TO_PROG(player);

    for (int a = 0; a < num_area && pm->numphysent < HW_MAX_PHYSENTS; a++) {
        q1_edict_t *check = area_ents[a];
        if (!check || check->free || check == player || check->v.owner == pl_prog) {
            continue;
        }
        int solid = (int)check->v.solid;
        if (solid != Q1_SOLID_BSP && solid != Q1_SOLID_BBOX && solid != Q1_SOLID_SLIDEBOX) {
            continue;
        }

        qw_physent_t *pe = &pm->physents[pm->numphysent++];
        memset(pe, 0, sizeof(*pe));
        VectorCopy(check->v.origin, pe->origin);
        pe->info = Q1_NUM_FOR_EDICT(check);
        if (solid == Q1_SOLID_BSP && q1_sv.worldmodel && check->v.modelindex >= 1.0f) {
            const char *mname = Q1_PR_GetString(check->v.model);
            if (mname && mname[0] == '*') {
                pe->bsp = q1_sv.worldmodel;
                pe->submodel = atoi(mname + 1);
            } else {
                pe->submodel = -1;
                VectorCopy(check->v.mins, pe->mins);
                VectorCopy(check->v.maxs, pe->maxs);
            }
        } else {
            pe->submodel = -1;
            VectorCopy(check->v.mins, pe->mins);
            VectorCopy(check->v.maxs, pe->maxs);
        }
    }
}

static void HW_SV_RunCmd(hw_sv_client_t *cl, const hw_usercmd_t *ucmd, byte *playertouch)
{
    q1_edict_t *ent = cl->edict;
    if (!ent) return;

    hw_usercmd_t cmd = *ucmd;
    if (cmd.msec > 50) {
        byte half = cmd.msec / 2;
        cmd.msec = half;
        HW_SV_RunCmd(cl, &cmd, playertouch);
        cmd.msec = half;
        cmd.impulse = 0;
        HW_SV_RunCmd(cl, &cmd, playertouch);
        return;
    }

    if (!ent->v.fixangle) {
        VectorCopy(cmd.angles, ent->v.v_angle);
    }
    ent->v.button0 = (cmd.buttons & 1) ? 1.0f : 0.0f;
    ent->v.button2 = (cmd.buttons & 2) ? 1.0f : 0.0f;

    int flags2 = (int)H2_E_GetFloat(ent, q1_pr.h2_f.flags2, 0.0f);
    if ((cmd.buttons & 4) || cl->playerclass == HW_CLASS_DWARF) {
        flags2 |= HW_FL2_CROUCHED;
    } else {
        flags2 &= ~HW_FL2_CROUCHED;
    }
    H2_E_SetFloat(ent, q1_pr.h2_f.flags2, (float)flags2);
    H2_E_SetFloat(ent, q1_pr.h2_f.light_level, (float)cmd.light_level);

    if (cmd.impulse) {
        ent->v.impulse = (float)cmd.impulse;
    }

    if (ent->v.health > 0.0f && !ent->v.fixangle) {
        ent->v.angles[PITCH] = -ent->v.v_angle[PITCH] / 3.0f;
        ent->v.angles[YAW]   = ent->v.v_angle[YAW];
        ent->v.angles[ROLL]  = 0.0f;
    }

    float dt = (float)cmd.msec * 0.001f;
    if (dt > 0.05f) dt = 0.05f;

    if (!cl->spectator && q1_pr.progs) {
        q1_pr.global_struct->frametime = dt;
        q1_pr.global_struct->time = (float)q1_sv.time;
        q1_pr.global_struct->self = Q1_EDICT_TO_PROG(ent);
        if (q1_pr.global_struct->PlayerPreThink) {
            Q1_PR_ExecuteProgram(q1_pr.global_struct->PlayerPreThink);
        }
    }

    hw_playermove_t pm;
    memset(&pm, 0, sizeof(pm));
    for (int i = 0; i < 3; i++) {
        pm.origin[i] = ent->v.origin[i] + (ent->v.mins[i] - hw_player_mins[i]);
    }
    VectorCopy(ent->v.velocity, pm.velocity);
    VectorCopy(ent->v.v_angle, pm.angles);
    pm.spectator     = cl->spectator;
    pm.dead          = (ent->v.health <= 0.0f);
    pm.oldbuttons    = cl->oldbuttons;
    pm.hasted        = H2_E_GetFloat(ent, q1_pr.h2_f.hasted, 1.0f);
    pm.movetype      = (int)ent->v.movetype;
    pm.crouched      = ((int)H2_E_GetFloat(ent, q1_pr.h2_f.hull, 0.0f) == HW_HULL_CROUCH) ||
                       ((cmd.buttons & 4) != 0);
    pm.realtime      = hw_sv.realtime;
    pm.teleport_time = hw_sv.realtime + (double)(ent->v.teleport_time - (float)q1_sv.time);
    pm.cmd           = cmd;

    qw_movevars_t mv = hw_sv.movevars;
    float eg = H2_E_GetFloat(ent, q1_pr.ofs_gravity, 1.0f);
    mv.entgravity = (eg > 0.0f) ? eg : cl->entgravity;
    mv.maxspeed   = cl->maxspeed > 0.0f ? cl->maxspeed : hw_sv.movevars.maxspeed;

    HW_SV_BuildPhysentsForPlayer(&pm, ent);
    HW_PlayerMove(&pm, &mv);

    cl->oldbuttons     = pm.oldbuttons;
    ent->v.waterlevel  = (float)pm.waterlevel;
    ent->v.watertype   = (float)pm.watertype;
    if (pm.onground != -1) {
        ent->v.flags = (float)(((int)ent->v.flags) | Q1_FL_ONGROUND);
        if (pm.onground < pm.numphysent) {
            ent->v.groundentity = Q1_EDICT_TO_PROG(Q1_EDICT_NUM(pm.physents[pm.onground].info));
        }
    } else {
        ent->v.flags = (float)(((int)ent->v.flags) & ~Q1_FL_ONGROUND);
    }

    for (int i = 0; i < 3; i++) {
        ent->v.origin[i] = pm.origin[i] - (ent->v.mins[i] - hw_player_mins[i]);
    }
    VectorCopy(pm.velocity, ent->v.velocity);
    VectorCopy(pm.angles, ent->v.v_angle);

    if (!cl->spectator) {
        Q1_SV_LinkEdict(ent, true);
        for (int i = 0; i < pm.numtouch; i++) {
            int idx = pm.touchindex[i];
            if (idx < 0 || idx >= pm.numphysent) continue;
            int n = pm.physents[idx].info;
            if (n <= 0 || n >= q1_sv.num_edicts) continue;
            q1_edict_t *other = Q1_EDICT_NUM(n);
            if (ent->v.touch) {
                q1_pr.global_struct->self  = Q1_EDICT_TO_PROG(ent);
                q1_pr.global_struct->other = Q1_EDICT_TO_PROG(other);
                Q1_PR_ExecuteProgram(ent->v.touch);
            }
            if (other->v.touch && !(playertouch[n >> 3] & (1 << (n & 7)))) {
                q1_pr.global_struct->self  = Q1_EDICT_TO_PROG(other);
                q1_pr.global_struct->other = Q1_EDICT_TO_PROG(ent);
                Q1_PR_ExecuteProgram(other->v.touch);
                playertouch[n >> 3] |= (byte)(1 << (n & 7));
            }
        }
    }
}

static void HW_SV_ExecuteClientMessage(hw_sv_client_t *cl, sizebuf_t *msg)
{
    hw_sv_frame_t *ack_frame = &cl->frames[cl->netchan.incoming_acknowledged & HW_UPDATE_MASK];
    ack_frame->ping_time = (float)(hw_sv.realtime - ack_frame->senttime);

    if (cl->netchan.incoming_sequence >= cl->netchan.outgoing_sequence) {
        cl->netchan.outgoing_sequence = cl->netchan.incoming_sequence;
    } else {
        cl->send_message = false;
    }

    hw_sv_frame_t *out_frame = &cl->frames[cl->netchan.outgoing_sequence & HW_UPDATE_MASK];
    out_frame->senttime = hw_sv.realtime;
    out_frame->ping_time = -1.0f;

    hw_host_client = cl;
    cl->localtime = q1_sv.time;
    cl->delta_sequence = -1;

    while (msg->readcount < msg->cursize) {
        int c = SZ_ReadByte(msg);
        if (c < 0) break;

        switch (c) {
        case HW_CLC_NOP:
            break;

        case HW_CLC_DELTA:
            cl->delta_sequence = SZ_ReadByte(msg);
            break;

        case HW_CLC_MOVE: {
            hw_usercmd_t oldest, oldcmd, newcmd;
            HW_MSG_ReadUsercmd(msg, &oldest, false);
            HW_MSG_ReadUsercmd(msg, &oldcmd, false);
            HW_MSG_ReadUsercmd(msg, &newcmd, true);

            if (cl->state != HW_CS_SPAWNED || !cl->edict) {
                break;
            }

            byte playertouch[(Q1_MAX_EDICTS + 7) / 8];
            memset(playertouch, 0, sizeof(playertouch));

            int drop = cl->netchan.dropped;
            if (drop < 20) {
                while (drop > 2) {
                    HW_SV_RunCmd(cl, &cl->lastcmd, playertouch);
                    drop--;
                }
                if (drop > 1) HW_SV_RunCmd(cl, &oldest, playertouch);
                if (drop > 0) HW_SV_RunCmd(cl, &oldcmd, playertouch);
            }
            HW_SV_RunCmd(cl, &newcmd, playertouch);

            if (q1_pr.progs) {
                q1_pr.global_struct->time = (float)q1_sv.time;
                q1_pr.global_struct->self = Q1_EDICT_TO_PROG(cl->edict);
                if (!cl->spectator) {
                    if (q1_pr.global_struct->PlayerPostThink) {
                        Q1_PR_ExecuteProgram(q1_pr.global_struct->PlayerPostThink);
                    }
                } else if (q1_pr.fn_SpectatorThink) {
                    Q1_PR_ExecuteProgram(q1_pr.fn_SpectatorThink);
                }
            }

            cl->lastcmd = newcmd;
            cl->lastcmd.buttons = 0;
            break;
        }

        case HW_CLC_STRINGCMD: {
            char s[1024];
            Q1_MSG_ReadString(msg, s, sizeof(s));
            HW_SV_ExecuteUserCommand(s);
            break;
        }

        case HW_CLC_TMOVE: {
            vec3_t o;
            o[0] = Q1_MSG_ReadCoord(msg, 0);
            o[1] = Q1_MSG_ReadCoord(msg, 0);
            o[2] = Q1_MSG_ReadCoord(msg, 0);
            if (cl->spectator && cl->edict) {
                VectorCopy(o, cl->edict->v.origin);
                Q1_SV_LinkEdict(cl->edict, false);
            }
            break;
        }

        case HW_CLC_INV_SELECT: {
            int inv = SZ_ReadByte(msg);
            if (cl->edict && q1_pr.progs) {
                H2_E_SetFloat(cl->edict, q1_pr.h2_f.inventory, (float)inv);
            }
            break;
        }

        case HW_CLC_GET_EFFECT: {
            int idx = SZ_ReadByte(msg);
            if (idx >= 0 && idx < HW_MAX_EFFECTS && hw_sv.effect_len[idx] > 0) {
                HW_SV_ClientWriteReliableBytes(cl, hw_sv.effect_payload[idx],
                                               (size_t)hw_sv.effect_len[idx]);
            }
            break;
        }

        default:
            Com_DPrintf("HexenWorld: unknown clc opcode %d from %s\n",
                        c, QW_NET_AdrToString(&cl->netchan.remote_address));
            cl->drop = true;
            return;
        }
    }
}

/* =========================================================================
 * Connectionless (OOB) Packet Processing
 * ========================================================================= */

static void HW_SVC_DirectConnect(const qw_netadr_t *from)
{
    int portals = atoi(Cmd_Argv(1));
    char userinfo[HW_MAX_INFO_STRING];
    Q_strlcpy(userinfo, Cmd_Argv(2), sizeof(userinfo));

    bool spectator = false;
    const char *s = QW_Info_ValueForKey(userinfo, "spectator");
    if (s[0] && strcmp(s, "0") != 0) {
        if (hw_sv_spectator_password && hw_sv_spectator_password->string[0] &&
            Q_stricmp(hw_sv_spectator_password->string, "none") != 0 &&
            strcmp(hw_sv_spectator_password->string, s) != 0) {
            HW_Netchan_OutOfBandPrint(QW_NS_SERVER, from,
                                      "%c\nrequires a spectator password\n\n", HW_A2C_PRINT);
            return;
        }
        QW_Info_SetValueForStarKey(userinfo, "*spectator", "1", sizeof(userinfo));
        QW_Info_RemoveKey(userinfo, "spectator");
        spectator = true;
    } else {
        s = QW_Info_ValueForKey(userinfo, "password");
        if (hw_sv_password && hw_sv_password->string[0] &&
            Q_stricmp(hw_sv_password->string, "none") != 0 &&
            strcmp(hw_sv_password->string, s) != 0) {
            HW_Netchan_OutOfBandPrint(QW_NS_SERVER, from,
                                      "%c\nserver requires a password\n\n", HW_A2C_PRINT);
            return;
        }
        QW_Info_RemoveKey(userinfo, "password");
    }

    /* Drop any existing slot from the same endpoint */
    for (int i = 0; i < HW_MAX_CLIENTS; i++) {
        if (hw_sv.clients[i].state != HW_CS_FREE &&
            QW_NET_CompareAdr(from, &hw_sv.clients[i].netchan.remote_address)) {
            HW_SV_DropClient(&hw_sv.clients[i]);
            hw_sv.clients[i].state = HW_CS_FREE;
            break;
        }
    }

    int clients = 0, spectators = 0;
    for (int i = 0; i < HW_MAX_CLIENTS; i++) {
        if (hw_sv.clients[i].state == HW_CS_FREE) continue;
        if (hw_sv.clients[i].spectator) spectators++;
        else clients++;
    }

    int maxcl = Q_clip(hw_sv_maxclients ? hw_sv_maxclients->integer : 16, 1, HW_MAX_CLIENTS);
    int maxsp = Q_clip(hw_sv_maxspectators ? hw_sv_maxspectators->integer : 8, 0, HW_MAX_CLIENTS);
    if ((spectator && spectators >= maxsp) || (!spectator && clients >= maxcl)) {
        HW_Netchan_OutOfBandPrint(QW_NS_SERVER, from, "%c\nserver is full\n\n", HW_A2C_PRINT);
        return;
    }

    hw_sv_client_t *newcl = NULL;
    int slot = -1;
    for (int i = 0; i < HW_MAX_CLIENTS; i++) {
        if (hw_sv.clients[i].state == HW_CS_FREE) {
            newcl = &hw_sv.clients[i];
            slot = i;
            break;
        }
    }
    if (!newcl) return;

    memset(newcl, 0, sizeof(*newcl));
    newcl->userid = ++hw_sv.next_userid;
    newcl->portals = portals ? 1 : 0;
    newcl->spectator = spectator;
    Q_strlcpy(newcl->userinfo, userinfo, sizeof(newcl->userinfo));

    int forced_proto = hw_sv_protocol ? hw_sv_protocol->integer : 0;
    if (forced_proto == HW_OLD_PROTOCOL_VERSION ||
        forced_proto == HW_PROTOCOL_VERSION ||
        forced_proto == HW_PROTOCOL_VERSION_EXT) {
        newcl->protocol = forced_proto;
    } else {
        const char *cap = QW_Info_ValueForKey(userinfo, "*cap");
        newcl->protocol = (cap && strchr(cap, 'c')) ? HW_PROTOCOL_VERSION_EXT : HW_PROTOCOL_VERSION;
    }

    HW_Netchan_Setup(QW_NS_SERVER, &newcl->netchan, from);
    newcl->netchan.last_received = hw_sv.realtime;
    newcl->state = HW_CS_CONNECTED;
    newcl->connection_started = hw_sv.realtime;
    SZ_InitWrite(&newcl->datagram, newcl->datagram_buf, sizeof(newcl->datagram_buf));
    newcl->datagram.allowoverflow = true;

    if (q1_sv.edicts && slot + 1 < q1_sv.num_edicts) {
        newcl->edict = Q1_EDICT_NUM(slot + 1);
        Q1_ED_ClearEdict(newcl->edict);
    }

    HW_SV_ExtractFromUserinfo(newcl);

    if (q1_pr.progs && q1_pr.global_struct->SetNewParms) {
        Q1_PR_ExecuteProgram(q1_pr.global_struct->SetNewParms);
        const float *parms = &q1_pr.global_struct->parm1;
        for (int i = 0; i < Q1_NUM_SPAWN_PARMS; i++) {
            newcl->spawn_parms[i] = parms[i];
        }
    }

    HW_Netchan_OutOfBandPrint(QW_NS_SERVER, from, "%c", HW_S2C_CONNECTION);
    Com_Printf("HexenWorld %s '%s' connected from %s (protocol %d)\n",
               spectator ? "Spectator" : "Client", newcl->name,
               QW_NET_AdrToString(from), newcl->protocol);
}

static void HW_SVC_Status(const qw_netadr_t *from)
{
    HW_SV_RefreshServerInfo();
    HW_SV_BeginRedirect(2, NULL, from);
    HW_SV_RedirectPrintf("%s\n", hw_sv.info);
    for (int i = 0; i < HW_MAX_CLIENTS; i++) {
        const hw_sv_client_t *cl = &hw_sv.clients[i];
        if ((cl->state == HW_CS_CONNECTED || cl->state == HW_CS_SPAWNED) && !cl->spectator) {
            int top = atoi(QW_Info_ValueForKey(cl->userinfo, "topcolor"));
            int bot = atoi(QW_Info_ValueForKey(cl->userinfo, "bottomcolor"));
            const char *skin = QW_Info_ValueForKey(cl->userinfo, "skin");
            HW_SV_RedirectPrintf("%d %d %d %d \"%s\" \"%s\" %d %d\n",
                                 cl->userid, cl->old_frags,
                                 (int)((hw_sv.realtime - cl->connection_started) / 60.0),
                                 HW_SV_CalcPing(cl), cl->name, skin, top, bot);
        }
    }
    HW_SV_EndRedirect();
}

static void HW_SV_ConnectionlessPacket(const qw_netadr_t *from, sizebuf_t *msg)
{
    msg->readcount = 4; /* skip -1 */
    char line[1024];
    size_t l = 0;
    while (msg->readcount < msg->cursize && l + 1 < sizeof(line)) {
        int ch = SZ_ReadByte(msg);
        if (ch <= 0 || ch == '\n') break;
        line[l++] = (char)ch;
    }
    line[l] = '\0';

    Cmd_TokenizeString(line, false);
    const char *c = Cmd_Argv(0);
    if (!c[0]) return;

    if (!strcmp(c, "ping") || (c[0] == HW_A2A_PING && c[1] == '\0')) {
        byte ack = HW_A2A_ACK;
        HW_NET_SendPacket(QW_NS_SERVER, 1, &ack, from);
    } else if (c[0] == HW_A2S_ECHO) {
        HW_NET_SendPacket(QW_NS_SERVER, (int)msg->cursize, msg->data, from);
    } else if (!strcmp(c, "status")) {
        HW_SVC_Status(from);
    } else if (!strcmp(c, "connect")) {
        HW_SVC_DirectConnect(from);
    } else if (!strcmp(c, "rcon")) {
        HW_SV_BeginRedirect(2, NULL, from);
        if (!hw_sv_rcon_password || !hw_sv_rcon_password->string[0] ||
            strcmp(Cmd_Argv(1), hw_sv_rcon_password->string) != 0) {
            HW_SV_RedirectPrintf("Bad rcon_password.\n");
        } else {
            char cmdline[1024];
            cmdline[0] = '\0';
            for (int i = 2; i < Cmd_Argc(); i++) {
                if (i > 2) Q_strlcat(cmdline, " ", sizeof(cmdline));
                Q_strlcat(cmdline, Cmd_Argv(i), sizeof(cmdline));
            }
            Cmd_ExecuteString(&cmd_buffer, cmdline);
            HW_SV_RedirectPrintf("rcon ok\n");
        }
        HW_SV_EndRedirect();
    }
}

/* =========================================================================
 * Server Frame & Snapshot Dispatch
 * ========================================================================= */

static void HW_SV_ReadPackets(void)
{
    byte pkt_buf[HW_MAX_MSGLEN + HW_PACKET_HEADER];
    sizebuf_t msg;
    qw_netadr_t from;

    SZ_InitWrite(&msg, pkt_buf, sizeof(pkt_buf));
    while (HW_NET_GetPacket(QW_NS_SERVER, &from, &msg)) {
        if (msg.cursize >= 4 && (int32_t)RL32(msg.data) == -1) {
            HW_SV_ConnectionlessPacket(&from, &msg);
            continue;
        }
        for (int i = 0; i < HW_MAX_CLIENTS; i++) {
            hw_sv_client_t *cl = &hw_sv.clients[i];
            if (cl->state == HW_CS_FREE || cl->state == HW_CS_ZOMBIE) continue;
            if (!QW_NET_CompareAdr(&from, &cl->netchan.remote_address)) continue;
            if (HW_Netchan_Process(&cl->netchan, &msg, hw_sv.realtime)) {
                if (cl->state != HW_CS_ZOMBIE) {
                    cl->send_message = true;
                    HW_SV_ExecuteClientMessage(cl, &msg);
                }
            }
            break;
        }
    }
}

static void HW_SV_SendClientMessages(void)
{
    /* Flush server-wide reliable_datagram to all active clients */
    if (hw_sv.reliable_datagram.cursize > 0) {
        for (int i = 0; i < HW_MAX_CLIENTS; i++) {
            hw_sv_client_t *cl = &hw_sv.clients[i];
            if (cl->state >= HW_CS_CONNECTED) {
                HW_SV_ClientWriteReliableBytes(cl, hw_sv.reliable_datagram.data,
                                               hw_sv.reliable_datagram.cursize);
            }
        }
        SZ_Clear(&hw_sv.reliable_datagram);
    }

    /* Broadcast userinfo/frag updates & periodic pings */
    bool send_pings = (hw_sv.realtime >= hw_sv.next_ping_update);
    if (send_pings) {
        hw_sv.next_ping_update = hw_sv.realtime + 2.0;
    }

    for (int i = 0; i < HW_MAX_CLIENTS; i++) {
        hw_sv_client_t *cl = &hw_sv.clients[i];
        if (cl->state == HW_CS_ZOMBIE) {
            double zt = hw_sv_zombietime ? hw_sv_zombietime->value : 2.0;
            if (hw_sv.realtime - cl->connection_started > zt) {
                cl->state = HW_CS_FREE;
            }
            continue;
        }
        if (cl->state < HW_CS_CONNECTED) continue;

        if (cl->drop) {
            HW_SV_DropClient(cl);
            cl->drop = false;
            continue;
        }

        double timeout = hw_sv_timeout ? hw_sv_timeout->value : 65.0;
        if (cl->netchan.remote_address.type != QW_NA_LOOPBACK &&
            hw_sv.realtime - cl->netchan.last_received > timeout) {
            Com_Printf("HexenWorld client '%s' timed out\n", cl->name);
            HW_SV_DropClient(cl);
            continue;
        }

        /* Promote queued backbuf reliable blocks when netchan reliable buffer drains */
        if (cl->num_backbuf > 0 && cl->netchan.reliable_length == 0 && cl->netchan.message.cursize == 0) {
            SZ_Write(&cl->netchan.message, cl->backbuf_data[0], (size_t)cl->backbuf_size[0]);
            cl->num_backbuf--;
            for (int b = 0; b < cl->num_backbuf; b++) {
                memcpy(cl->backbuf_data[b], cl->backbuf_data[b + 1], (size_t)cl->backbuf_size[b + 1]);
                cl->backbuf_size[b] = cl->backbuf_size[b + 1];
            }
        }

        if (cl->state == HW_CS_SPAWNED && cl->edict) {
            int cur_frags = (int)cl->edict->v.frags;
            if (cur_frags != cl->old_frags) {
                cl->old_frags = cur_frags;
                int level = Q_clip((int)H2_E_GetFloat(cl->edict, q1_pr.h2_f.level, 1.0f), 0, 31);
                SZ_WriteByte(&hw_sv.reliable_datagram, HW_SVC_UPDATEDMINFO);
                SZ_WriteByte(&hw_sv.reliable_datagram, i);
                SZ_WriteShort(&hw_sv.reliable_datagram, cur_frags);
                SZ_WriteByte(&hw_sv.reliable_datagram, ((cl->playerclass & 7) << 5) | (level & 31));
            }
        }

        if (cl->sendinfo) {
            cl->sendinfo = false;
            HW_SV_FullClientUpdate(cl, &hw_sv.reliable_datagram);
        }

        if (send_pings && cl->state == HW_CS_SPAWNED) {
            SZ_WriteByte(&hw_sv.reliable_datagram, HW_SVC_UPDATEPING);
            SZ_WriteByte(&hw_sv.reliable_datagram, i);
            SZ_WriteShort(&hw_sv.reliable_datagram, HW_SV_CalcPing(cl));
        }

        if (!cl->send_message) {
            continue;
        }
        if (!HW_Netchan_CanPacket(&cl->netchan, hw_sv.realtime)) {
            cl->chokecount++;
            continue;
        }

        byte send_buf[HW_MAX_DATAGRAM + 64];
        sizebuf_t msg;
        SZ_InitWrite(&msg, send_buf, sizeof(send_buf));
        msg.allowoverflow = true;

        if (cl->state == HW_CS_SPAWNED && cl->edict) {
            if (cl->chokecount > 0) {
                SZ_WriteByte(&msg, HW_SVC_CHOKECOUNT);
                SZ_WriteByte(&msg, min(cl->chokecount, 255));
                cl->chokecount = 0;
            }

            /* Deliver delta-tracked stats & SC1/SC2 inventory reliably so
             * dropped UDP packets never permanently desync HUD/inventory state. */
            if (HW_Netchan_CanReliable(&cl->netchan, hw_sv.realtime)) {
                byte rel_buf[HW_MAX_DATAGRAM];
                sizebuf_t rel;
                SZ_InitWrite(&rel, rel_buf, sizeof(rel_buf));
                rel.allowoverflow = true;

                int stats[32];
                memset(stats, 0, sizeof(stats));
                stats[Q1_STAT_HEALTH] = (int)cl->edict->v.health;
                stats[Q1_STAT_WEAPON] = Q1_SV_ModelIndex(Q1_PR_GetString(cl->edict->v.weaponmodel));
                stats[Q1_STAT_WEAPONFRAME] = (int)cl->edict->v.weaponframe;
                stats[Q1_STAT_ACTIVEWEAPON] = (int)cl->edict->v.weapon;
                stats[HW_STAT_ITEMS] = (int)cl->edict->v.items;
                for (int s = 0; s < 32; s++) {
                    if (stats[s] != cl->stats[s]) {
                        cl->stats[s] = stats[s];
                        if (stats[s] >= 0 && stats[s] <= 255) {
                            SZ_WriteByte(&rel, HW_SVC_UPDATESTAT);
                            SZ_WriteByte(&rel, s);
                            SZ_WriteByte(&rel, stats[s]);
                        } else {
                            SZ_WriteByte(&rel, HW_SVC_UPDATESTATLONG);
                            SZ_WriteByte(&rel, s);
                            SZ_WriteLong(&rel, stats[s]);
                        }
                    }
                }

                HW_SV_WriteInventory(cl, cl->edict, &rel);

                if (rel.cursize > 0 && !rel.overflowed) {
                    HW_SV_ClientWriteReliableBytes(cl, rel.data, rel.cursize);
                }
            }

            /* Write players, delta entities, and packed missiles */
            HW_SV_WriteEntitiesToClient(cl, &msg);

            /* Append unreliable broadcasts and client datagram */
            if (hw_sv.datagram.cursize > 0 &&
                msg.maxsize - msg.cursize >= hw_sv.datagram.cursize) {
                SZ_Write(&msg, hw_sv.datagram.data, hw_sv.datagram.cursize);
            }
            if (cl->datagram.cursize > 0 &&
                msg.maxsize - msg.cursize >= cl->datagram.cursize) {
                SZ_Write(&msg, cl->datagram.data, cl->datagram.cursize);
            }
            SZ_Clear(&cl->datagram);

            if (msg.overflowed) {
                SZ_Clear(&msg);
                cl->frames[cl->netchan.incoming_sequence & HW_UPDATE_MASK].valid = false;
            } else {
                cl->frames[cl->netchan.incoming_sequence & HW_UPDATE_MASK].valid = true;
            }
        }

        HW_Netchan_Transmit(&cl->netchan, (int)msg.cursize, msg.data, hw_sv.realtime);
        cl->send_message = false;
    }

    SZ_Clear(&hw_sv.datagram);
    /* Clear per-frame one-shot wpn_sound fields */
    if (q1_pr.h2_f.wpn_sound >= 0 && q1_sv.edicts) {
        int max_e = min(q1_sv.num_edicts, HW_MAX_WIRE_EDICTS);
        for (int e = 1; e < max_e; e++) {
            q1_edict_t *ent = Q1_EDICT_NUM(e);
            if (!ent->free) {
                H2_E_SetFloat(ent, q1_pr.h2_f.wpn_sound, 0.0f);
            }
        }
    }
}

/* =========================================================================
 * Server Lifecycle, SpawnServer & Console Commands
 * ========================================================================= */

static void HW_SV_CreateBaselines(void)
{
    memset(hw_sv.baselines, 0, sizeof(hw_sv.baselines));
    int max_e = min(q1_sv.num_edicts, HW_MAX_WIRE_EDICTS);

    for (int entnum = 0; entnum < max_e; entnum++) {
        q1_edict_t *svent = Q1_EDICT_NUM(entnum);
        if (svent->free) continue;
        if (entnum > HW_MAX_CLIENTS && !svent->v.modelindex) continue;

        hw_entity_state_t *b = &hw_sv.baselines[entnum];
        b->number = entnum;
        VectorCopy(svent->v.origin, b->origin);
        VectorCopy(svent->v.angles, b->angles);
        b->frame   = (int)svent->v.frame;
        b->skinnum = (int)svent->v.skin;
        if (entnum > 0 && entnum <= HW_MAX_CLIENTS) {
            b->colormap   = entnum;
            b->modelindex = hw_sv.playermodel_idx[0] > 0 ? hw_sv.playermodel_idx[0] : (int)svent->v.modelindex;
        } else {
            b->colormap   = 0;
            b->modelindex = (int)svent->v.modelindex;
        }
        b->scale     = (byte)(((int)(H2_E_GetFloat(svent, q1_pr.h2_f.scale, 0.0f) * 100.0f)) & 0xff);
        b->drawflags = (byte)(((int)H2_E_GetFloat(svent, q1_pr.h2_f.drawflags, 0.0f)) & 0xff);
        b->abslight  = (byte)(((int)(H2_E_GetFloat(svent, q1_pr.h2_f.abslight, 0.0f) * 255.0f)) & 0xff);

        if (!HW_SV_FlushSignon(24))
            break;
        SZ_WriteByte(&hw_sv.signon, HW_SVC_SPAWNBASELINE);
        SZ_WriteShort(&hw_sv.signon, entnum);
        SZ_WriteShort(&hw_sv.signon, b->modelindex);
        SZ_WriteByte(&hw_sv.signon, b->frame & 0xff);
        SZ_WriteByte(&hw_sv.signon, b->colormap & 0xff);
        SZ_WriteByte(&hw_sv.signon, b->skinnum & 0xff);
        SZ_WriteByte(&hw_sv.signon, b->scale);
        SZ_WriteByte(&hw_sv.signon, b->drawflags);
        SZ_WriteByte(&hw_sv.signon, b->abslight);
        for (int i = 0; i < 3; i++) {
            Q1_MSG_WriteCoord(&hw_sv.signon, b->origin[i], 0);
            Q1_MSG_WriteAngle(&hw_sv.signon, b->angles[i], 0);
        }
    }
    hw_sv.signon_buffer_size[hw_sv.num_signon_buffers - 1] = (int)hw_sv.signon.cursize;
}

bool HW_SV_SpawnServer(const char *mapname)
{
    if (!hw_sv.inited) {
        HW_SV_Init();
    }
    if (!mapname || !mapname[0]) {
        return false;
    }

    /* Save spawn parms for existing connected clients across level transitions */
    if (q1_sv.active && q1_pr.progs) {
        for (int i = 0; i < HW_MAX_CLIENTS; i++) {
            hw_sv_client_t *cl = &hw_sv.clients[i];
            if (cl->state != HW_CS_SPAWNED || !cl->edict) continue;
            cl->state = HW_CS_CONNECTED;
            if (q1_pr.global_struct->SetChangeParms) {
                q1_pr.global_struct->self = Q1_EDICT_TO_PROG(cl->edict);
                Q1_PR_ExecuteProgram(q1_pr.global_struct->SetChangeParms);
                const float *parms = &q1_pr.global_struct->parm1;
                for (int j = 0; j < Q1_NUM_SPAWN_PARMS; j++) {
                    cl->spawn_parms[j] = parms[j];
                }
            }
        }
    }

    char clean_map[64];
    Q_strlcpy(clean_map, mapname, sizeof(clean_map));
    if (!Q_strncasecmp(clean_map, "maps/", 5)) {
        memmove(clean_map, clean_map + 5, strlen(clean_map + 5) + 1u);
    }
    size_t cmlen = strlen(clean_map);
    if (cmlen > 4 && !Q_stricmp(clean_map + cmlen - 4, ".bsp")) {
        clean_map[cmlen - 4] = '\0';
    }

    hw_sv.spawncount++;
    q1_sv.active = false;
    q1_sv.state = Q1_SS_LOADING;

    if (q1_sv.worldmodel) {
        BSP_Free(q1_sv.worldmodel);
        q1_sv.worldmodel = NULL;
    }
    if (q1_sv.edicts) {
        Z_Free(q1_sv.edicts);
        q1_sv.edicts = NULL;
    }

    memset(&q1_sv, 0, sizeof(q1_sv));
    SZ_InitWrite(&hw_sv.datagram, hw_sv.datagram_buf, sizeof(hw_sv.datagram_buf));
    hw_sv.datagram.allowoverflow = true;
    SZ_InitWrite(&hw_sv.reliable_datagram, hw_sv.reliable_datagram_buf, sizeof(hw_sv.reliable_datagram_buf));
    SZ_InitWrite(&hw_sv.multicast, hw_sv.multicast_buf, sizeof(hw_sv.multicast_buf));
    SZ_InitWrite(&hw_sv.signon, hw_sv.signon_buffers[0], HW_SIGNON_BUF_SIZE);
    hw_sv.num_signon_buffers = 1;
    hw_sv.signon_overflow_warned = false;
    memset(hw_sv.signon_buffer_size, 0, sizeof(hw_sv.signon_buffer_size));
    memset(hw_sv.effect_len, 0, sizeof(hw_sv.effect_len));
    hw_sv.def_losses = 0;
    hw_sv.att_losses = 0;
    hw_sv.keyholder = -1;
    hw_sv.doc = -1;
    hw_sv.next_effect_id = 1;
    hw_sv.next_multieffect_id = 1;
    hw_sv.midi_name[0] = '\0';
    hw_sv.cd_track = 0;

    Q_strlcpy(q1_sv.name, clean_map, sizeof(q1_sv.name));
    Q_snprintf(q1_sv.modelname, sizeof(q1_sv.modelname), "maps/%s.bsp", clean_map);

    H2_Strings_Init();

    /* Load hwprogs.dat first (canonical HexenWorld), falling back to progs.dat */
    const char *progs_file = FS_FileExists("hwprogs.dat") ? "hwprogs.dat" : "progs.dat";
    if (!Q1_PR_LoadProgs(progs_file)) {
        Com_EPrintf("HW_SV_SpawnServer: failed to load %s\n", progs_file);
        return false;
    }

    int err = BSP_Load(q1_sv.modelname, &q1_sv.worldmodel);
    if (err != Q_ERR_SUCCESS || !q1_sv.worldmodel || !q1_sv.worldmodel->q1_data) {
        Com_EPrintf("HW_SV_SpawnServer: couldn't load %s\n", q1_sv.modelname);
        return false;
    }

    q1_svs.maxclients = HW_MAX_CLIENTS;
    q1_svs.maxclientslimit = HW_MAX_CLIENTS;
    q1_svs.changelevel_issued = false;

    q1_sv.max_edicts = HW_MAX_WIRE_EDICTS;
    q1_sv.edicts = Z_Mallocz((size_t)q1_sv.max_edicts * (size_t)q1_pr.edict_size);
    q1_sv.num_edicts = HW_MAX_CLIENTS + 1;
    for (int i = 0; i < HW_MAX_CLIENTS; i++) {
        q1_edict_t *ce = Q1_EDICT_NUM(i + 1);
        Q1_ED_ClearEdict(ce);
        hw_sv.clients[i].edict = ce;
        hw_sv.clients[i].old_frags = 0;
    }

    q1_sv.time = 1.0;
    q1_sv.state = Q1_SS_LOADING;
    q1_sv.protocol = HW_PROTOCOL_VERSION;
    q1_sv.active = true;

    Q1_SV_ClearWorld();

    /* Precache world and inline submodels (*1..*N) */
    Q_strlcpy(q1_sv.model_precache[1], q1_sv.modelname, sizeof(q1_sv.model_precache[1]));
    q1_sv.models[1] = q1_sv.worldmodel;
    int num_sm = q1_sv.worldmodel->q1_data->num_submodels;
    for (int i = 1; i < num_sm && i + 1 < HW_MAX_MODELS; i++) {
        Q_snprintf(q1_sv.model_precache[i + 1], sizeof(q1_sv.model_precache[i + 1]), "*%d", i);
        q1_sv.models[i + 1] = q1_sv.worldmodel;
    }

    q1_edict_t *world = Q1_EDICT_NUM(0);
    Q1_ED_ClearEdict(world);
    world->v.model = Q1_PR_SetEngineString(q1_sv.modelname);
    world->v.modelindex = 1.0f;
    world->v.solid = Q1_SOLID_BSP;
    world->v.movetype = Q1_MOVETYPE_PUSH;

    q1_pr.global_struct->world      = Q1_EDICT_TO_PROG(world);
    q1_pr.global_struct->mapname    = Q1_PR_SetEngineString(q1_sv.name);
    q1_pr.global_struct->deathmatch = hw_sv_deathmatch ? hw_sv_deathmatch->value : 1.0f;
    q1_pr.global_struct->coop       = hw_sv_coop ? hw_sv_coop->value : 0.0f;
    q1_pr.global_struct->teamplay   = hw_sv_teamplay ? hw_sv_teamplay->value : 0.0f;
    HW_SV_SyncHwGlobalsToVM();

    if (q1_sv.worldmodel->entitystring) {
        Q1_ED_LoadFromFile(q1_sv.worldmodel->entitystring);
    }

    /* Warm up world physics so items/doors settle before baselines are captured */
    q1_host_frametime = 0.05;
    Q1_SV_Physics();
    Q1_SV_Physics();

    /* Cache standard HexenWorld player and missile model indices if precached */
    static const char *const kClassModels[HW_MAX_PLAYER_CLASS] = {
        "models/paladin.mdl",
        "models/crusader.mdl",
        "models/necro.mdl",
        "models/assassin.mdl",
        "models/succubus.mdl",
        "models/hank.mdl"
    };
    for (int k = 0; k < HW_MAX_PLAYER_CLASS; k++) {
        hw_sv.playermodel_idx[k] = Q1_SV_ModelIndex(kClassModels[k]);
    }
    hw_sv.magicmiss_idx = Q1_SV_ModelIndex("models/ball.mdl");

    if (q1_sv.worldmodel && q1_sv.worldmodel->q1_data) {
        Q_strlcpy(hw_sv.midi_name, q1_sv.worldmodel->q1_data->worldspawn.midi, sizeof(hw_sv.midi_name));
        if (q1_sv.worldmodel->q1_data->worldspawn.cd_track > 0)
            hw_sv.cd_track = q1_sv.worldmodel->q1_data->worldspawn.cd_track;
    }
    if (hw_sv.cd_track <= 0 && world->v.sounds > 0.0f) {
        hw_sv.cd_track = (int)world->v.sounds;
    }

    HW_SV_CreateBaselines();
    HW_SV_SyncMovevars();
    HW_SV_RefreshServerInfo();

    q1_sv.state = Q1_SS_ACTIVE;
    hw_sv.next_physics_time = hw_sv.realtime;

    /* Ensure server socket is listening on UDP 26950 (or configured port) */
    if (!HW_NET_IsListening()) {
        cvar_t *p = Cvar_FindVar("port");
        if (!p || p->integer <= 0) p = Cvar_FindVar("net_port");
        int listen_port = (p && p->integer > 0) ? p->integer : HW_PORT_SERVER;
        HW_NET_Listen(true, listen_port);
    }

    /* Notify any already-connected clients to reconnect for the new level */
    for (int i = 0; i < HW_MAX_CLIENTS; i++) {
        if (hw_sv.clients[i].state >= HW_CS_CONNECTED) {
            HW_SV_StuffCmd(i, "changing\n");
            HW_SV_StuffCmd(i, "reconnect\n");
        }
    }

    Com_Printf("HexenWorld server spawned map '%s' (%s, %s)\n",
               q1_sv.name, progs_file,
               HW_SV_IsSiegeMode() ? "Siege" : "Deathmatch");
    return true;
}

bool HW_SV_IsActive(void)
{
    return q1_sv.active && Com_GameIsHexenWorld();
}

void HW_SV_Listen(bool enable, int port)
{
    HW_NET_Listen(enable, port > 0 ? port : HW_PORT_SERVER);
}

unsigned HW_SV_Frame(unsigned msec)
{
    if (!hw_sv.inited) {
        return msec;
    }

    double dt = (double)msec * 0.001;
    if (dt < 0.0) dt = 0.0;
    if (dt > 0.25) dt = 0.25;
    hw_sv.realtime += dt;

    HW_SV_ReadPackets();

    if (!q1_sv.active) {
        return msec;
    }

    double mintic = hw_sv_mintic ? (double)hw_sv_mintic->value : 0.013;
    double maxtic = hw_sv_maxtic ? (double)hw_sv_maxtic->value : 0.1;
    if (mintic < 0.005) mintic = 0.005;
    if (maxtic < mintic) maxtic = mintic;

    if (!q1_sv.paused && hw_sv.realtime >= hw_sv.next_physics_time) {
        double pstep = hw_sv.realtime - hw_sv.next_physics_time + mintic;
        if (pstep > maxtic) pstep = maxtic;
        hw_sv.next_physics_time = hw_sv.realtime + mintic;

        HW_SV_SyncMovevars();
        HW_SV_SyncHwGlobalsToVM();

        q1_host_frametime = pstep;
        if (q1_pr.progs) {
            q1_pr.global_struct->frametime = (float)pstep;
        }
        Q1_SV_Physics();
    }

    HW_SV_SendClientMessages();

    for (int i = 0; i < HW_MAX_CLIENTS; i++) {
        if (hw_sv.clients[i].state >= HW_CS_CONNECTED) {
            return 4u;
        }
    }
    return 13u;
}

static void HW_SV_Map_f(void)
{
    if (Cmd_Argc() < 2) {
        Com_Printf("usage: map <mapname>\n");
        return;
    }
    if (!HW_SV_SpawnServer(Cmd_Argv(1))) {
        return;
    }
#if USE_CLIENT
    if (!COM_DEDICATED) {
        HW_CL_Connect("local");
    }
#endif
}

static void HW_SV_ConSay_f(void)
{
    if (!q1_sv.active || Cmd_Argc() < 2) {
        return;
    }
    HW_SV_BroadcastPrint(HW_PRINT_CHAT, va("console: %s\n", Cmd_Args()));
}

static void HW_SV_Status_f(void)
{
    HW_SV_RefreshServerInfo();
    Com_Printf("HexenWorld server status:\n");
    Com_Printf("  map      : %s (%s)\n", q1_sv.active ? q1_sv.name : "(none)",
               HW_SV_IsSiegeMode() ? "Siege" : "Deathmatch");
    Com_Printf("  port     : %d (Huffman active)\n", HW_NET_ListenPort());
    Com_Printf("  protocol : %d/%d\n", HW_PROTOCOL_VERSION, HW_PROTOCOL_VERSION_EXT);
    int count = 0;
    for (int i = 0; i < HW_MAX_CLIENTS; i++) {
        const hw_sv_client_t *cl = &hw_sv.clients[i];
        if (cl->state < HW_CS_CONNECTED) continue;
        Com_Printf("  #%2d uid=%d frags=%d ping=%dms class=%s team=%d name=\"%s\" (%s)\n",
                   i, cl->userid, cl->old_frags, HW_SV_CalcPing(cl),
                   H2_ClassName(cl->playerclass), cl->siege_team,
                   cl->name, QW_NET_AdrToString(&cl->netchan.remote_address));
        count++;
    }
    Com_Printf("  players  : %d\n", count);
}

static void HW_SV_Serverinfo_f(void)
{
    if (Cmd_Argc() == 1) {
        HW_SV_RefreshServerInfo();
        Com_Printf("serverinfo: %s\n", hw_sv.info);
        return;
    }
    if (Cmd_Argc() == 3) {
        QW_Info_SetValueForKey(hw_sv.info, Cmd_Argv(1), Cmd_Argv(2), sizeof(hw_sv.info));
    }
}

static void HW_SV_Localinfo_f(void)
{
    if (Cmd_Argc() == 1) {
        Com_Printf("localinfo: %s\n", hw_sv.localinfo);
        return;
    }
    if (Cmd_Argc() == 3) {
        QW_Info_SetValueForKey(hw_sv.localinfo, Cmd_Argv(1), Cmd_Argv(2), sizeof(hw_sv.localinfo));
    }
}

static void HW_SV_Kick_f(void)
{
    if (Cmd_Argc() < 2) return;
    const char *target = Cmd_Argv(1);
    int uid = atoi(target);
    for (int i = 0; i < HW_MAX_CLIENTS; i++) {
        hw_sv_client_t *cl = &hw_sv.clients[i];
        if (cl->state < HW_CS_CONNECTED) continue;
        if ((uid > 0 && cl->userid == uid) || !Q_stricmp(cl->name, target)) {
            HW_SV_BroadcastPrint(HW_PRINT_HIGH, va("%s was kicked\n", cl->name));
            HW_SV_DropClient(cl);
            return;
        }
    }
}

void HW_SV_Init(void)
{
    if (hw_sv.inited) {
        return;
    }
    memset(&hw_sv, 0, sizeof(hw_sv));
    HW_NET_Init();
    HW_Netchan_Init();
    HW_Pmove_DefaultMovevars(&hw_sv.movevars);
    hw_sv.keyholder = -1;
    hw_sv.doc = -1;
    hw_sv.next_effect_id = 1;
    hw_sv.next_multieffect_id = 1;

    /* Initialize shared Q1 server cvars used by q1_sv_phys.c and h2_pr_cmds.c */
    q1_skill              = Cvar_Get("skill", "1", 0);
    q1_coop               = Cvar_Get("coop", "0", 0);
    q1_deathmatch         = Cvar_Get("deathmatch", "1", CVAR_SERVERINFO);
    q1_teamplay           = Cvar_Get("teamplay", "0", CVAR_SERVERINFO);
    q1_fraglimit          = Cvar_Get("fraglimit", "0", CVAR_SERVERINFO);
    q1_timelimit          = Cvar_Get("timelimit", "0", CVAR_SERVERINFO);
    q1_samelevel          = Cvar_Get("samelevel", "0", CVAR_SERVERINFO);
    q1_noexit             = Cvar_Get("noexit", "0", 0);
    q1_nomonsters         = Cvar_Get("nomonsters", "0", 0);
    q1_registered         = Cvar_Get("registered", "1", 0);
    q1_temp1              = Cvar_Get("temp1", "0", 0);
    q1_saved1             = Cvar_Get("saved1", "0", 0);
    q1_saved2             = Cvar_Get("saved2", "0", 0);
    q1_saved3             = Cvar_Get("saved3", "0", 0);
    q1_saved4             = Cvar_Get("saved4", "0", 0);
    q1_savedgamecfg       = Cvar_Get("savedgamecfg", "0", 0);
    q1_scratch1           = Cvar_Get("scratch1", "0", 0);
    q1_scratch2           = Cvar_Get("scratch2", "0", 0);
    q1_scratch3           = Cvar_Get("scratch3", "0", 0);
    q1_scratch4           = Cvar_Get("scratch4", "0", 0);
    q1_sv_gravity         = Cvar_Get("sv_gravity", "800", 0);
    q1_sv_friction        = Cvar_Get("sv_friction", "6", 0);
    q1_sv_edgefriction    = Cvar_Get("edgefriction", "2", 0);
    q1_sv_stopspeed       = Cvar_Get("sv_stopspeed", "100", 0);
    q1_sv_maxspeed        = Cvar_Get("sv_maxspeed", "320", 0);
    q1_sv_maxvelocity     = Cvar_Get("sv_maxvelocity", "2000", 0);
    q1_sv_accelerate      = Cvar_Get("sv_accelerate", "10", 0);
    q1_sv_idealpitchscale = Cvar_Get("sv_idealpitchscale", "0.8", 0);
    q1_sv_aim             = Cvar_Get("sv_aim", "2", 0);
    q1_sv_nostep          = Cvar_Get("sv_nostep", "0", 0);
    q1_sv_cheats          = Cvar_Get("sv_cheats", "0", 0);
    q1_sv_protocol        = Cvar_Get("sv_protocol", "0", 0);
    q1_sv_ticrate         = Cvar_Get("sys_ticrate", "0.013", 0);
    q1_max_edicts         = Cvar_Get("sv_max_edicts", "512", 0);
    q1_hostname           = Cvar_Get("hostname", "fnTech2 HexenWorld", CVAR_ARCHIVE);
    q1_pausable           = Cvar_Get("pausable", "1", 0);
    q1_hipnotic           = NULL;
    q1_rogue              = NULL;

    hw_sv_hostname               = q1_hostname;
    hw_sv_maxclients             = Cvar_Get("maxclients", "16", CVAR_SERVERINFO);
    hw_sv_maxspectators          = Cvar_Get("maxspectators", "8", 0);
    hw_sv_password               = Cvar_Get("password", "", 0);
    hw_sv_spectator_password     = Cvar_Get("spectator_password", "", 0);
    hw_sv_rcon_password          = Cvar_Get("rcon_password", "", CVAR_PRIVATE);
    hw_sv_deathmatch             = q1_deathmatch;
    hw_sv_coop                   = q1_coop;
    hw_sv_teamplay               = q1_teamplay;
    hw_sv_timelimit              = q1_timelimit;
    hw_sv_fraglimit              = q1_fraglimit;
    hw_sv_dmMode                 = Cvar_Get("dmMode", "0", CVAR_SERVERINFO);
    hw_sv_randomclass            = Cvar_Get("randomclass", "0", 0);
    hw_sv_damageScale            = Cvar_Get("damageScale", "1", 0);
    hw_sv_meleeDamScale          = Cvar_Get("meleeDamScale", "0.66", 0);
    hw_sv_shyRespawn             = Cvar_Get("shyRespawn", "0", 0);
    hw_sv_spartanPrint           = Cvar_Get("spartanPrint", "1", 0);
    hw_sv_manaScale              = Cvar_Get("manaScale", "1", 0);
    hw_sv_tomeMode               = Cvar_Get("tomeMode", "0", 0);
    hw_sv_tomeRespawn            = Cvar_Get("tomeRespawn", "0", 0);
    hw_sv_w2Respawn              = Cvar_Get("w2Respawn", "0", 0);
    hw_sv_altRespawn             = Cvar_Get("altRespawn", "0", 0);
    hw_sv_fixedLevel             = Cvar_Get("fixedLevel", "0", 0);
    hw_sv_autoItems              = Cvar_Get("autoItems", "0", 0);
    hw_sv_easyFourth             = Cvar_Get("easyFourth", "0", 0);
    hw_sv_patternRunner          = Cvar_Get("patternRunner", "0", 0);
    hw_sv_exp_mult               = Cvar_Get("exp_mult", "1", 0);
    hw_sv_maxspeed               = q1_sv_maxspeed;
    hw_sv_spectatormaxspeed      = Cvar_Get("sv_spectatormaxspeed", "500", 0);
    hw_sv_gravity                = q1_sv_gravity;
    hw_sv_stopspeed              = q1_sv_stopspeed;
    hw_sv_accelerate             = q1_sv_accelerate;
    hw_sv_airaccelerate          = Cvar_Get("sv_airaccelerate", "0.7", 0);
    hw_sv_wateraccelerate        = Cvar_Get("sv_wateraccelerate", "10", 0);
    hw_sv_friction               = q1_sv_friction;
    hw_sv_waterfriction          = Cvar_Get("sv_waterfriction", "1", 0);
    hw_sv_mintic                 = Cvar_Get("sv_mintic", "0.013", 0);
    hw_sv_maxtic                 = Cvar_Get("sv_maxtic", "0.1", 0);
    hw_sv_timeout                = Cvar_Get("timeout", "65", 0);
    hw_sv_zombietime             = Cvar_Get("zombietime", "2", 0);
    hw_sv_allow_download         = Cvar_Get("allow_download", "1", 0);
    hw_sv_allow_download_maps    = Cvar_Get("allow_download_maps", "1", 0);
    hw_sv_allow_download_models  = Cvar_Get("allow_download_models", "1", 0);
    hw_sv_allow_download_sounds  = Cvar_Get("allow_download_sounds", "1", 0);
    hw_sv_allow_download_skins   = Cvar_Get("allow_download_skins", "1", 0);
    hw_sv_spectalk               = Cvar_Get("sv_spectalk", "1", 0);
    hw_sv_protocol               = q1_sv_protocol;

    Cmd_RemoveCommand("map");
    Cmd_AddCommand("map", HW_SV_Map_f);
    Cmd_RemoveCommand("changelevel");
    Cmd_AddCommand("changelevel", HW_SV_Map_f);
    Cmd_RemoveCommand("status");
    Cmd_AddCommand("status", HW_SV_Status_f);
    Cmd_RemoveCommand("serverinfo");
    Cmd_AddCommand("serverinfo", HW_SV_Serverinfo_f);
    Cmd_RemoveCommand("localinfo");
    Cmd_AddCommand("localinfo", HW_SV_Localinfo_f);
    Cmd_RemoveCommand("kick");
    Cmd_AddCommand("kick", HW_SV_Kick_f);
    if (COM_DEDICATED) {
        Cmd_RemoveCommand("say");
        Cmd_AddCommand("say", HW_SV_ConSay_f);
    }

    hw_sv.inited = true;
    HW_SV_RefreshServerInfo();
}

void HW_SV_Shutdown(bool crash)
{
    (void)crash;
    if (!hw_sv.inited) {
        return;
    }
    for (int i = 0; i < HW_MAX_CLIENTS; i++) {
        if (hw_sv.clients[i].state >= HW_CS_CONNECTED) {
            HW_SV_DropClient(&hw_sv.clients[i]);
        }
        if (hw_sv.clients[i].download) {
            Z_Free(hw_sv.clients[i].download);
            hw_sv.clients[i].download = NULL;
        }
    }
    if (q1_sv.worldmodel) {
        BSP_Free(q1_sv.worldmodel);
        q1_sv.worldmodel = NULL;
    }
    if (q1_sv.edicts) {
        Z_Free(q1_sv.edicts);
        q1_sv.edicts = NULL;
    }
    Q1_PR_Shutdown();
    memset(&q1_sv, 0, sizeof(q1_sv));
    HW_NET_Shutdown();
    hw_sv.inited = false;
}
