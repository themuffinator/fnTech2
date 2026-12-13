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

/*
 * Frozen Heretic II (retail v1.06 / v1.07h Enhancement Pack) server game ABI
 * boundary structures and constants.
 *
 * All offsets and sizes verified empirically by black-box probing of retail
 * base/gamex86.dll + base/Player.dll + H2Common.dll and retail user/save/save0/
 * fixtures. Never mix these structures with classic Q2 or Q2RE structures.
 */

#pragma once

#include "shared/shared.h"
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* -------------------------------------------------------------------------
 * Core ABI constants
 * ------------------------------------------------------------------------- */
#define H2_GAME_API_VERSION         3
#define H2_PROTOCOL_VERSION         51
#define H2_PORT_SERVER              28910
#define H2_SERVER_FPS               10
#define H2_DEFAULT_GRAVITY          675

#define H2_MAX_EDICTS               1024
#define H2_MAX_CLIENTS              32
#define H2_MAX_STATS                64
#define H2_MAX_FM_MESH_NODES        16
#define H2_MAX_PERSISTANT_EFFECTS   255
#define H2_EDICT_SIZE_X86           1680

#define H2_TAG_GAME                 765
#define H2_TAG_LEVEL                766

/* -------------------------------------------------------------------------
 * Configstring ranges (MAX_CONFIGSTRINGS = 1860, verified from ssdocks.sv2)
 * ------------------------------------------------------------------------- */
#define H2_CS_NAME                  0
#define H2_CS_CDTRACK               1
#define H2_CS_SKY                   2
#define H2_CS_SKYAXIS               3
#define H2_CS_SKYROTATE             4
#define H2_CS_LEVEL_NUMBER          5
#define H2_CS_STATUSBAR             6
#define H2_CS_STATUSBAR_COUNT       24
#define H2_CS_MAXCLIENTS            30
#define H2_CS_MAPCHECKSUM           31
#define H2_CS_MODELS                32
#define H2_MAX_MODELS               256
#define H2_CS_SOUNDS                288
#define H2_MAX_SOUNDS               768
#define H2_CS_IMAGES                1056
#define H2_MAX_IMAGES               256
#define H2_CS_LIGHTS                1312
#define H2_MAX_LIGHTSTYLES          256
#define H2_CS_ITEMS                 1568
#define H2_MAX_ITEMS                256
#define H2_CS_PLAYERSKINS           1824
#define H2_CS_WELCOME               1856
#define H2_MAX_CONFIGSTRINGS        1860

/* -------------------------------------------------------------------------
 * Flex Model node flags (entity_state_t.fmnodeinfo[0..15])
 * ------------------------------------------------------------------------- */
#define H2_FMNI_USE_COLOR           0x01u
#define H2_FMNI_USE_SKIN            0x02u
#define H2_FMNI_USE_FRAME           0x04u
#define H2_FMNI_NO_DRAW             0x10u

/* -------------------------------------------------------------------------
 * Heretic II usercmd button bits (h2_usercmd_t.buttons, uint16_t at +0x02)
 * ------------------------------------------------------------------------- */
#define H2_BUTTON_ATTACK            0x0001u
#define H2_BUTTON_DEFEND            0x0002u
#define H2_BUTTON_ACTION            0x0004u
#define H2_BUTTON_CREEP             0x0008u
#define H2_BUTTON_RUN               0x0010u
#define H2_BUTTON_LOOKAROUND        0x0020u
#define H2_BUTTON_QUICKTURN         0x0040u
#define H2_BUTTON_INVENTORY         0x0080u
#define H2_BUTTON_ANY               0x8000u

/* -------------------------------------------------------------------------
 * Heretic II server->client message opcodes (subset used by game DLL)
 * ------------------------------------------------------------------------- */
#define H2_SVC_BAD                  0
#define H2_SVC_LAYOUT               1
#define H2_SVC_INVENTORY            2
#define H2_SVC_NOP                  3
#define H2_SVC_DISCONNECT           4
#define H2_SVC_RECONNECT            5
#define H2_SVC_SOUND                6
#define H2_SVC_PRINT                7
#define H2_SVC_STUFFTEXT            8
#define H2_SVC_SERVERDATA           9
#define H2_SVC_CONFIGSTRING         10
#define H2_SVC_SPAWNBASELINE        11
#define H2_SVC_CENTERPRINT          12
#define H2_SVC_DOWNLOAD             13
#define H2_SVC_PLAYERINFO           14
#define H2_SVC_PACKETENTITIES       15
#define H2_SVC_DELTAPACKETENTITIES  16
#define H2_SVC_FRAME                17
#define H2_SVC_CREATE_EFFECT        18
#define H2_SVC_REMOVE_EFFECTS       19
#define H2_SVC_GAMEMSG_PRINT        20
#define H2_SVC_LEVELMSG_PRINT       21
#define H2_SVC_CAPTION_PRINT        22
#define H2_SVC_OBITUARY             23
#define H2_SVC_PERSISTANT_EFFECT    24
#define H2_SVC_REMOVE_PERSISTANT    25

/*
 * Engine-internal custom temp-entity discriminator for transmitting Heretic II
 * Client Effects (CreateEffect / RemoveEffects / PersistantEffect) over the
 * shared server/client/demo stream without touching q2proto.
 */
#define H2_TE_BRIDGE_MAGIC          0xB8u
#define H2_FX_OP_CREATE             1u
#define H2_FX_OP_REMOVE             2u
#define H2_FX_OP_CREATE_PERSISTANT  3u
#define H2_FX_OP_REMOVE_PERSISTANT  4u
#define H2_FX_OP_CLEAR_ALL          5u

/* Common Heretic II effect IDs observed from retail ssdocks + Player.dll */
#define H2_FX_REMOVE_EFFECTS        0x00
#define H2_FX_TELEPORT_IN           0x0A
#define H2_FX_TORCH_FLAME           0x0B
#define H2_FX_FIRE                  0x0C
#define H2_FX_SMOKE                 0x0D
#define H2_FX_AMBIENT_PARTICLES     0x0F
#define H2_FX_BLOOD_SPLAT           0x37
#define H2_FX_SHRINE_AURA           0x38
#define H2_FX_WATER_RIPPLE          0x39
#define H2_FX_ENV_MIST              0x44
#define H2_FX_FLAME_JET             0x4F
#define H2_FX_CORPSE_GIB            0x56
#define H2_FX_TELEPORT_OUT          0x57
#define H2_FX_PLAYER_SHADOW         0x58
#define H2_FX_LIGHT_BEAM            0x68
#define H2_FX_WATER_DRIP            0x6A

/* -------------------------------------------------------------------------
 * Frozen POD structures (architecture-neutral fixed sizes)
 * ------------------------------------------------------------------------- */
typedef struct h2_fmnodeinfo_s {
    int32_t     frame;      /* +0x00: override frame */
    uint32_t    color;      /* +0x04: packed RGBA / skin */
    uint32_t    flags;      /* +0x08: H2_FMNI_* (0x10 = NO_DRAW) */
    int32_t     skin;       /* +0x0c: override skin / reserved */
} h2_fmnodeinfo_t;

_Static_assert(sizeof(h2_fmnodeinfo_t) == 16, "h2_fmnodeinfo_t must be 16 bytes");

typedef struct h2_entity_state_s {
    int16_t         number;                             /* 0x000 */
    int16_t         frame;                              /* 0x002 */
    vec3_t          origin;                             /* 0x004 */
    vec3_t          angles;                             /* 0x010 */
    vec3_t          old_origin;                         /* 0x01c */
    uint8_t         modelindex;                         /* 0x028 */
    uint8_t         pad_model[3];                       /* 0x029..0x02b */
    uint8_t         reserved_2c[0x40];                  /* 0x02c..0x06b (cl_effects / misc) */
    int32_t         skinnum;                            /* 0x06c */
    float           scale;                              /* 0x070 */
    uint32_t        effects;                            /* 0x074 */
    int32_t         renderfx;                           /* 0x078 */
    int32_t         sound;                              /* 0x07c */
    int32_t         event;                              /* 0x080 */
    int32_t         solid;                              /* 0x084 (verified from retail ssdocks.sav) */
    uint8_t         reserved_88[0x1c];                  /* 0x088..0x0a3 */
    h2_fmnodeinfo_t fmnodeinfo[H2_MAX_FM_MESH_NODES];   /* 0x0a4..0x1a3 (256 B; flags at 0x0ac + n*16) */
    int32_t         skeletalType;                       /* 0x1a4 */
    int32_t         swapFrame;                          /* 0x1a8 */
} h2_entity_state_t;

_Static_assert(sizeof(h2_entity_state_t) == 428, "h2_entity_state_t must be 428 bytes");
_Static_assert(offsetof(h2_entity_state_t, origin) == 0x004, "h2_entity_state_t.origin");
_Static_assert(offsetof(h2_entity_state_t, modelindex) == 0x028, "h2_entity_state_t.modelindex");
_Static_assert(offsetof(h2_entity_state_t, skinnum) == 0x06c, "h2_entity_state_t.skinnum");
_Static_assert(offsetof(h2_entity_state_t, scale) == 0x070, "h2_entity_state_t.scale");
_Static_assert(offsetof(h2_entity_state_t, effects) == 0x074, "h2_entity_state_t.effects");
_Static_assert(offsetof(h2_entity_state_t, solid) == 0x084, "h2_entity_state_t.solid");
_Static_assert(offsetof(h2_entity_state_t, fmnodeinfo) == 0x0a4, "h2_entity_state_t.fmnodeinfo");
_Static_assert(offsetof(h2_entity_state_t, skeletalType) == 0x1a4, "h2_entity_state_t.skeletalType");
_Static_assert(offsetof(h2_entity_state_t, swapFrame) == 0x1a8, "h2_entity_state_t.swapFrame");

typedef struct h2_pmove_state_s {
    int32_t         pm_type;            /* 0x00 */
    int16_t         origin[3];          /* 0x04 */
    int16_t         velocity[3];        /* 0x0a */
    uint8_t         pm_flags;           /* 0x10 */
    uint8_t         pm_time;            /* 0x11 */
    uint8_t         w_flags;            /* 0x12 */
    uint8_t         c_flags;            /* 0x13 */
    int16_t         gravity;            /* 0x14 */
    int16_t         delta_angles[3];    /* 0x16 */
    int16_t         camera_delta_angles[3]; /* 0x1c */
    uint8_t         pad_22[2];          /* 0x22 */
} h2_pmove_state_t;

_Static_assert(sizeof(h2_pmove_state_t) == 36, "h2_pmove_state_t must be 36 bytes");
_Static_assert(offsetof(h2_pmove_state_t, gravity) == 0x14, "h2_pmove_state_t.gravity");
_Static_assert(offsetof(h2_pmove_state_t, delta_angles) == 0x16, "h2_pmove_state_t.delta_angles");

typedef struct h2_usercmd_s {
    uint8_t         msec;               /* 0x00 */
    uint8_t         pad0;               /* 0x01 */
    uint16_t        buttons;            /* 0x02 */
    int16_t         angles[3];          /* 0x04 */
    int16_t         aimangles[3];       /* 0x0a */
    int16_t         forwardmove;        /* 0x10 */
    int16_t         sidemove;           /* 0x12 */
    int16_t         upmove;             /* 0x14 */
    uint8_t         lightlevel;         /* 0x16 */
    uint8_t         pad1;               /* 0x17 */
    int16_t         camera_vieworigin[3]; /* 0x18 */
    int16_t         camera_viewangles[3]; /* 0x1e */
} h2_usercmd_t;

_Static_assert(sizeof(h2_usercmd_t) == 36, "h2_usercmd_t must be 36 bytes");
_Static_assert(offsetof(h2_usercmd_t, buttons) == 0x02, "h2_usercmd_t.buttons");
_Static_assert(offsetof(h2_usercmd_t, aimangles) == 0x0a, "h2_usercmd_t.aimangles");
_Static_assert(offsetof(h2_usercmd_t, forwardmove) == 0x10, "h2_usercmd_t.forwardmove");

/* Exact verified player_state_t layout: fov is at 0x05c, stats[64] at 0x07c..0x0fb. */
typedef struct h2_player_state_s {
    h2_pmove_state_t    pmove;                      /* 0x000..0x023 */
    vec3_t              viewangles;                 /* 0x024..0x02f */
    vec3_t              offsetangles;               /* 0x030..0x03b */
    vec3_t              viewoffset;                 /* 0x03c..0x047 */
    int32_t             remote_id;                  /* 0x048 */
    int32_t             remote_type;                /* 0x04c */
    float               remote_vieworigin[3];       /* 0x050..0x05b (12 B) */
    float               fov;                        /* 0x05c */
    float               blend[4];                   /* 0x060..0x06f */
    int32_t             rdflags;                    /* 0x070 */
    int32_t             mission_num1;               /* 0x074 */
    int32_t             mission_num2;               /* 0x078 */
    int16_t             stats[H2_MAX_STATS];        /* 0x07c..0x0fb */
    int32_t             cinematicfreeze;            /* 0x0fc */
} h2_player_state_t;

_Static_assert(offsetof(h2_player_state_t, viewangles) == 0x024, "h2_player_state_t.viewangles");
_Static_assert(offsetof(h2_player_state_t, viewoffset) == 0x03c, "h2_player_state_t.viewoffset");
_Static_assert(offsetof(h2_player_state_t, fov) == 0x05c, "h2_player_state_t.fov");
_Static_assert(offsetof(h2_player_state_t, stats) == 0x07c, "h2_player_state_t.stats");

typedef struct h2_cvar_s {
    char            *name;
    char            *string;
    char            *latched_string;
    int32_t         flags;
    int32_t         modified;
    float           value;
    struct h2_cvar_s *next;
} h2_cvar_t;

typedef struct h2_csurface_s {
    char            name[16];
    int32_t         flags;
    int32_t         value;
} h2_csurface_t;

typedef struct h2_edict_s h2_edict_t;
typedef struct h2_gclient_s h2_gclient_t;

struct h2_gclient_s {
    h2_player_state_t   ps;
    int32_t             ping;
};

typedef struct h2_link_s {
    struct h2_link_s *prev;
    struct h2_link_s *next;
} h2_link_t;

typedef struct h2_trace_s {
    uint8_t         allsolid;       /* 0x00 (Heretic II qboolean is 1 byte) */
    uint8_t         startsolid;     /* 0x01 */
    uint8_t         pad_02[2];      /* 0x02 */
    float           fraction;       /* 0x04 */
    vec3_t          endpos;         /* 0x08 */
    cplane_t        plane;          /* 0x14 (20 B) */
    h2_csurface_t   *surface;       /* 0x28 on x86 */
    int32_t         contents;       /* 0x2c on x86 */
    h2_edict_t      *ent;           /* 0x30 on x86 */
} h2_trace_t;

_Static_assert(offsetof(h2_trace_t, fraction) == 0x04, "h2_trace_t.fraction");
_Static_assert(offsetof(h2_trace_t, endpos) == 0x08, "h2_trace_t.endpos");
_Static_assert(offsetof(h2_trace_t, plane) == 0x14, "h2_trace_t.plane");
#if UINTPTR_MAX == UINT32_MAX
_Static_assert(offsetof(h2_trace_t, surface) == 0x28, "h2_trace_t.surface x86");
_Static_assert(offsetof(h2_trace_t, contents) == 0x2c, "h2_trace_t.contents x86");
_Static_assert(offsetof(h2_trace_t, ent) == 0x30, "h2_trace_t.ent x86");
_Static_assert(sizeof(h2_trace_t) == 0x34, "h2_trace_t size x86");
#endif

/*
 * Heretic II edict_t public header (first 0x2bc bytes of the 1680-byte retail
 * Win32 x86 edict). On 64-bit hosts, native pointers widen naturally for the
 * cross-platform heretic2_probe_game test module.
 */
struct h2_edict_s {
    h2_entity_state_t   s;                              /* x86: 0x000..0x1ab (428 B) */
    h2_gclient_t        *client;                        /* x86: 0x1ac */
    int32_t             inuse;                          /* x86: 0x1b0 */
    int32_t             linkcount;                      /* x86: 0x1b4 */
    h2_link_t           area;                           /* x86: 0x1b8..0x1bf */
    int32_t             num_clusters;                   /* x86: 0x1c0 */
    int32_t             clusternums[16];                /* x86: 0x1c4..0x203 */
    int32_t             headnode;                       /* x86: 0x204 */
    int32_t             areanum;                        /* x86: 0x208 */
    int32_t             areanum2;                       /* x86: 0x20c */
    uint8_t             pad_210[8];                     /* x86: 0x210..0x217 */
    int32_t             svflags;                        /* x86: 0x218 */
    uint8_t             pad_21c[20];                    /* x86: 0x21c..0x22f */
    vec3_t              mins;                           /* x86: 0x230..0x23b */
    vec3_t              maxs;                           /* x86: 0x23c..0x247 */
    int32_t             solid;                          /* x86: 0x248 */
    int32_t             clipmask;                       /* x86: 0x24c */
    h2_edict_t          *owner;                         /* x86: 0x250 */
    vec3_t              intentMins;                     /* x86: 0x254..0x25f */
    vec3_t              intentMaxs;                     /* x86: 0x260..0x26b */
    vec3_t              absmin;                         /* x86: 0x26c..0x277 */
    vec3_t              absmax;                         /* x86: 0x278..0x283 */
    vec3_t              size;                           /* x86: 0x284..0x28f */
    uint8_t             pad_290[40];                    /* x86: 0x290..0x2b7 */
    char                *classname;                     /* x86: 0x2b8 */
};

#if UINTPTR_MAX == UINT32_MAX
_Static_assert(offsetof(h2_edict_t, client) == 0x1ac, "h2_edict_t.client x86");
_Static_assert(offsetof(h2_edict_t, inuse) == 0x1b0, "h2_edict_t.inuse x86");
_Static_assert(offsetof(h2_edict_t, num_clusters) == 0x1c0, "h2_edict_t.num_clusters x86");
_Static_assert(offsetof(h2_edict_t, headnode) == 0x204, "h2_edict_t.headnode x86");
_Static_assert(offsetof(h2_edict_t, svflags) == 0x218, "h2_edict_t.svflags x86");
_Static_assert(offsetof(h2_edict_t, mins) == 0x230, "h2_edict_t.mins x86");
_Static_assert(offsetof(h2_edict_t, maxs) == 0x23c, "h2_edict_t.maxs x86");
_Static_assert(offsetof(h2_edict_t, solid) == 0x248, "h2_edict_t.solid x86");
_Static_assert(offsetof(h2_edict_t, absmin) == 0x26c, "h2_edict_t.absmin x86");
_Static_assert(offsetof(h2_edict_t, size) == 0x284, "h2_edict_t.size x86");
_Static_assert(offsetof(h2_edict_t, classname) == 0x2b8, "h2_edict_t.classname x86");
#endif

typedef struct h2_pmove_s {
    h2_pmove_state_t    s;                              /* x86: 0x000..0x023 */
    h2_usercmd_t        cmd;                            /* x86: 0x024..0x047 */
    int32_t             snapinitial;                    /* x86: 0x048 */
    vec3_t              viewangles;                     /* x86: 0x04c..0x057 */
    float               viewheight;                     /* x86: 0x058 */
    int32_t             numtouch;                       /* x86: 0x05c */
    h2_edict_t          *touchents[32];                 /* x86: 0x060..0x0df */
    uint8_t             h2_extra_e0[0x1c];              /* x86: 0x0e0..0x0fb */
    void                *player_origin_ptr;             /* x86: 0x0fc */
    void                *player_angles_ptr;             /* x86: 0x100 */
    vec3_t              mins;                           /* x86: 0x104..0x10f */
    vec3_t              maxs;                           /* x86: 0x110..0x11b */
    float               *ent_mins_ptr;                  /* x86: 0x11c */
    float               *ent_maxs_ptr;                  /* x86: 0x120 */
    h2_edict_t          *groundentity;                  /* x86: 0x124 */
    h2_csurface_t       *groundsurface;                 /* x86: 0x128 */
    int32_t             groundcontents;                 /* x86: 0x12c */
    int32_t             watertype;                      /* x86: 0x130 */
    int32_t             waterlevel;                     /* x86: 0x134 */
    uint8_t             h2_extra_138[0x18];             /* x86: 0x138..0x14f */
    void                (*trace)(vec3_t start, vec3_t mins, vec3_t maxs,
                                 vec3_t end, h2_trace_t *tr); /* x86: 0x150 */
    int32_t             (*pointcontents)(vec3_t point); /* x86: 0x154 */
} h2_pmove_t;

#if UINTPTR_MAX == UINT32_MAX
_Static_assert(offsetof(h2_pmove_t, viewheight) == 0x058, "h2_pmove_t.viewheight x86");
_Static_assert(offsetof(h2_pmove_t, mins) == 0x104, "h2_pmove_t.mins x86");
_Static_assert(offsetof(h2_pmove_t, maxs) == 0x110, "h2_pmove_t.maxs x86");
_Static_assert(offsetof(h2_pmove_t, groundentity) == 0x124, "h2_pmove_t.groundentity x86");
_Static_assert(offsetof(h2_pmove_t, trace) == 0x150, "h2_pmove_t.trace x86");
_Static_assert(offsetof(h2_pmove_t, pointcontents) == 0x154, "h2_pmove_t.pointcontents x86");
_Static_assert(sizeof(h2_pmove_t) == 0x158, "h2_pmove_t size x86");
#endif

typedef struct h2_trace_box_s {
    vec3_t          mins;           /* 0x00 */
    vec3_t          maxs;           /* 0x0c */
    float           *start;         /* 0x18 */
    float           *end;           /* 0x1c */
    h2_edict_t      *passent;       /* 0x20 */
    int32_t         contentmask;    /* 0x24 */
    h2_trace_t      trace;          /* 0x28..0x5b (52 B on x86) */
} h2_trace_box_t;

#if UINTPTR_MAX == UINT32_MAX
_Static_assert(offsetof(h2_trace_box_t, trace) == 0x28, "h2_trace_box_t.trace x86");
#endif

/* -------------------------------------------------------------------------
 * 75-slot Heretic II game_import_t (empirically verified slot-by-slot)
 * ------------------------------------------------------------------------- */
typedef struct h2_game_import_s {
    void        (*bprintf)(int printlevel, const char *fmt, ...);                               /* 00 */
    void        (*bcaption)(int printlevel, int16_t stringid);                                  /* 01 */
    void        (*Obituary)(int printlevel, int16_t stringid, int16_t c1, int16_t c2);          /* 02 */
    void        (*dprintf)(const char *fmt, ...);                                               /* 03 */
    void        (*cprintf)(h2_edict_t *ent, int printlevel, const char *fmt, ...);              /* 04 */
    void        (*clprintf)(h2_edict_t *ent, h2_edict_t *from, int color, const char *fmt, ...);/* 05 */
    void        (*centerprintf)(h2_edict_t *ent, const char *fmt, ...);                         /* 06 */
    void        (*gamemsg_centerprintf)(h2_edict_t *ent, int16_t msg);                          /* 07 */
    void        (*levelmsg_centerprintf)(h2_edict_t *ent, int16_t msg);                         /* 08 */
    void        (*msgvar_centerprintf)(h2_edict_t *ent, int16_t msg, int vari);                 /* 09 */
    void        (*msgdual_centerprintf)(h2_edict_t *ent, int16_t msg1, int16_t msg2);           /* 10 */
    void        (*captionprintf)(h2_edict_t *ent, int16_t msg);                                 /* 11 */
    void        (*sound)(h2_edict_t *ent, int channel, int soundindex,
                         float volume, float attenuation, float timeofs);                       /* 12 */
    void        (*soundevent)(uint8_t event_id, float leveltime, float *origin, int entnum,
                              int channel, int soundindex, float volume, float attenuation,
                              float timeofs);                                                   /* 13 */
    void        (*positioned_sound)(vec3_t origin, h2_edict_t *ent, int channel,
                                    int soundindex, float volume, float attenuation,
                                    float timeofs);                                             /* 14 */
    void        (*configstring)(int num, const char *string);                                   /* 15 */
    void        (*error)(const char *fmt, ...);                                                 /* 16 */
    void        (*cleanlevel)(void);                                                            /* 17 */
    void        (*reserved_18)(void);                                                           /* 18 */
    int         (*modelindex)(const char *name);                                                /* 19 */
    void        (*modelremove)(const char *name);                                               /* 20 */
    int         (*soundindex)(const char *name);                                                /* 21 */
    void        (*soundremove)(const char *name);                                               /* 22 */
    int         (*imageindex)(const char *name);                                                /* 23 */
    void        (*setmodel)(h2_edict_t *ent, const char *name);                                 /* 24 */
    void        (*trace)(vec3_t start, vec3_t mins, vec3_t maxs, vec3_t end,
                         h2_edict_t *passent, int contentmask, h2_trace_t *tr);                 /* 25 */
    int         (*pointcontents)(vec3_t point);                                                 /* 26 */
    int         (*inPVS)(vec3_t p1, vec3_t p2);                                                 /* 27 */
    int         (*inPHS)(vec3_t p1, vec3_t p2);                                                 /* 28 */
    void        (*SetAreaPortalState)(int portalnum, int open);                                 /* 29 */
    int         (*AreasConnected)(int area1, int area2);                                        /* 30 */
    void        (*linkentity)(h2_edict_t *ent);                                                 /* 31 */
    void        (*unlinkentity)(h2_edict_t *ent);                                               /* 32 */
    int         (*BoxEdicts)(vec3_t mins, vec3_t maxs, h2_edict_t **list,
                             int maxcount, int areatype);                                       /* 33 */
    void        (*Pmove)(void *pmove, int server);                                              /* 34 */
    int         (*reserved_35)(vec3_t mins, vec3_t maxs, vec3_t out, int mode);                 /* 35 */
    int         (*trace_box)(h2_trace_box_t *box);                                              /* 36 */
    void        (*reserved_37)(void);                                                           /* 37 */
    void        (*reserved_38)(void);                                                           /* 38 */
    void        (*reserved_39)(void);                                                           /* 39 */
    void        (*multicast)(vec3_t origin, int to);                                            /* 40 */
    void        (*unicast)(h2_edict_t *ent, int reliable);                                      /* 41 */
    void        (*WriteChar)(int c);                                                            /* 42 */
    void        (*WriteByte)(int c);                                                            /* 43 */
    void        (*WriteShort)(int c);                                                           /* 44 */
    void        (*WriteLong)(int c);                                                            /* 45 */
    void        (*WriteFloat)(float f);                                                         /* 46 */
    void        (*WriteString)(const char *s);                                                  /* 47 */
    void        (*WritePosition)(vec3_t pos);                                                   /* 48 */
    void        (*WriteDir)(vec3_t pos);                                                        /* 49 */
    void        (*WriteAngle)(float f);                                                         /* 50 */
    void        (*CreateEffect)(h2_entity_state_t *ent, int type, int flags,
                                vec3_t origin, const char *format, ...);                        /* 51 */
    void        (*RemoveEffects)(h2_entity_state_t *ent, int type);                             /* 52 */
    void        (*CreateEffectEvent)(uint8_t event_id, h2_entity_state_t *ent, int type,
                                     int flags, vec3_t origin, const char *format, ...);        /* 53 */
    void        (*RemoveEffectsEvent)(uint8_t event_id, h2_entity_state_t *ent, int type);      /* 54 */
    int         (*CreatePersistantEffect)(h2_entity_state_t *ent, int type, int flags,
                                          vec3_t origin, const char *format, ...);              /* 55 */
    int         (*RemovePersistantEffect)(int to_remove, int call_from);                        /* 56 */
    void        *(*TagMalloc)(int size, int tag);                                               /* 57 */
    void        (*TagFree)(void *block);                                                        /* 58 */
    void        (*FreeTags)(int tag);                                                           /* 59 */
    h2_cvar_t   *(*cvar)(const char *var_name, const char *value, int flags);                   /* 60 */
    h2_cvar_t   *(*cvar_set)(const char *var_name, const char *value);                          /* 61 */
    h2_cvar_t   *(*cvar_forceset)(const char *var_name, const char *value);                     /* 62 */
    float       (*cvar_variablevalue)(const char *var_name);                                    /* 63 */
    int         (*argc)(void);                                                                  /* 64 */
    char        *(*argv)(int n);                                                                /* 65 */
    char        *(*args)(void);                                                                 /* 66 */
    void        (*AddCommandString)(const char *text);                                          /* 67 */
    void        (*DebugGraph)(float value, int color);                                          /* 68 */
    int         (*FS_LoadFile)(const char *name, void **buf);                                   /* 69 */
    void        (*FS_FreeFile)(void *buf);                                                      /* 70 */
    char        *(*FS_Userdir)(void);                                                           /* 71 */
    void        (*FS_CreatePath)(char *path);                                                   /* 72 */
    void        *(*Sys_LoadGameDll)(const char *name, void **hinst, uint32_t chk);              /* 73 */
    void        (*Sys_UnloadGameDll)(const char *name, void **hinst);                           /* 74 */
    void        (*ClearPersistantEffects)(void);                                                /* 75 */
    void        *PersistantEffects;                                                             /* 76 */
} h2_game_import_t;

_Static_assert(offsetof(h2_game_import_t, configstring) == 15 * sizeof(void *), "gi.configstring slot 15");
_Static_assert(offsetof(h2_game_import_t, trace) == 25 * sizeof(void *), "gi.trace slot 25");
_Static_assert(offsetof(h2_game_import_t, Pmove) == 34 * sizeof(void *), "gi.Pmove slot 34");
_Static_assert(offsetof(h2_game_import_t, multicast) == 40 * sizeof(void *), "gi.multicast slot 40");
_Static_assert(offsetof(h2_game_import_t, WriteByte) == 43 * sizeof(void *), "gi.WriteByte slot 43");
_Static_assert(offsetof(h2_game_import_t, CreateEffect) == 51 * sizeof(void *), "gi.CreateEffect slot 51");
_Static_assert(offsetof(h2_game_import_t, CreatePersistantEffect) == 55 * sizeof(void *), "gi.CreatePersistantEffect slot 55");
_Static_assert(offsetof(h2_game_import_t, TagMalloc) == 57 * sizeof(void *), "gi.TagMalloc slot 57");
_Static_assert(offsetof(h2_game_import_t, cvar) == 60 * sizeof(void *), "gi.cvar slot 60");
_Static_assert(offsetof(h2_game_import_t, argc) == 64 * sizeof(void *), "gi.argc slot 64");
_Static_assert(offsetof(h2_game_import_t, FS_LoadFile) == 69 * sizeof(void *), "gi.FS_LoadFile slot 69");
_Static_assert(offsetof(h2_game_import_t, Sys_LoadGameDll) == 73 * sizeof(void *), "gi.Sys_LoadGameDll slot 73");
_Static_assert(offsetof(h2_game_import_t, Sys_UnloadGameDll) == 74 * sizeof(void *), "gi.Sys_UnloadGameDll slot 74");
_Static_assert(offsetof(h2_game_import_t, ClearPersistantEffects) == 75 * sizeof(void *), "gi.ClearPersistantEffects slot 75");
_Static_assert(offsetof(h2_game_import_t, PersistantEffects) == 76 * sizeof(void *), "gi.PersistantEffects slot 76");

/* -------------------------------------------------------------------------
 * 25-field Heretic II game_export_t
 * ------------------------------------------------------------------------- */
typedef struct h2_game_export_s {
    int32_t     apiversion;                                                                     /* 00 */
    int32_t     num_persistant_effects;                                                         /* 01 */
    void        *PersistantEffects;                                                             /* 02 */
    void        *reserved_data;                                                                 /* 03 */

    void        (*Init)(void);                                                                  /* 04 */
    void        (*Shutdown)(void);                                                              /* 05 */
    void        (*SpawnEntities)(const char *mapname, const char *entstring,
                                 const char *spawnpoint);                                       /* 06 */
    void        (*ConstructEntities)(void);                                                     /* 07 */
    void        (*CheckCoopTimeout)(int been_here_before);                                      /* 08 */
    void        (*WriteGame)(const char *filename, int autosave);                               /* 09 */
    void        (*ReadGame)(const char *filename);                                              /* 10 */
    void        (*WriteLevel)(const char *filename);                                            /* 11 */
    void        (*ReadLevel)(const char *filename);                                             /* 12 */
    int         (*ClientConnect)(h2_edict_t *ent, char *userinfo);                              /* 13 */
    void        (*ClientBegin)(h2_edict_t *ent);                                                /* 14 */
    void        (*ClientUserinfoChanged)(h2_edict_t *ent, char *userinfo);                      /* 15 */
    void        (*ClientDisconnect)(h2_edict_t *ent);                                           /* 16 */
    void        (*ClientCommand)(h2_edict_t *ent);                                              /* 17 */
    void        (*ClientThink)(h2_edict_t *ent, h2_usercmd_t *cmd);                             /* 18 */
    void        (*RunFrame)(void);                                                              /* 19 */
    void        (*ServerCommand)(void);                                                         /* 20 */

    h2_edict_t  *edicts;                                                                        /* 21 */
    int32_t     edict_size;                                                                     /* 22 */
    int32_t     num_edicts;                                                                     /* 23 */
    int32_t     max_edicts;                                                                     /* 24 */
} h2_game_export_t;

typedef h2_game_export_t *(*h2_game_entry_t)(h2_game_import_t *import);

#ifdef __cplusplus
}
#endif
