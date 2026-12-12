/*
===========================================================================
Copyright (C) 1997-2001 Id Software, Inc.
Copyright (C) 2026 fnTech2 contributors

This file is part of fnTech2.

fnTech2 is free software; you can redistribute it and/or modify it under the
terms of the GNU General Public License as published by the Free Software
Foundation; either version 2 of the License, or (at your option) any later
version.
===========================================================================
*/

/*
 * Frozen ABI & wire-translation definitions for the October 1997 Quake II
 * Technology Test (q2test / q2-test, gamex86.dll API v1, protocol 25).
 *
 * Every offset and constant below is derived from lawful black-box
 * interoperability observation of the retail October 1997 q2test release
 * (gamex86.dll, baseq2/pak0.pak, demos/demo1.dm2, save/save0).
 */

#pragma once

#include "shared/shared.h"
#include "shared/game.h"
#include "shared/game3_shared.h"

#ifdef __cplusplus
extern "C" {
#endif

#define Q2TEST_GAME_API_VERSION     1
#define Q2TEST_PROTOCOL_VERSION     25
#define Q2TEST_MAX_EDICTS           1024
#define Q2TEST_MAX_STATS            32

/* Q2Test entity_state_t->effects bit that marks moving/dynamic entities
 * (collides with retail EF_BFG = 0x80 and must be stripped on translation). */
#define Q2TEST_EF_DYNAMIC_BIT       0x00000080u

/* Q2Test entity_state_t->renderfx bit for glowing pickups (collides with
 * retail RF_SHELL_GREEN = 0x800 and maps to retail RF_GLOW = 0x200). */
#define Q2TEST_RF_GLOW              0x00000800

/* Pre-retail Q2Test svflags (merged FL_* / SVF_* bit positions, observed on demo1..3).
 * Raw 0x0001 is FL_FLY and MUST NOT leak into retail SVF_NOCLIENT (0x0001). */
#define Q2TEST_SVF_MONSTER          0x00000020
#define Q2TEST_SVF_NOCLIENT         0x00004000
#define Q2TEST_SVF_DEADMONSTER      0x00008000

/* Q2Test protocol 25 server-to-client command opcodes */
typedef enum {
    Q2T_SVC_BAD             = 0,
    Q2T_SVC_NOP             = 1,
    Q2T_SVC_DISCONNECT      = 2,
    Q2T_SVC_RECONNECT       = 3,
    Q2T_SVC_SOUND           = 4,
    Q2T_SVC_PRINT           = 5,
    Q2T_SVC_STUFFTEXT       = 6,
    Q2T_SVC_SERVERDATA      = 7,
    Q2T_SVC_CONFIGSTRING    = 8,
    Q2T_SVC_SPAWNBASELINE   = 9,
    Q2T_SVC_TEMP_ENTITY     = 10,
    Q2T_SVC_CENTERPRINT     = 11,
    Q2T_SVC_MUZZLEFLASH     = 12,
    Q2T_SVC_DOWNLOAD        = 13,
    Q2T_SVC_PLAYERINFO      = 14,
    Q2T_SVC_PACKETENTITIES  = 16,
    Q2T_SVC_FRAME           = 18,
    Q2T_SVC_MUZZLEFLASH2    = 19,
    Q2T_SVC_INVENTORY       = 20,
    Q2T_SVC_LAYOUT          = 21,
} q2test_svc_ops_t;

/* Q2Test temp_event_t values observed from gamex86.dll & demos/demo1.dm2 */
typedef enum {
    Q2T_TE_GUNSHOT          = 2,
    Q2T_TE_BLOOD            = 12,
    Q2T_TE_BLASTER          = 14,
    Q2T_TE_SHOTGUN          = 16,
    Q2T_TE_EXPLOSION1       = 17,
    Q2T_TE_EXPLOSION2       = 18,
    Q2T_TE_ROCKET_EXPLOSION = 19,
    Q2T_TE_SPARKS           = 21,
    Q2T_TE_SPLASH           = 22,
    Q2T_TE_BULLET_SPARKS    = 26,
} q2test_temp_event_t;

/* Frozen 80-byte entity_state_t layout (20 dwords; no solid or event fields) */
typedef struct q2test_entity_state_s {
    int             number;
    int             pad0;
    vec3_t          origin;
    vec3_t          angles;
    vec3_t          old_origin;
    int             modelindex;
    int             modelindex2;
    int             modelindex3;
    int             modelindex4;
    int             frame;
    int             skinnum;
    unsigned int    effects;
    int             renderfx;
    int             sound;
} q2test_entity_state_t;

/* Frozen 168-byte player_state_t layout (no pmove_state_t; server-driven physics) */
typedef struct q2test_player_state_s {
    vec3_t          viewangles;     /* ofs   0: world view angles (degrees) */
    vec3_t          delta_angles;   /* ofs  12: spawn/teleport delta angles (degrees) */
    vec3_t          origin;         /* ofs  24: eye origin (world units) */
    vec3_t          gunoffset;      /* ofs  36: view weapon bob/kick offset */
    vec3_t          gunangles;      /* ofs  48: view weapon extra angles */
    int             gunindex;       /* ofs  60 */
    int             gunframe;       /* ofs  64 */
    int             gunskin;        /* ofs  68 */
    int             gun_recoil;     /* ofs  72: 0..4 recoil step */
    float           blend[4];       /* ofs  76: RGBA screen blend 0..1 */
    float           fov;            /* ofs  92: horizontal field of view */
    int             pm_flags;       /* ofs  96 */
    int             rdflags;        /* ofs 100: refdef flags (RDF_UNDERWATER = 1) */
    short           stats[Q2TEST_MAX_STATS]; /* ofs 104..167 */
} q2test_player_state_t;

/* Frozen 24-byte QuakeWorld-style usercmd_t layout */
typedef struct q2test_usercmd_s {
    byte            msec;
    byte            pad[3];
    vec3_t          angles;         /* float degrees */
    short           forwardmove;
    short           sidemove;
    short           upmove;
    byte            buttons;
    byte            impulse;
} q2test_usercmd_t;

typedef struct q2test_gclient_s {
    q2test_player_state_t   ps;
    int                     ping;
} q2test_gclient_t;

typedef struct q2test_edict_s q2test_edict_t;

typedef struct q2test_link_s {
    struct q2test_link_s    *prev;
    struct q2test_link_s    *next;
} q2test_link_t;

struct q2test_edict_s {
    q2test_entity_state_t   s;
    q2test_gclient_t        *client;
    qboolean                inuse;
    int                     linkcount;

    q2test_link_t           area;

    int                     num_clusters;
    int                     clusternums[MAX_ENT_CLUSTERS];
    int                     headnode;
    int                     areanum, areanum2;

    int                     svflags;
    vec3_t                  mins, maxs;
    vec3_t                  absmin, absmax, size;
    solid_t                 solid;
    int                     clipmask;
    q2test_edict_t          *owner;
};

/* Frozen 42-slot game_import_t (omits Pmove and cvar_forceset compared to retail v3) */
typedef struct q2test_game_import_s {
    void        (*bprintf)(int printlevel, const char *fmt, ...);
    void        (*dprintf)(const char *fmt, ...);
    void        (*cprintf)(q2test_edict_t *ent, int printlevel, const char *fmt, ...);
    void        (*centerprintf)(q2test_edict_t *ent, const char *fmt, ...);
    void        (*sound)(q2test_edict_t *ent, int channel, int soundindex, float volume, float attenuation, float timeofs);
    void        (*positioned_sound)(const vec3_t origin, q2test_edict_t *ent, int channel, int soundindex, float volume, float attenuation, float timeofs);

    void        (*configstring)(int num, const char *string);
    void        (*error)(const char *fmt, ...);

    int         (*modelindex)(const char *name);
    int         (*soundindex)(const char *name);
    int         (*imageindex)(const char *name);

    void        (*setmodel)(q2test_edict_t *ent, const char *name);

    game3_trace_t (*trace)(const vec3_t start, const vec3_t mins, const vec3_t maxs, const vec3_t end, q2test_edict_t *passent, int contentmask);
    int         (*pointcontents)(const vec3_t point);
    qboolean    (*inPVS)(const vec3_t p1, const vec3_t p2);
    qboolean    (*inPHS)(const vec3_t p1, const vec3_t p2);
    void        (*SetAreaPortalState)(int portalnum, qboolean open);
    qboolean    (*AreasConnected)(int area1, int area2);

    void        (*linkentity)(q2test_edict_t *ent);
    void        (*unlinkentity)(q2test_edict_t *ent);
    int         (*BoxEdicts)(const vec3_t mins, const vec3_t maxs, q2test_edict_t **list, int maxcount, int areatype);

    void        (*multicast)(const vec3_t origin, multicast_t to);
    void        (*unicast)(q2test_edict_t *ent, qboolean reliable);
    void        (*WriteChar)(int c);
    void        (*WriteByte)(int c);
    void        (*WriteShort)(int c);
    void        (*WriteLong)(int c);
    void        (*WriteFloat)(float f);
    void        (*WriteString)(const char *s);
    void        (*WritePosition)(const vec3_t pos);
    void        (*WriteDir)(const vec3_t pos);
    void        (*WriteAngle)(float f);

    void        *(*TagMalloc)(int size, int tag);
    void        (*TagFree)(void *block);
    void        (*FreeTags)(int tag);

    cvar_t      *(*cvar)(const char *var_name, const char *value, int flags);
    cvar_t      *(*cvar_set)(const char *var_name, const char *value);

    int         (*argc)(void);
    char        *(*argv)(int n);
    char        *(*args)(void);

    void        (*AddCommandString)(const char *text);
    void        (*DebugGraph)(float value, int color);
} q2test_game_import_t;

/* Frozen 20-field game_export_t (no ServerCommand, no max_edicts; exposes items/num_items) */
typedef struct q2test_game_export_s {
    int             apiversion;

    void            (*Init)(void);
    void            (*Shutdown)(void);

    /* Q2Test SpawnEntities takes ONLY (entstring, spawnpoint) — no mapname! */
    void            (*SpawnEntities)(const char *entstring, const char *spawnpoint);

    /* Q2Test WriteGame takes ONLY (filename) — no autosave parameter! */
    void            (*WriteGame)(const char *filename);
    void            (*ReadGame)(const char *filename);

    void            (*WriteLevel)(const char *filename);
    void            (*ReadLevel)(const char *filename);

    qboolean        (*ClientConnect)(q2test_edict_t *ent, char *userinfo, qboolean loadgame);
    void            (*ClientBegin)(q2test_edict_t *ent, qboolean loadgame);
    void            (*ClientUserinfoChanged)(q2test_edict_t *ent, char *userinfo);
    void            (*ClientDisconnect)(q2test_edict_t *ent);
    void            (*ClientCommand)(q2test_edict_t *ent);
    void            (*ClientThink)(q2test_edict_t *ent, q2test_usercmd_t *cmd);

    void            (*RunFrame)(void);

    void            *items;
    int             num_items;

    q2test_edict_t  *edicts;
    int             edict_size;
    int             num_edicts;
} q2test_game_export_t;

#if defined(__STDC_VERSION__) && __STDC_VERSION__ >= 201112L
_Static_assert(sizeof(q2test_entity_state_t) == 80, "q2test_entity_state_t must be 80 bytes");
_Static_assert(sizeof(q2test_player_state_t) == 168, "q2test_player_state_t must be 168 bytes");
_Static_assert(sizeof(q2test_usercmd_t) == 24, "q2test_usercmd_t must be 24 bytes");
#if UINTPTR_MAX == 0xffffffffu
_Static_assert(sizeof(q2test_edict_t) == 256, "q2test_edict_t header must be 256 bytes on 32-bit");
_Static_assert(sizeof(q2test_game_import_t) == 42 * 4, "q2test_game_import_t must have 42 pointers on 32-bit");
_Static_assert(sizeof(q2test_game_export_t) == 20 * 4, "q2test_game_export_t must have 20 fields on 32-bit");
#endif
#endif

static inline unsigned int Q2Test_TranslateEffects(unsigned int q2t_effects)
{
    /* Strip bit 0x80 (Q2Test moving/dynamic marker; collides with EF_BFG). */
    return q2t_effects & ~Q2TEST_EF_DYNAMIC_BIT;
}

static inline int Q2Test_TranslateRenderfx(int q2t_rf)
{
    int out = q2t_rf & ~Q2TEST_RF_GLOW;
    if (q2t_rf & Q2TEST_RF_GLOW)
        out |= RF_GLOW;
    return out;
}

static inline svflags_t Q2Test_TranslateSvflags(int q2t_svf)
{
    svflags_t out = 0;
    if (q2t_svf & Q2TEST_SVF_NOCLIENT)
        out |= SVF_NOCLIENT;
    if (q2t_svf & Q2TEST_SVF_DEADMONSTER)
        out |= SVF_DEADMONSTER;
    if (q2t_svf & Q2TEST_SVF_MONSTER)
        out |= SVF_MONSTER;
    return out;
}

static inline int Q2Test_TranslateTempEntity(int q2t_te)
{
    switch (q2t_te) {
    case Q2T_TE_GUNSHOT:          return TE_GUNSHOT;
    case Q2T_TE_BLOOD:            return TE_BLOOD;
    case Q2T_TE_BLASTER:          return TE_BLASTER;
    case Q2T_TE_SHOTGUN:          return TE_SHOTGUN;
    case Q2T_TE_EXPLOSION1:       return TE_EXPLOSION1;
    case Q2T_TE_EXPLOSION2:       return TE_EXPLOSION2;
    case Q2T_TE_ROCKET_EXPLOSION: return TE_ROCKET_EXPLOSION;
    case Q2T_TE_SPARKS:           return TE_SPARKS;
    case Q2T_TE_SPLASH:           return TE_SPLASH;
    case Q2T_TE_BULLET_SPARKS:    return TE_BULLET_SPARKS;
    default:                      return -1;
    }
}

#ifdef __cplusplus
}
#endif
