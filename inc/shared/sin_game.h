/*
===========================================================================
Copyright (C) 2026 fnTech2 contributors

This file is part of fnTech2.

fnTech2 is free software; you can redistribute it and/or modify it under the
terms of the GNU General Public License as published by the Free Software
Foundation; either version 2 of the License, or (at your option) any later
version.
===========================================================================
*/

#pragma once

/*
 * Clean-room binary ABI definitions for Ritual Entertainment's SiN (1998)
 * v1.10/1.11 (GAME_API_VERSION 13) and Nightdive SiN Gold (GAME_API_VERSION 14)
 * native game modules (exporting GetGameApi).
 *
 * All layouts are frozen strictly at the module boundary and marshaled into
 * fnTech2's engine-internal structures inside src/server/sin_proxy/.
 */

#include "shared/shared.h"

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define SIN_GAME_API_VERSION_110    13
#define SIN_GAME_API_VERSION_GOLD   14

#define SIN_FRAMETIME               0.1f

#define SIN_MAX_QPATH               64
#define SIN_MAX_OSPATH              128
#define SIN_MAX_CLIENTS             256
#define SIN_MAX_EDICTS              1024
#define SIN_MAX_LIGHTSTYLES         256
#define SIN_MAX_MODELS              640
#define SIN_MAX_SOUNDS              512
#define SIN_MAX_CONSOLES            32
#define SIN_MAX_SURFACES            1024
#define SIN_MAX_IMAGES              256
#define SIN_MAX_ITEMS               256
#define SIN_MAX_STATS               32
#define SIN_MAX_MODEL_GROUPS        24
#define SIN_MAX_ENT_CLUSTERS        16
#define SIN_MAX_TOUCH               32
#define SIN_MAX_LAYOUT_LENGTH       1024
#define SIN_MAX_CONSOLE_NAME        32
#define SIN_MAX_BUFFER_LENGTH       1024
#define SIN_MAX_STATUSBARS          32
#define SIN_MAXCMDLINE              256
#define SIN_MDL_CMD_MAX_CMDS        128
#define SIN_MDL_CMD_MAX_ARGS        32

/* Configstring layout */
#define SIN_CS_NAME                 0
#define SIN_CS_CDTRACK              1
#define SIN_CS_SKY                  2
#define SIN_CS_SKYAXIS              3
#define SIN_CS_SKYROTATE            4
#define SIN_CS_MAXCLIENTS           5
#define SIN_CS_STATUSBAR            6
#define SIN_CS_MAPCHECKSUM          31
#define SIN_CS_MODELS               32
#define SIN_CS_SOUNDS               (SIN_CS_MODELS + SIN_MAX_MODELS)
#define SIN_CS_IMAGES               (SIN_CS_SOUNDS + SIN_MAX_SOUNDS)
#define SIN_CS_LIGHTS               (SIN_CS_IMAGES + SIN_MAX_IMAGES)
#define SIN_CS_ITEMS                (SIN_CS_LIGHTS + SIN_MAX_LIGHTSTYLES)
#define SIN_CS_PLAYERSKINS          (SIN_CS_ITEMS + SIN_MAX_ITEMS)
#define SIN_CS_SOUNDTRACK           (SIN_CS_PLAYERSKINS + SIN_MAX_CLIENTS)
#define SIN_CS_CHECKPOINTS          (SIN_CS_SOUNDTRACK + 1)
#define SIN_CS_BIKESKINS            (SIN_CS_CHECKPOINTS + 1)
#define SIN_MAX_CONFIGSTRINGS       (SIN_CS_BIKESKINS + SIN_MAX_CLIENTS)

/* SiN player_state_t->stats indices */
#define SIN_STAT_HEALTH             0
#define SIN_STAT_WEAPONLIST         1
#define SIN_STAT_AMMO               2
#define SIN_STAT_SELECTED_ICON      3
#define SIN_STAT_SELECTED_AMOUNT    4
#define SIN_STAT_PREVIOUS_ICON      5
#define SIN_STAT_NEXT_ICON          6
#define SIN_STAT_PICKUP_ICON        7
#define SIN_STAT_PICKUP_STRING      8
#define SIN_STAT_LAYOUTS            9
#define SIN_STAT_FRAGS              10
#define SIN_STAT_FLASHES            11
#define SIN_STAT_AMMO_BULLET357     12
#define SIN_STAT_AMMO_SHOTGUN       13
#define SIN_STAT_AMMO_BULLET10MM    14
#define SIN_STAT_AMMO_BULLET50MM    15
#define SIN_STAT_AMMO_BULLETPULSE   16
#define SIN_STAT_AMMO_BULLETSNIPER  17
#define SIN_STAT_AMMO_ROCKETS       18
#define SIN_STAT_AMMO_SPIDERMINES   19
#define SIN_STAT_ARMOR_HEAD         20
#define SIN_STAT_ARMOR_BODY         21
#define SIN_STAT_ARMOR_LEGS         22
#define SIN_STAT_ARMOR              23
#define SIN_STAT_SELECTED_MODELIDX  24
#define SIN_STAT_CURRENT_WEAPON     25
#define SIN_STAT_CROSSHAIR          26
#define SIN_STAT_CLIPAMMO           27
#define SIN_STAT_POWERUPTIMER       28
#define SIN_STAT_POWERUPTYPE        29
#define SIN_STAT_SELECTED_NAME      30
#define SIN_STAT_EXITSIGN           31

/* SiN SVF flags */
#define SIN_SVF_NOCLIENT            0x00000001
#define SIN_SVF_DEADMONSTER         0x00000002
#define SIN_SVF_MONSTER             0x00000004
#define SIN_SVF_SHOOTABLE           0x00000008
#define SIN_SVF_USEBBOX             0x00000010
#define SIN_SVF_ONLYPARENT          0x00000020
#define SIN_SVF_HIDEOWNER           0x00000040
#define SIN_SVF_MONSTERCLIP         0x00000080
#define SIN_SVF_PLAYERCLIP          0x00000100
#define SIN_SVF_NOTOWNER            0x00000200

/* SiN contents bits differing from Q2 names */
#define SIN_CONTENTS_FENCE          0x00000004
#define SIN_CONTENTS_LIGHTVOLUME    0x00000010
#define SIN_CONTENTS_DUMMYFENCE     0x00001000
#define SIN_CONTENTS_SHOOTABLE      0x40000000

/* SiN entity effects */
#define SIN_EF_ROTATE               (1 << 0)
#define SIN_EF_ROCKET               (1 << 1)
#define SIN_EF_GIB                  (1 << 2)
#define SIN_EF_PULSE                (1 << 3)
#define SIN_EF_SMOOTHANGLES         (1 << 4)
#define SIN_EF_EVERYFRAME           (1 << 5)
#define SIN_EF_CROUCH               (1 << 6)
#define SIN_EF_BEAMEFFECT           (1 << 11)
#define SIN_EF_AUTO_ANIMATE         (1 << 12)
#define SIN_EF_NOFOOTSTEPS          (1 << 13)
#define SIN_EF_WARM                 (1 << 14)
#define SIN_EF_HOVER                (1 << 16)
#define SIN_EF_HOVERTHRUST          (1 << 17)
#define SIN_EF_HOVERTURBO           (1 << 18)
#define SIN_EF_VIEWMODEL            (1 << 19)
#define SIN_EF_ANIMEROCKET          (1 << 20)
#define SIN_EF_FLAMES               (1 << 21)
#define SIN_EF_DEATHFLAMES          (1 << 22)
#define SIN_EF_PLASMATRAIL1         (1 << 23)
#define SIN_EF_PLASMATRAIL2         (1 << 24)
#define SIN_EF_NUKETRAIL            (1 << 25)

/* SiN entity renderfx */
#define SIN_RF_MINLIGHT             (1 << 0)
#define SIN_RF_VIEWERMODEL          (1 << 1)
#define SIN_RF_WEAPONMODEL          (1 << 2)
#define SIN_RF_FULLBRIGHT           (1 << 3)
#define SIN_RF_ENVMAPPED            (1 << 4)
#define SIN_RF_TRANSLUCENT          (1 << 5)
#define SIN_RF_FRAMELERP            (1 << 6)
#define SIN_RF_BEAM                 (1 << 7)
#define SIN_RF_CUSTOMSKIN           (1 << 8)
#define SIN_RF_GLOW                 (1 << 9)
#define SIN_RF_DONTDRAW             (1 << 10)
#define SIN_RF_LENSFLARE            (1 << 11)
#define SIN_RF_DLIGHT               (1 << 12)
#define SIN_RF_DETAIL               (1 << 13)
#define SIN_RF_LIGHTOFFSET          (1 << 14)
#define SIN_RF_XFLIP                (1 << 15)

/* SiN server-to-client message ops written by game DLL */
enum sin_svc_ops_e {
    SIN_SVC_BAD = 0,
    SIN_SVC_MUZZLEFLASH = 1,
    SIN_SVC_MUZZLEFLASH2 = 2,
    SIN_SVC_TEMP_ENTITY = 3,
    SIN_SVC_LAYOUT = 4,
    SIN_SVC_INVENTORY = 5,
    SIN_SVC_CONSOLE_COMMAND = 6
};

/* SiN temp entity event IDs */
enum sin_temp_event_e {
    SIN_TE_GUNSHOT = 0,
    SIN_TE_PARTICLES,
    SIN_TE_RANDOM_PARTICLES,
    SIN_TE_TESSELATE,
    SIN_TE_LASER,
    SIN_TE_BURNWALL,
    SIN_TE_TEMPMODEL,
    SIN_TE_STRIKE,
    SIN_TE_DLIGHT,
    SIN_TE_ROCKET_EXPLOSION,
    SIN_TE_BEAM,
    SIN_TE_DAMAGE_WALL,
    SIN_TE_TELEPORT_EFFECT,
    SIN_TE_BULLET_SPRAY,
    SIN_TE_SCALED_EXPLOSION,
    SIN_TE_PULSE_EXPLOSION,
    SIN_TE_FLAMETHROWER,
    SIN_TE_FLAMETHROWERROW,
    SIN_TE_FLAMETHROWERHIT,
    SIN_TE_FLAME,
    SIN_TE_NUKE_EXPLOSION,
    SIN_TE_BOW_EXPLOSION,
    SIN_TE_HOVERBOOSTER,
    SIN_TE_SIZED_PARTICLES,
    SIN_TE_RANDOM_SIZED_PARTICLES,
    SIN_TE_PARTICLES_FULL,
    SIN_TE_RANDOM_PARTICLES_FULL,
    SIN_TE_TRACER
};

/*
 * Engine-internal TE_SPLASH magic color discriminator for forwarding
 * SiN-specific flame/hoverbooster/decal/particle temp entities cleanly over
 * standard Protocol 34 without modifying q2proto.
 */
#define SIN_TE_SPLASH_MAGIC         0xFA
#define SIN_TE_SPLASH_FLAME         1
#define SIN_TE_SPLASH_HOVER         2
#define SIN_TE_SPLASH_BURNWALL      3
#define SIN_TE_SPLASH_DAMAGEWALL    4
#define SIN_TE_SPLASH_PARTICLES     5
#define SIN_TE_SPLASH_DLIGHT        6

/* SiN pmove types & flags */
typedef enum sin_pmtype_e {
    SIN_PM_NORMAL = 0,
    SIN_PM_ZOOM,
    SIN_PM_INVEHICLE_ZOOM,
    SIN_PM_SPECTATOR,
    SIN_PM_INVEHICLE,
    SIN_PM_LOCKVIEW,
    SIN_PM_DEAD,
    SIN_PM_GIB,
    SIN_PM_FREEZE,
    SIN_PM_MOVECAPTURED,
    SIN_PM_ONBIKE,
    SIN_PM_ATTACHVIEW,
    SIN_PM_GRAPPLE_PULL
} sin_pmtype_t;

#define SIN_PMF_DUCKED              (1 << 0)
#define SIN_PMF_JUMP_HELD           (1 << 1)
#define SIN_PMF_ON_GROUND           (1 << 2)
#define SIN_PMF_TIME_WATERJUMP      (1 << 3)
#define SIN_PMF_TIME_LAND           (1 << 4)
#define SIN_PMF_TIME_TELEPORT       (1 << 5)
#define SIN_PMF_NO_PREDICTION       (1 << 6)
#define SIN_PMF_MOREBITS            (1 << 7)
#define SIN_PMF_OLDNOCLIP           (1 << 8)
#define SIN_PMF_MUTANT              (1 << 9)
#define SIN_PMF_ADRENALINE          (1 << 10)
#define SIN_PMF_NOAIRCLAMP          (1 << 11)

#define SIN_CROUCH_HEIGHT           36
#define SIN_CROUCH_EYE_HEIGHT       30
#define SIN_STAND_HEIGHT            72
#define SIN_STAND_EYE_HEIGHT        66
#define SIN_HOVERBIKE_HEIGHT        32
#define SIN_HOVERBIKE_EYE_HEIGHT    24

typedef int32_t sin_qboolean_t;

typedef struct sin_link_s {
    struct sin_link_s   *prev;
    struct sin_link_s   *next;
} sin_link_t;

typedef struct sin_cvar_s {
    char                *name;
    char                *string;
    char                *latched_string;
    int                 flags;
    sin_qboolean_t      modified;
    float               value;
    struct sin_cvar_s   *next;
} sin_cvar_t;

typedef struct sin_cplane_s {
    vec3_t              normal;
    float               dist;
    byte                type;
    byte                signbits;
    byte                pad[2];
} sin_cplane_t;

typedef struct sin_csurface_s {
    char                    groupname[64];
    int                     groupnumber;
    int                     flags;
    int                     style;
    sin_qboolean_t          trans_state;
    float                   trans_mag;
    float                   trans_angle;
    float                   translucence;
    float                   frequency;
    float                   magnitude;
    float                   upload_width;
    float                   upload_height;
    vec3_t                  transvec;
    float                   nonlit;
    int                     animation_frame;
    int                     numframes;
    float                   animtime;
    int                     frameoffset;
    float                   nextanimtime;
    float                   delta_s;
    float                   delta_t;
    float                   last_update_time;
    vec3_t                  color;
    int                     leaf;
    struct sin_csurface_s   *next;
} sin_csurface_t;

typedef struct sin_mdl_intersection_s {
    sin_qboolean_t      valid;
    int                 group;
    int                 parentgroup;
    int                 tri_num;
    vec3_t              position;
    vec3_t              normal;
    float               damage_multiplier;
} sin_mdl_intersection_t;

typedef struct sin_edict_s      sin_edict_t;
typedef struct sin_gclient_s    sin_gclient_t;
typedef struct sin_netconsole_s sin_netconsole_t;
typedef struct sin_netconbuffer_s sin_netconbuffer_t;
typedef struct sin_netsurface_s sin_netsurface_t;

typedef struct sin_trace_s {
    sin_qboolean_t          allsolid;
    sin_qboolean_t          startsolid;
    float                   fraction;
    vec3_t                  endpos;
    sin_cplane_t            plane;
    sin_csurface_t          *surface;
    int                     contents;
    sin_edict_t             *ent;
    vec3_t                  dir;
    sin_mdl_intersection_t  intersect;
} sin_trace_t;

typedef struct sin_pmove_state_s {
    sin_pmtype_t        pm_type;
    int16_t             origin[3];
    int16_t             velocity[3];
    int16_t             pm_flags;
    byte                pm_time;
    int16_t             gravity : 13;
    uint16_t            gravity_axis : 3;
    int16_t             delta_angles[3];
} sin_pmove_state_t;

typedef struct sin_usercmd_s {
    byte                msec;
    byte                buttons;
    int16_t             angles[3];
    int16_t             forwardmove;
    int16_t             sidemove;
    int16_t             upmove;
    byte                impulse;
    byte                lightlevel;
    byte                debris;
} sin_usercmd_t;

typedef struct sin_pmove_s {
    sin_pmove_state_t   s;
    sin_usercmd_t       cmd;
    sin_qboolean_t      snapinitial;
    int                 numtouch;
    sin_edict_t         *touchents[SIN_MAX_TOUCH];
    vec3_t              viewangles;
    float               viewheight;
    vec3_t              mins;
    vec3_t              maxs;
    sin_edict_t         *groundentity;
    sin_csurface_t      *groundsurface;
    sin_cplane_t        groundplane;
    int                 groundcontents;
    int                 watertype;
    int                 waterlevel;
    sin_qboolean_t      onladder;
    sin_trace_t         (* q_gameabi trace)(vec3_t start, vec3_t mins, vec3_t maxs, vec3_t end);
    int                 (*pointcontents)(vec3_t point);
} sin_pmove_t;

typedef struct sin_bone_s {
    int                 group_num;
    int                 tri_num;
    vec3_t              orientation;
} sin_bone_t;

typedef struct sin_entity_state_s {
    int                 number;
    vec3_t              origin;
    vec3_t              angles;
    float               quat[4];
    float               mat[3][3];
    vec3_t              old_origin;
    int                 modelindex;
    int                 frame;
    int                 prevframe;
    vec3_t              vieworigin;
    vec3_t              viewangles;
    int                 anim;
    float               scale;
    float               alpha;
    float               color_r;
    float               color_g;
    float               color_b;
    int                 radius;
    sin_bone_t          bone;
    int                 parent;
    int                 numgroups;
    byte                groups[SIN_MAX_MODEL_GROUPS];
    int                 gunanim;
    int                 gunframe;
    int                 gunmodelindex;
    int                 lightofs;
    int                 skinnum;
    int                 effects;
    int                 renderfx;
    int                 solid;
    int                 sound;
    int                 event;
} sin_entity_state_t;

typedef struct sin_surface_state_s {
    sin_qboolean_t      changed;
    char                *name;
    int                 number;
    int                 groupnumber;
    sin_qboolean_t      trans_state;
    float               trans_mag;
    float               trans_angle;
    float               translucence;
    float               magnitude;
    float               frequency;
    int                 damage_frame;
} sin_surface_state_t;

typedef struct sin_statusbar_s {
    float               width, height;
    float               min, max;
    float               value;
    float               red, green, blue, alpha;
    float               update_time;
} sin_statusbar_t;

typedef enum sin_consolefocus_e {
    SIN_MENU3D = 0,
    SIN_CONSOLE3D = 1
} sin_consolefocus_t;

typedef struct sin_console_state_s {
    int                 number;
    char                console_name[SIN_MAX_CONSOLE_NAME];
    int                 spawnflags;
    float               create_time;
    float               layout_update_time;
    float               menufile_update_time;
    float               layoutfile_update_time;
    float               cleared_console_time;
    float               name_update_time;
    float               console_return_time;
    float               red, green, blue, alpha;
    char                layout[SIN_MAX_LAYOUT_LENGTH];
    char                menu_file[SIN_MAX_OSPATH];
    char                layout_file[SIN_MAX_OSPATH];
    float               virtual_width;
    float               virtual_height;
    float               fraction;
    int                 rows;
    int                 cols;
    int                 linepos;
    char                cmdline[SIN_MAXCMDLINE];
    int                 menu_level;
    int                 sel_menu_item;
    sin_consolefocus_t  focus;
    sin_qboolean_t      consoleactive;
    sin_qboolean_t      menuactive;
    sin_statusbar_t     sbar[SIN_MAX_STATUSBARS];
    int                 console_owner;
} sin_console_state_t;

typedef struct sin_console_buffer_state_s {
    int                 start_index;
    int                 end_index;
    int                 start;
    int                 end;
    char                buffer[SIN_MAX_BUFFER_LENGTH];
} sin_console_buffer_state_t;

typedef struct sin_player_state_s {
    sin_pmove_state_t   pmove;
    vec3_t              viewangles;
    vec3_t              viewoffset;
    vec3_t              kick_angles;
    vec3_t              gunangles;
    vec3_t              gunoffset;
    int                 last_gunframe;
    int                 last_gunanim;
    byte                current_music_mood;
    byte                fallback_music_mood;
    float               blend[4];
    float               fov;
    int                 rdflags;
    int16_t             stats[SIN_MAX_STATS];
} sin_player_state_t;

typedef struct sin_sinmdl_singlecmd_s {
    int                 num_args;
    char                *args[SIN_MDL_CMD_MAX_ARGS];
} sin_sinmdl_singlecmd_t;

typedef struct sin_sinmdl_cmd_s {
    int                     num_cmds;
    sin_sinmdl_singlecmd_t  cmds[SIN_MDL_CMD_MAX_CMDS];
} sin_sinmdl_cmd_t;

typedef struct sin_debugline_s {
    vec3_t              start;
    vec3_t              end;
    vec3_t              color;
    float               alpha;
} sin_debugline_t;

struct sin_gclient_s {
    sin_player_state_t  ps;
    int                 ping;
};

typedef enum sin_solid_e {
    SIN_SOLID_NOT = 0,
    SIN_SOLID_TRIGGER,
    SIN_SOLID_BBOX,
    SIN_SOLID_BSP
} sin_solid_t;

struct sin_edict_s {
    sin_entity_state_t  s;
    sin_gclient_t       *client;
    sin_qboolean_t      inuse;
    int                 linkcount;

    sin_link_t          area;
    int                 num_clusters;
    int                 clusternums[SIN_MAX_ENT_CLUSTERS];
    int                 headnode;
    int                 areanum;
    int                 areanum2;

    int                 svflags;
    vec3_t              mins, maxs;
    vec3_t              absmin, absmax, size;
    vec3_t              fullmins, fullmaxs;
    float               fullradius;
    vec3_t              centroid;
    sin_solid_t         solid;
    int                 clipmask;
    sin_edict_t         *owner;
};

struct sin_netconsole_s {
    sin_console_state_t s;
    sin_qboolean_t      inuse;
};

struct sin_netconbuffer_s {
    sin_console_buffer_state_t s;
};

struct sin_netsurface_s {
    sin_surface_state_t s;
    sin_qboolean_t      inuse;
};

typedef struct sin_game_import_s {
    /* 1-7: messages & sound */
    void            (*bprintf)(int printlevel, const char *fmt, ...);
    void            (*dprintf)(const char *fmt, ...);
    void            (*printf)(const char *fmt, ...);
    void            (*cprintf)(sin_edict_t *ent, int printlevel, const char *fmt, ...);
    void            (*centerprintf)(sin_edict_t *ent, const char *fmt, ...);
    void            (*sound)(sin_edict_t *ent, int channel, int soundindex, float volume,
                             float attenuation, float timeofs, float pitch, float fadetime, int flags);
    void            (*positioned_sound)(vec3_t origin, sin_edict_t *ent, int channel, int soundindex,
                                        float volume, float attenuation, float timeofs, float pitch,
                                        float fadetime, int flags);

    /* 8-14: configstrings, error, precaches, setmodel */
    void            (*configstring)(int num, const char *string);
    void            (*error)(const char *fmt, ...);
    int             (*modelindex)(const char *name);
    int             (*soundindex)(const char *name);
    int             (*imageindex)(const char *name);
    int             (*itemindex)(const char *name);
    void            (*setmodel)(sin_edict_t *ent, const char *name);

    /* 15-25: collision, visibility, entity links, pmove */
    sin_trace_t     (* q_gameabi trace)(vec3_t start, vec3_t mins, vec3_t maxs, vec3_t end,
                             sin_edict_t *passent, int contentmask);
    sin_trace_t     (* q_gameabi fulltrace)(vec3_t start, vec3_t mins, vec3_t maxs, vec3_t end,
                                 float radius, sin_edict_t *passent, int contentmask);
    int             (*pointcontents)(vec3_t point);
    sin_qboolean_t  (*inPVS)(vec3_t p1, vec3_t p2);
    sin_qboolean_t  (*inPHS)(vec3_t p1, vec3_t p2);
    void            (*SetAreaPortalState)(int portalnum, sin_qboolean_t open);
    sin_qboolean_t  (*AreasConnected)(int area1, int area2);
    void            (*linkentity)(sin_edict_t *ent);
    void            (*unlinkentity)(sin_edict_t *ent);
    int             (*BoxEdicts)(vec3_t mins, vec3_t maxs, sin_edict_t **list, int maxcount, int areatype);
    void            (*Pmove)(sin_pmove_t *pmove);

    /* 26-36: network messaging */
    void            (*multicast)(vec3_t origin, multicast_t to);
    void            (*unicast)(sin_edict_t *ent, sin_qboolean_t reliable);
    void            (*WriteChar)(int c);
    void            (*WriteByte)(int c);
    void            (*WriteShort)(int c);
    void            (*WriteLong)(int c);
    void            (*WriteFloat)(float f);
    void            (*WriteString)(const char *s);
    void            (*WritePosition)(vec3_t pos);
    void            (*WriteDir)(vec3_t pos);
    void            (*WriteAngle)(float f);

    /* 37-39: tag memory */
    void            *(*TagMalloc)(int size, int tag);
    void            (*TagFree)(void *block);
    void            (*FreeTags)(int tag);

    /* 40-42: cvars */
    sin_cvar_t      *(*cvar)(const char *var_name, const char *value, int flags);
    sin_cvar_t      *(*cvar_set)(const char *var_name, const char *value);
    sin_cvar_t      *(*cvar_forceset)(const char *var_name, const char *value);

    /* 43-47: commands & debug graph */
    int             (*argc)(void);
    const char      *(*argv)(int n);
    const char      *(*args)(void);
    void            (*AddCommandString)(const char *text);
    void            (*DebugGraph)(float value, int color);

    /* 48-52: filesystem & sound duration */
    int             (*LoadFile)(const char *path, void **buffer, int tag);
    const char      *(*GameDir)(void);
    const char      *(*PlayerDir)(void);
    void            (*CreatePath)(const char *path);
    float           (*SoundLength)(const char *path);

    /* 53-76: SDEF/SBM/SAM model, animation, frame, skin, group & bone queries */
    sin_qboolean_t  (*IsModel)(int index);
    int             (*NumAnims)(int modelindex);
    int             (*NumSkins)(int modelindex);
    int             (*NumGroups)(int modelindex);
    sin_sinmdl_cmd_t *(*InitCommands)(int modelindex);
    void            (*CalculateBounds)(int modelindex, float scale, vec3_t mins, vec3_t maxs);

    const char      *(*Anim_NameForNum)(int modelindex, int animnum);
    int             (*Anim_NumForName)(int modelindex, const char *name);
    int             (*Anim_Random)(int modelindex, const char *name);
    int             (*Anim_NumFrames)(int modelindex, int animnum);
    float           (*Anim_Time)(int modelindex, int animnum);
    void            (*Anim_Delta)(int modelindex, int animnum, vec3_t delta);

    sin_sinmdl_cmd_t *(*Frame_Commands)(int modelindex, int animnum, int framenum);
    void            (*Frame_Delta)(int modelindex, int animnum, int framenum, vec3_t delta);
    float           (*Frame_Time)(int modelindex, int animnum, int framenum);

    const char      *(*Skin_NameForNum)(int modelindex, int skinnum);
    int             (*Skin_NumForName)(int modelindex, const char *name);

    int             (*Group_NameToNum)(int modelindex, const char *name);
    const char      *(*Group_NumToName)(int modelindex, int num);
    float           (*Group_DamageMultiplier)(int modelindex, int num);
    int             (*Group_Flags)(int modelindex, int num);

    sin_qboolean_t  (*GetBoneInfo)(int modelindex, const char *bonename,
                                   int *groupindex, int *tri_num, vec3_t orientation);
    const char      *(*GetBoneGroupName)(int modelindex, const char *bonename);
    sin_qboolean_t  (*GetBoneTransform)(int modelindex, int groupindex, int tri_num,
                                        vec3_t orientation, int anim, int frame,
                                        float scale, vec3_t trans[3], vec3_t pos);

    /* 77-84: per-model and global alias systems */
    sin_qboolean_t  (*Alias_Add)(int modelindex, const char *alias, const char *name, float weight);
    const char      *(*Alias_FindRandom)(int modelindex, const char *alias);
    void            (*Alias_Dump)(int modelindex);
    void            (*Alias_Clear)(int modelindex);

    sin_qboolean_t  (*GlobalAlias_Add)(const char *alias, const char *name, float weight);
    const char      *(*GlobalAlias_FindRandom)(const char *alias);
    void            (*GlobalAlias_Dump)(void);
    void            (*GlobalAlias_Clear)(void);

    /* 85-90: CRC, surfaces, loading meter, debug lines */
    uint16_t        (*CalcCRC)(const unsigned char *start, int count);
    int             (*Surf_NumSurfaces)(void);
    sin_csurface_t  *(*Surf_Surfaces)(void);
    void            (*IncrementStatusCount)(int i);
    sin_debugline_t **DebugLines;
    int             *numDebugLines;
} sin_game_import_t;

typedef struct sin_game_export_s {
    int                 apiversion;

    void                (*Init)(void);
    void                (*Shutdown)(void);

    void                (*SpawnEntities)(const char *mapname, const char *entstring, const char *spawnpoint);

    void                (*WriteGame)(const char *filename, sin_qboolean_t autosave);
    void                (*ReadGame)(const char *filename);

    void                (*WriteLevel)(const char *filename, sin_qboolean_t autosave);
    void                (*ReadLevel)(const char *filename);

    sin_qboolean_t      (*ClientConnect)(sin_edict_t *ent, const char *userinfo);
    void                (*ClientBegin)(sin_edict_t *ent, sin_qboolean_t loadgame);
    void                (*ClientUserinfoChanged)(sin_edict_t *ent, const char *userinfo);
    void                (*ClientDisconnect)(sin_edict_t *ent);
    void                (*ClientCommand)(sin_edict_t *ent);
    void                (*ClientThink)(sin_edict_t *ent, sin_usercmd_t *cmd);

    void                (*RunFrame)(void);
    void                (*ServerCommand)(void);
    void                (*CreateSurfaces)(sin_csurface_t *surfaces, int count);

    sin_edict_t         *edicts;
    int                 edict_size;
    int                 num_edicts;
    int                 max_edicts;

    sin_netconsole_t    *consoles;
    int                 console_size;
    int                 num_consoles;
    int                 max_consoles;

    sin_netconbuffer_t  *conbuffers;
    int                 conbuffer_size;

    sin_netsurface_t    *surfaces;
    int                 surface_size;
    int                 max_surfaces;
    int                 num_surfaces;
} sin_game_export_t;

typedef sin_game_export_t *(*sin_game_entry_t)(sin_game_import_t *import);

#ifndef __cplusplus
_Static_assert(sizeof(sin_cplane_t) == 20, "sin_cplane_t must be 20 bytes");
_Static_assert(sizeof(sin_bone_t) == 20, "sin_bone_t must be 20 bytes");
_Static_assert(sizeof(sin_mdl_intersection_t) == 44, "sin_mdl_intersection_t must be 44 bytes");
_Static_assert(sizeof(sin_usercmd_t) == 18, "sin_usercmd_t must be 18 bytes");
_Static_assert(sizeof(sin_game_import_t) == 90 * sizeof(void *), "sin_game_import_t must have 90 pointer-sized slots");
#endif

#ifdef __cplusplus
}
#endif
