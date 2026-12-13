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

#pragma once

#include "q1/q1_defs.h"
#include "q1/q1_bsp.h"
#include "q1/q1_net.h"
#include "q1/q1_progs.h"
#include "q1/q1_world.h"
#include "common/sizebuf.h"
#include "common/cvar.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    Q1_SS_LOADING = 0,
    Q1_SS_ACTIVE  = 1,
} q1_server_state_t;

typedef struct {
    sizebuf_t       msg;
    byte            data[Q1_SIGNON_CHUNK_SIZE];
} q1_signon_chunk_t;

typedef struct q1_client_s {
    bool            active;
    bool            spawned;
    bool            dropasap;
    bool            sendsignon;
    bool            sending_signon;
    int             signon_chunk;

    double          last_message;
    q1_qsocket_t    *netconnection;

    q1_usercmd_t    cmd;
    vec3_t          wishdir;

    sizebuf_t       message;
    byte            msgbuf[Q1_MAX_MSGLEN];
    q1_edict_t      *edict;
    char            name[Q1_MAX_SCOREBOARDNAME];
    int             colors;

    float           ping_times[16];
    int             num_pings;

    float           spawn_parms[Q1_NUM_SPAWN_PARMS];
    int             old_frags;
    int             last_custom_stats[Q1_MAX_CL_STATS];
    bool            custom_stats_init;
    int             last_ent_cursor;

    /* Hexen II per-client class & delta inventory tracking */
    int             h2_playerclass;
    int             h2_last_inv[48];
    char            h2_last_puzzles[8][32];
    bool            h2_inv_init;
} q1_client_t;

#define Q1_MAX_PENDING_SOUNDS   128

typedef struct {
    int             ent;
    int             channel;
    int             sound_num;
    int             volume;
    float           attenuation;
    vec3_t          origin;
    int             cluster;
} q1_pending_sound_t;

typedef struct {
    uint8_t         type;       /* 0 = unused, 1 = string, 2 = float, 8 = int */
    int             field_ofs;  /* entity field offset in 32-bit words */
} q1_custom_stat_t;

typedef struct {
    bool                active;
    bool                paused;
    bool                loadgame;
    double              time;

    int                 lastcheck;
    double              lastchecktime;

    char                name[64];
    char                modelname[64];
    bsp_t               *worldmodel;
    bsp_t               *models[Q1_MAX_MODELS];
    char                model_precache[Q1_MAX_MODELS][MAX_QPATH];
    char                sound_precache[Q1_MAX_SOUNDS][MAX_QPATH];
    char                lightstyles[Q1_MAX_LIGHTSTYLES][64];

    int                 num_edicts;
    int                 max_edicts;
    byte                *edicts;            // max_edicts * q1_pr.edict_size

    q1_server_state_t   state;
    int                 protocol;
    uint32_t            protocol_flags;

    sizebuf_t           datagram;
    byte                datagram_buf[Q1_MAX_DATAGRAM];
    q1_pending_sound_t  pending_sounds[Q1_MAX_PENDING_SOUNDS];
    int                 num_pending_sounds;
    sizebuf_t           reliable_datagram;
    byte                reliable_datagram_buf[Q1_MAX_DATAGRAM];
    q1_signon_chunk_t   **signon_chunks;
    int                 num_signon_chunks;
    int                 max_signon_chunks;

    q1_custom_stat_t    custom_stats[Q1_MAX_CL_STATS];

    /* Hexen II server hub & soundtrack state */
    char                h2_startspot[64];
    char                h2_midi_name[64];
    int                 h2_cd_track;
} q1_server_t;

typedef struct {
    int             maxclients;
    int             maxclientslimit;
    q1_client_t     *clients;
    int             serverflags;
    bool            changelevel_issued;
} q1_server_static_t;

extern q1_server_t          q1_sv;
extern q1_server_static_t   q1_svs;
extern q1_client_t          *q1_host_client;
extern q1_edict_t           *q1_sv_player;
extern double               q1_host_frametime;

/* Q1 gameplay cvars */
extern cvar_t *q1_skill;
extern cvar_t *q1_coop;
extern cvar_t *q1_deathmatch;
extern cvar_t *q1_teamplay;
extern cvar_t *q1_fraglimit;
extern cvar_t *q1_timelimit;
extern cvar_t *q1_samelevel;
extern cvar_t *q1_noexit;
extern cvar_t *q1_nomonsters;
extern cvar_t *q1_registered;
extern cvar_t *q1_temp1;
extern cvar_t *q1_saved1;
extern cvar_t *q1_saved2;
extern cvar_t *q1_saved3;
extern cvar_t *q1_saved4;
extern cvar_t *q1_savedgamecfg;
extern cvar_t *q1_scratch1;
extern cvar_t *q1_scratch2;
extern cvar_t *q1_scratch3;
extern cvar_t *q1_scratch4;
extern cvar_t *q1_sv_gravity;
extern cvar_t *q1_sv_friction;
extern cvar_t *q1_sv_edgefriction;
extern cvar_t *q1_sv_stopspeed;
extern cvar_t *q1_sv_maxspeed;
extern cvar_t *q1_sv_maxvelocity;
extern cvar_t *q1_sv_accelerate;
extern cvar_t *q1_sv_idealpitchscale;
extern cvar_t *q1_sv_aim;
extern cvar_t *q1_sv_nostep;
extern cvar_t *q1_sv_protocol;
extern cvar_t *q1_sv_ticrate;
extern cvar_t *q1_max_edicts;
extern cvar_t *q1_hostname;
extern cvar_t *q1_pausable;
extern cvar_t *q1_hipnotic;
extern cvar_t *q1_rogue;

/* Protocol auto-promotion & chunked signon helpers */
int        Q1_SV_ChooseProtocol(const bsp_t *world, int requested_proto, int entity_blocks,
                                bool has_alpha_field, bool has_scale_field, uint32_t *out_flags);
sizebuf_t *Q1_SV_SignonWriteBuf(size_t needed_bytes);
void       Q1_SV_ResetSignon(void);

/* Server lifecycle */
void Q1_SV_Init(void);
void Q1_SV_Shutdown(bool crash);
unsigned Q1_SV_Frame(unsigned msec);
bool Q1_SV_SpawnServer(const char *mapname);
void Q1_SV_SaveSpawnparms(void);
void Q1_SV_DropClient(bool crash);
void Q1_SV_ClearDatagram(void);

/* Messaging helpers */
int  Q1_SV_ModelIndex(const char *name);
int  Q1_SV_SoundIndex(const char *name);
void Q1_SV_StartSound(q1_edict_t *entity, int channel, const char *sample,
                      int volume, float attenuation);
void Q1_SV_StartParticle(const vec3_t org, const vec3_t dir, int color, int count);
void Q1_SV_BroadcastPrintf(const char *fmt, ...) q_printf(1, 2);
void Q1_SV_ClientPrintf(const char *fmt, ...) q_printf(1, 2);
void Q1_SV_SendClientMessages(void);
void Q1_SV_CheckForNewClients(void);
void Q1_SV_RunClients(void);
void Q1_SV_SetIdealPitch(void);

/* Physics & monster navigation */
void Q1_SV_Physics(void);
bool Q1_SV_CheckBottom(q1_edict_t *ent);
bool Q1_SV_movestep(q1_edict_t *ent, const vec3_t move, bool relink);
void Q1_SV_MoveToGoal(void);
bool Q1_SV_WalkMove(q1_edict_t *ent, float yaw, float dist);
void Q1_SV_ClientThink(void);
void Q1_SV_UserFriction(void);
void Q1_SV_DropToFloor(q1_edict_t *ent);

/* Retail savegame (.sav) codec */
bool Q1_SV_SaveGame(const char *name);
bool Q1_SV_LoadGame(const char *name);
bool Q1_SV_Quicksave(void);
bool Q1_SV_Quickload(int index);
bool Q1_SV_DeleteSave(const char *name);
bool Q1_SV_ReadSaveComment(const char *name, char out_comment[40]);

/* Mission pack helpers */
bool Q1_IsHipnotic(void);
bool Q1_IsRogue(void);

/* Client command execution & BSP lookup helpers */
void Q1_SV_ExecuteClientStringCmdDefault(const char *s);
const bsp_t *Q1_SV_GetEntityBspModel(const q1_edict_t *ent, int *out_submodel);

/* Live Q1 mod switching & map metadata helpers (Q1-05) */
void Q1_SV_PrepareGameSwitch(void);
void Q1_SV_FinishGameSwitch(const char *mod_name);
bool Q1_BSP_ReadTitleFromVFS(const char *map_bare, char *out_title, size_t out_sz);

/* Client command forwarding hook (called from Q1 client when connected to remote server) */
void Q1_Cmd_ForwardToServer(void);

#ifdef __cplusplus
}
#endif
