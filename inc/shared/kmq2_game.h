/*
===========================================================================
Copyright (C) 1997-2001 Id Software, Inc.
Copyright (C) 2001-2026 Knightmare (KMQuake2)
Copyright (C) 2008-2026 Blendo Games (Gravity Bone / Thirty Flights of Loving)
Copyright (C) 2026 fnTech2 contributors

This file is part of fnTech2.

fnTech2 is free software; you can redistribute it and/or modify it under the
terms of the GNU General Public License as published by the Free Software
Foundation; either version 2 of the License, or (at your option) any later
version.
===========================================================================
*/

/*
 * Frozen external ABI contract for KMQuake2-derived native game modules:
 *   - Gravity Bone (kmq2gamex86.dll, 47 game_import_t entries, 104-byte entity_state_t)
 *   - Thirty Flights of Loving (kmq2gamex86.dll / kmq2gamex64.{dll,so,dylib},
 *     59 game_import_t entries, 104-byte entity_state_t)
 *   - Standard KMQuake2 0.20-0.21 / Lazarus (kmq2gamex86.dll / kmq2gamex64.dll /
 *     kmq2game*.so / .dylib, 59 game_import_t entries, 100-byte entity_state_t
 *     with modelindex5..6 and float attenuation from LOOP_SOUND_ATTENUATION)
 *
 * Keep this header strictly isolated from engine-internal structs.
 */

#pragma once

#include "shared/shared.h"
#include "shared/game3_shared.h"

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    KMQ2_ABI_GRAVITYBONE = 0,
    KMQ2_ABI_TFOL        = 1,
    KMQ2_ABI_STANDARD    = 2
} kmq2_abi_mode_t;

#define KMQ2_GAME_API_VERSION       3

/* KMQuake2 expanded limits */
#define KMQ2_MAX_CLIENTS            256
#define KMQ2_MAX_EDICTS             8192
#define KMQ2_MAX_LIGHTSTYLES        256
#define KMQ2_MAX_MODELS             8192
#define KMQ2_MAX_SOUNDS             8192
#define KMQ2_MAX_IMAGES             2048
#define KMQ2_MAX_ITEMS              256
#define KMQ2_MAX_GENERAL            (KMQ2_MAX_CLIENTS * 2)
#define KMQ2_MAX_STATS              256

/* KMQuake2 configstring layout */
#define KMQ2_CS_NAME                0
#define KMQ2_CS_CDTRACK             1
#define KMQ2_CS_SKY                 2
#define KMQ2_CS_SKYAXIS             3
#define KMQ2_CS_SKYROTATE           4
#define KMQ2_CS_STATUSBAR           5
#define KMQ2_CS_AIRACCEL            29
#define KMQ2_CS_MAXCLIENTS          30
#define KMQ2_CS_MAPCHECKSUM         31
#define KMQ2_CS_MODELS              32
#define KMQ2_CS_SOUNDS              (KMQ2_CS_MODELS + KMQ2_MAX_MODELS)         /* 8224 */
#define KMQ2_CS_IMAGES              (KMQ2_CS_SOUNDS + KMQ2_MAX_SOUNDS)         /* 16416 */
#define KMQ2_CS_LIGHTS              (KMQ2_CS_IMAGES + KMQ2_MAX_IMAGES)         /* 18464 */
#define KMQ2_CS_ITEMS               (KMQ2_CS_LIGHTS + KMQ2_MAX_LIGHTSTYLES)    /* 18720 */
#define KMQ2_CS_PLAYERSKINS         (KMQ2_CS_ITEMS + KMQ2_MAX_ITEMS)           /* 18976 */
#define KMQ2_CS_GENERAL             (KMQ2_CS_PLAYERSKINS + KMQ2_MAX_CLIENTS)   /* 19232 */
#define KMQ2_CS_HUDVARIANT          (KMQ2_CS_GENERAL + KMQ2_MAX_GENERAL)       /* 19744 */
#define KMQ2_CS_PAKFILE             (KMQ2_CS_HUDVARIANT + 1)                   /* 19745 */
#define KMQ2_MAX_CONFIGSTRINGS      (KMQ2_CS_PAKFILE + 1)                      /* 19746 */

/* Blendo Games / KMQuake2 custom STAT_* indices (all fit inside fnTech2's 64 stats) */
#define KMQ2_STAT_SPEED             22
#define KMQ2_STAT_ZOOM              23
#define KMQ2_STAT_HINTTITLE         24
#define KMQ2_STAT_USEABLE           25
#define KMQ2_STAT_HUDMSG            26
#define KMQ2_STAT_WEAPBOX           27
#define KMQ2_STAT_PHOTOCOUNT        28
#define KMQ2_STAT_MAXPHOTOS         29
#define KMQ2_STAT_VL_ON             30
#define KMQ2_STAT_VL_BASE           31
#define KMQ2_STAT_VL_RANGE          32
#define KMQ2_STAT_FREEZE            33
/* Thirty Flights of Loving additions */
#define KMQ2_STAT_CAMTURN           34
#define KMQ2_STAT_ATTACHMENT1       35
#define KMQ2_STAT_CAMDIP            36
#define KMQ2_STAT_ATTACHMENT2       37
#define KMQ2_STAT_ATTACHMENT1FRAME  38
#define KMQ2_STAT_ATTACHMENT2FRAME  39
#define KMQ2_STAT_ATTACHMENT1SKIN   40
#define KMQ2_STAT_ATTACHMENT2SKIN   41
#define KMQ2_STAT_ATTACHMENT1HEIGHT 42
#define KMQ2_STAT_ATTACHMENT2HEIGHT 43
#define KMQ2_STAT_BLOOMINTENSITY    44
#define KMQ2_STAT_BLOOMALPHA        45
#define KMQ2_STAT_BLOOMDARKEN       46
#define KMQ2_STAT_GODMODE           47
#define KMQ2_STAT_MOVESLOW          48
#define KMQ2_STAT_GUNARMS           49
#define KMQ2_STAT_GUNARM_YAW        50
#define KMQ2_STAT_GUNARM_PITCH      51

/* Standard KMQuake2 0.20+ high stat indices (251..255) mapped into fnTech2 slots 56..60 */
#define KMQ2_STAT_TIMER_RANGE       251
#define KMQ2_STAT_MAXAMMO           252
#define KMQ2_STAT_MAXARMOR          253
#define KMQ2_STAT_MAXHEALTH         254
#define KMQ2_STAT_WEAPON            255
#define KMQ2_MAPPED_STAT_BASE       56
#define KMQ2_MAPPED_STAT_COUNT      5

/* KMQuake2 / Blendo temp entity IDs */
#define KMQ2_TE_REDBLASTER          56
#define KMQ2_TE_SHOCKSPLASH         57
/* Standard KMQuake2 0.20-0.21 IDs (collide with Blendo's 58..59; dispatch by ABI mode) */
#define KMQ2_STD_TE_BLASTER_COLORED 58
#define KMQ2_STD_TE_RAILTRAIL_COLORED 59
/* Blendo Games IDs */
#define KMQ2_TE_STAIN               58
#define KMQ2_TE_SMOKEPUFF           59
#define KMQ2_TE_LIGHTNINGFLARE      60
#define KMQ2_TE_LIGHTNINGSIZEDSCORCH 61
#define KMQ2_TE_FOOTPRINT           62
#define KMQ2_TE_FLAMEBURST          63
#define KMQ2_TE_LASER_SPARKS_MAX    64
#define KMQ2_TE_POWER_SPLASH        65
#define KMQ2_TE_LIGHTNING_BEAM      66
#define KMQ2_TE_WEATHERFX           69
#define KMQ2_TE_FREONHIT            70
#define KMQ2_TE_CIGSMOKE            71
#define KMQ2_TE_CIGBIGSMOKE         72
#define KMQ2_TE_BURPGAS             73
#define KMQ2_TE_WINEGLASSBREAK      74
#define KMQ2_TE_BLOODCOUGH          75
#define KMQ2_TE_LOBBYGLASS          76
#define KMQ2_TE_SHRED               77
#define KMQ2_TE_BLASTER_COLORED     78
#define KMQ2_TE_RAILTRAIL_COLORED   79

/* Internal tunnel IDs carried inside TE_SPLASH count with KMQ2_TE_SPLASH_MAGIC */
#define KMQ2_TE_TUNNEL_STAIN        80

/* Magic TE_SPLASH color bytes used internally by kmq2_proxy to tunnel KMQuake2/Blendo
 * custom temp entities cleanly through unmodified q2proto. */
#define KMQ2_TE_SPLASH_MAGIC        0xF0
#define KMQ2_TE_SPLASH_MAGIC_RGB    0xF1
#define KMQ2_TE_SPLASH_MAGIC_RAIL_RGB 0xF2

/* KMQuake2 svc_fog & optional svc_sky opcodes (game DLL wire values) */
#define KMQ2_SVC_FOG                21
#define KMQ2_SVC_SKY                22

/* KMQuake2 button / renderfx / refdef / event constants */
#define KMQ2_BUTTON_ATTACK          1
#define KMQ2_BUTTON_USE             2
#define KMQ2_BUTTON_ATTACK2         4
#define KMQ2_BUTTON_ANY             128

#define KMQ2_RF_TRANS_ADDITIVE      8192
#define KMQ2_RF_MIRRORMODEL         16384
#define KMQ2_RF_NOSHADOW            0x00080000
#define KMQ2_RF_ENVMAP              0x00100000

#define KMQ2_RDF_BLOOM              16      /* GB */
#define KMQ2_RDF_CAMERAEFFECT       16      /* TFoL */
#define KMQ2_RDF_LETTERBOX          32      /* TFoL */

#define KMQ2_EV_LOUDSTEP            8
#define KMQ2_EV_SLOSH               9
#define KMQ2_EV_WADE                10
#define KMQ2_EV_WADE_MUD            11
#define KMQ2_EV_CLIMB_LADDER        12
#define KMQ2_EV_PLAYER_TELEPORT2    13

#define KMQ2_SVF_ENGINE_MASK        (SVF_NOCLIENT | SVF_DEADMONSTER | SVF_MONSTER)
#define KMQ2_SVF_DAMAGEABLE         0x00000008
#define KMQ2_SVF_TRIGGER_CAMOWNER   0x00000010
#define KMQ2_SVF_MUD                0x00000020
#define KMQ2_SVF_GIB                0x00000040

#define KMQ2_MZ_BLUEBLASTER         40
#define KMQ2_MZ_GREENHYPERBLASTER   41
#define KMQ2_MZ_REDBLASTER          42
#define KMQ2_MZ_REDHYPERBLASTER     43

#define KMQ2_MAX_ENT_CLUSTERS       16
#define KMQ2_MAXTOUCH               32

/* KMQuake2 filesystem handle & enums for TFoL game_import_t extensions */
typedef int kmq2_fileHandle_t;

typedef enum {
    KMQ2_FS_READ = 0,
    KMQ2_FS_WRITE = 1,
    KMQ2_FS_APPEND = 2
} kmq2_fsMode_t;

typedef enum {
    KMQ2_FS_SEEK_CUR = 0,
    KMQ2_FS_SEEK_SET = 1,
    KMQ2_FS_SEEK_END = 2
} kmq2_fsOrigin_t;

/* Frozen KMQuake2 cvar_t (differs from fnTech2 cvar_t: default_string sits
 * immediately after next, followed by TFoL's integer & description tail). */
typedef struct kmq2_cvar_s {
    char                *name;
    char                *string;
    char                *latched_string;
    int                 flags;
    qboolean            modified;
    float               value;
    struct kmq2_cvar_s  *next;
    char                *default_string;
    int                 integer;
    char                *description;
} kmq2_cvar_t;

/* Frozen KMQuake2 link_t */
typedef struct kmq2_link_s {
    struct kmq2_link_s  *prev, *next;
} kmq2_link_t;

/* Frozen KMQuake2 pmove_state_t (LARGE_MAP_SIZE -> int origin[3], 32 bytes) */
typedef struct {
    int         pm_type;
    int         origin[3];          /* 20.3 fixed point */
    short       velocity[3];        /* 12.3 fixed point */
    byte        pm_flags;
    byte        pm_time;
    short       gravity;
    short       delta_angles[3];
} kmq2_pmove_state_t;

/* Frozen KMQuake2 usercmd_t (16 bytes) */
typedef struct {
    byte        msec;
    byte        buttons;
    short       angles[3];
    short       forwardmove, sidemove, upmove;
    byte        impulse;
    byte        lightlevel;
} kmq2_usercmd_t;

struct kmq2_edict_s;

/* Frozen KMQuake2 trace_t */
typedef struct {
    qboolean            allsolid;
    qboolean            startsolid;
    float               fraction;
    vec3_t              endpos;
    cplane_t            plane;
    csurface_v3_t       *surface;
    int                 contents;
    struct kmq2_edict_s *ent;
} kmq2_trace_t;

/* Frozen KMQuake2 pmove_t */
typedef struct {
    kmq2_pmove_state_t  s;
    kmq2_usercmd_t      cmd;
    qboolean            snapinitial;
    int                 numtouch;
    struct kmq2_edict_s *touchents[KMQ2_MAXTOUCH];
    vec3_t              viewangles;
    float               viewheight;
    vec3_t              mins, maxs;
    struct kmq2_edict_s *groundentity;
    int                 watertype;
    int                 waterlevel;
    kmq2_trace_t        (* q_gameabi trace)(vec3_t start, vec3_t mins, vec3_t maxs, vec3_t end);
    int                 (*pointcontents)(vec3_t point);
} kmq2_pmove_t;

/* Frozen Blendo KMQuake2 entity_state_t (modelindex5..8, NO attenuation, 104 bytes) */
typedef struct {
    int             number;
    vec3_t          origin;
    vec3_t          angles;
    vec3_t          old_origin;
    int             modelindex;
    int             modelindex2, modelindex3, modelindex4;
    int             modelindex5, modelindex6, modelindex7, modelindex8;
    int             frame;
    int             skinnum;
    float           alpha;
    unsigned int    effects;
    int             renderfx;
    int             solid;
    int             sound;
    int             event;
} kmq2_entity_state_t;

/* Frozen standard KMQuake2 0.20-0.21 / Lazarus entity_state_t
 * (NEW_ENTITY_STATE_MEMBERS + LOOP_SOUND_ATTENUATION: modelindex5..6 + float attenuation, 100 bytes) */
typedef struct {
    int             number;
    vec3_t          origin;
    vec3_t          angles;
    vec3_t          old_origin;
    int             modelindex;
    int             modelindex2, modelindex3, modelindex4;
    int             modelindex5, modelindex6;
    int             frame;
    int             skinnum;
    float           alpha;
    unsigned int    effects;
    int             renderfx;
    int             solid;
    int             sound;
    float           attenuation;
    int             event;
} kmq2_std_entity_state_t;

/* Frozen KMQuake2 player_state_t (NEW_PLAYER_STATE_MEMBERS + stats[256], 672 bytes) */
typedef struct {
    kmq2_pmove_state_t  pmove;
    vec3_t              viewangles;
    vec3_t              viewoffset;
    vec3_t              kick_angles;
    vec3_t              gunangles;
    vec3_t              gunoffset;
    int                 gunindex;
    int                 gunframe;
    int                 gunskin;
    int                 gunindex2;
    int                 gunframe2;
    int                 gunskin2;
    int                 maxspeed;
    int                 duckspeed;
    int                 waterspeed;
    int                 accel;
    int                 stopspeed;
    float               blend[4];
    float               fov;
    int                 rdflags;
    short               stats[KMQ2_MAX_STATS];
} kmq2_player_state_t;

/* Frozen KMQuake2 gclient_t shared prefix */
typedef struct kmq2_gclient_s {
    kmq2_player_state_t ps;
    int                 ping;
} kmq2_gclient_t;

/* Frozen Blendo KMQuake2 edict_t shared prefix */
typedef struct kmq2_edict_s {
    kmq2_entity_state_t s;
    kmq2_gclient_t      *client;
    qboolean            inuse;
    int                 linkcount;
    kmq2_link_t         area;
    int                 num_clusters;
    int                 clusternums[KMQ2_MAX_ENT_CLUSTERS];
    int                 headnode;
    int                 areanum, areanum2;
    int                 svflags;
    vec3_t              mins, maxs;
    vec3_t              absmin, absmax, size;
    int                 solid;
    int                 clipmask;
    struct kmq2_edict_s *owner;
} kmq2_edict_t;

/* Frozen standard KMQuake2 0.20-0.21 / Lazarus edict_t shared prefix
 * (natural C alignment places client at offset 100 on x86 and 104 on x64). */
typedef struct kmq2_std_edict_s {
    kmq2_std_entity_state_t s;
    kmq2_gclient_t          *client;
    qboolean                inuse;
    int                     linkcount;
    kmq2_link_t             area;
    int                     num_clusters;
    int                     clusternums[KMQ2_MAX_ENT_CLUSTERS];
    int                     headnode;
    int                     areanum, areanum2;
    int                     svflags;
    vec3_t                  mins, maxs;
    vec3_t                  absmin, absmax, size;
    int                     solid;
    int                     clipmask;
    struct kmq2_std_edict_s *owner;
} kmq2_std_edict_t;

/*
 * Frozen KMQuake2 game_import_t (59 function pointers).
 * Gravity Bone copies the first 47 pointers; Thirty Flights of Loving copies
 * all 59 pointers. TagMalloc uses size_t (32-bit identical to int on x86,
 * exact 64-bit size_t on x64 for TFoL).
 */
typedef struct {
    /* 1..44: Standard Quake II v3 imports */
    void    (*bprintf)(int printlevel, const char *fmt, ...);
    void    (*dprintf)(const char *fmt, ...);
    void    (*cprintf)(kmq2_edict_t *ent, int printlevel, const char *fmt, ...);
    void    (*centerprintf)(kmq2_edict_t *ent, const char *fmt, ...);
    void    (*sound)(kmq2_edict_t *ent, int channel, int soundindex, float volume, float attenuation, float timeofs);
    void    (*positioned_sound)(const vec3_t origin, kmq2_edict_t *ent, int channel, int soundindex, float volume, float attenuation, float timeofs);
    void    (*configstring)(int num, const char *string);
    void    (*error)(const char *fmt, ...);
    int     (*modelindex)(const char *name);
    int     (*soundindex)(const char *name);
    int     (*imageindex)(const char *name);
    void    (*setmodel)(kmq2_edict_t *ent, const char *name);
    kmq2_trace_t (* q_gameabi trace)(const vec3_t start, const vec3_t mins, const vec3_t maxs, const vec3_t end, kmq2_edict_t *passent, int contentmask);
    int     (*pointcontents)(const vec3_t point);
    qboolean (*inPVS)(const vec3_t p1, const vec3_t p2);
    qboolean (*inPHS)(const vec3_t p1, const vec3_t p2);
    void    (*SetAreaPortalState)(int portalnum, qboolean open);
    qboolean (*AreasConnected)(int area1, int area2);
    void    (*linkentity)(kmq2_edict_t *ent);
    void    (*unlinkentity)(kmq2_edict_t *ent);
    int     (*BoxEdicts)(const vec3_t mins, const vec3_t maxs, kmq2_edict_t **list, int maxcount, int areatype);
    void    (*Pmove)(kmq2_pmove_t *pmove);
    void    (*multicast)(const vec3_t origin, multicast_t to);
    void    (*unicast)(kmq2_edict_t *ent, qboolean reliable);
    void    (*WriteChar)(int c);
    void    (*WriteByte)(int c);
    void    (*WriteShort)(int c);
    void    (*WriteLong)(int c);
    void    (*WriteFloat)(float f);
    void    (*WriteString)(const char *s);
    void    (*WritePosition)(const vec3_t pos);
    void    (*WriteDir)(const vec3_t pos);
    void    (*WriteAngle)(float f);
    void    *(*TagMalloc)(size_t size, int tag);
    void    (*TagFree)(void *block);
    void    (*FreeTags)(int tag);
    kmq2_cvar_t *(*cvar)(const char *var_name, const char *value, int flags);
    kmq2_cvar_t *(*cvar_set)(const char *var_name, const char *value);
    kmq2_cvar_t *(*cvar_forceset)(const char *var_name, const char *value);
    int     (*argc)(void);
    char    *(*argv)(int n);
    char    *(*args)(void);
    void    (*AddCommandString)(const char *text);
    void    (*DebugGraph)(float value, int color);

    /* 45..47: KMQuake2 Gravity Bone & TFoL extensions */
    char    **(*ListPak)(const char *find, int *num);
    int     (*LoadFile)(const char *name, void **buf);
    void    (*FreeFile)(void *buf);

    /* 48..59: KMQuake2 0.20 / TFoL filesystem extensions */
    void    (*FreeFileList)(char **list, int n);
    int     (*OpenFile)(const char *name, kmq2_fileHandle_t *f, kmq2_fsMode_t mode);
    int     (*OpenCompressedFile)(const char *zipName, const char *fileName, kmq2_fileHandle_t *f, kmq2_fsMode_t mode);
    void    (*CloseFile)(kmq2_fileHandle_t f);
    int     (*FRead)(void *buffer, int size, kmq2_fileHandle_t f);
    int     (*FWrite)(const void *buffer, int size, kmq2_fileHandle_t f);
    char    *(*GameDir)(void);
    char    *(*SaveGameDir)(void);
    void    (*CreatePath)(const char *path);
    char    **(*GetFileList)(const char *path, const char *extension, int *num);
    void    (*FSeek)(kmq2_fileHandle_t f, int offset, kmq2_fsOrigin_t origin);
    int     (*FTell)(kmq2_fileHandle_t f);
} kmq2_game_import_t;

/* Frozen KMQuake2 game_export_t (20 fields) */
typedef struct {
    int             apiversion;
    void            (*Init)(void);
    void            (*Shutdown)(void);
    void            (*SpawnEntities)(const char *mapname, const char *entstring, const char *spawnpoint);
    void            (*WriteGame)(const char *filename, qboolean autosave);
    void            (*ReadGame)(const char *filename);
    void            (*WriteLevel)(const char *filename);
    void            (*ReadLevel)(const char *filename);
    qboolean        (*ClientConnect)(kmq2_edict_t *ent, char *userinfo);
    void            (*ClientBegin)(kmq2_edict_t *ent);
    void            (*ClientUserinfoChanged)(kmq2_edict_t *ent, char *userinfo);
    void            (*ClientDisconnect)(kmq2_edict_t *ent);
    void            (*ClientCommand)(kmq2_edict_t *ent);
    void            (*ClientThink)(kmq2_edict_t *ent, kmq2_usercmd_t *cmd);
    void            (*RunFrame)(void);
    void            (*ServerCommand)(void);
    kmq2_edict_t    *edicts;
    int             edict_size;
    int             num_edicts;
    int             max_edicts;
} kmq2_game_export_t;

#ifndef __cplusplus
_Static_assert(sizeof(kmq2_pmove_state_t) == 32, "kmq2_pmove_state_t must be 32 bytes (LARGE_MAP_SIZE)");
_Static_assert(sizeof(kmq2_usercmd_t) == 16, "kmq2_usercmd_t must be 16 bytes");
_Static_assert(sizeof(kmq2_entity_state_t) == 104, "kmq2_entity_state_t must be 104 bytes (no attenuation)");
_Static_assert(sizeof(kmq2_std_entity_state_t) == 100, "kmq2_std_entity_state_t must be 100 bytes (modelindex5..6 + attenuation)");
_Static_assert(sizeof(kmq2_player_state_t) == 672, "kmq2_player_state_t must be 672 bytes");
_Static_assert(offsetof(kmq2_entity_state_t, alpha) == 80, "kmq2_entity_state_t.alpha offset mismatch");
_Static_assert(offsetof(kmq2_entity_state_t, effects) == 84, "kmq2_entity_state_t.effects offset mismatch");
_Static_assert(offsetof(kmq2_std_entity_state_t, alpha) == 72, "kmq2_std_entity_state_t.alpha offset mismatch");
_Static_assert(offsetof(kmq2_std_entity_state_t, effects) == 76, "kmq2_std_entity_state_t.effects offset mismatch");
_Static_assert(offsetof(kmq2_std_entity_state_t, sound) == 88, "kmq2_std_entity_state_t.sound offset mismatch");
_Static_assert(offsetof(kmq2_std_entity_state_t, attenuation) == 92, "kmq2_std_entity_state_t.attenuation offset mismatch");
_Static_assert(offsetof(kmq2_std_entity_state_t, event) == 96, "kmq2_std_entity_state_t.event offset mismatch");
_Static_assert(offsetof(kmq2_std_edict_t, client) == (sizeof(void *) == 8 ? 104 : 100), "kmq2_std_edict_t.client alignment mismatch");
_Static_assert(offsetof(kmq2_player_state_t, gunskin) == 100, "kmq2_player_state_t.gunskin offset mismatch");
_Static_assert(offsetof(kmq2_player_state_t, stats) == 160, "kmq2_player_state_t.stats offset mismatch");
_Static_assert(sizeof(kmq2_game_import_t) == 59 * sizeof(void *), "kmq2_game_import_t must have 59 pointers");
#endif

#ifdef __cplusplus
}
#endif
