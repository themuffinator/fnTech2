/*
===========================================================================
Copyright (C) 2026 fnTech2 contributors

Frozen Kingpin: Life of Crime (1999) native game module ABI (GetGameAPI v3)
POD layouts, surface/content flags, configstring offsets, entity/player
states, HUD stat indices, temp-entity/muzzleflash/event enums, and Protocol
31/32 wire constants.

This file is part of fnTech2.

fnTech2 is free software; you can redistribute it and/or modify it under the
terms of the GNU General Public License as published by the Free Software
Foundation; either version 2 of the License, or (at your option) any later
version.
===========================================================================
*/

#pragma once

#include "shared/shared.h"
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define KP_GAME_API_VERSION         3
#define KP_PORT_SERVER              31510

/* Limits */
#define KP_MAX_CLIENTS              256
#define KP_MAX_EDICTS               2048
#define KP_MAX_LIGHTSTYLES          256
#define KP_MAX_MODELS               256
#define KP_MAX_SOUNDS               384
#define KP_MAX_IMAGES               256
#define KP_MAX_ITEMS                256
#define KP_MAX_LIGHTFLARES          128
#define KP_MAX_JUNIOR_STRINGS       512
#define KP_MAX_GENERAL              512
#define KP_MAX_STATS                32
#define KP_MAX_MODEL_PARTS          8
#define KP_MAX_MODELPART_OBJECTS    8
#define KP_MAX_MODEL_DIR_LIGHTS     3
#define KP_MAX_OBJECT_BOUNDS        2048
#define KP_MAX_ENT_CLUSTERS         16
#define KP_MAXTOUCH                 32

/* Kingpin configstring layout (3104 total) */
#define KP_CS_NAME                  0
#define KP_CS_CDTRACK               1
#define KP_CS_DENSITY               2
#define KP_CS_FOGVAL                3
#define KP_CS_DENSITY2              4
#define KP_CS_FOGVAL2               5
#define KP_CS_SKY                   6
#define KP_CS_STATUSBAR             7
#define KP_CS_SERVER_VERSION        29
#define KP_CS_MAXCLIENTS            30
#define KP_CS_MAPCHECKSUM           31
#define KP_CS_MODELS                32
#define KP_CS_SOUNDS                (KP_CS_MODELS + KP_MAX_MODELS)           /* 288 */
#define KP_CS_IMAGES                (KP_CS_SOUNDS + KP_MAX_SOUNDS)           /* 672 */
#define KP_CS_MODELSKINS            (KP_CS_IMAGES + KP_MAX_IMAGES)           /* 928 */
#define KP_CS_LIGHTS                (KP_CS_MODELSKINS + KP_MAX_MODELS)       /* 1184 */
#define KP_CS_ITEMS                 (KP_CS_LIGHTS + KP_MAX_LIGHTSTYLES)      /* 1440 */
#define KP_CS_PLAYERSKINS           (KP_CS_ITEMS + KP_MAX_ITEMS)             /* 1696 */
#define KP_CS_LIGHTFLARES           (KP_CS_PLAYERSKINS + KP_MAX_CLIENTS)     /* 1952 */
#define KP_CS_JUNIORS               (KP_CS_LIGHTFLARES + KP_MAX_LIGHTFLARES) /* 2080 */
#define KP_CS_GENERAL               (KP_CS_JUNIORS + KP_MAX_JUNIOR_STRINGS)  /* 2592 */
#define KP_MAX_CONFIGSTRINGS        (KP_CS_GENERAL + KP_MAX_GENERAL)         /* 3104 */

/* Kingpin svflags / contents / surface flags */
#define KP_SVF_NOCLIENT             0x00000001
#define KP_SVF_DEADMONSTER          0x00000002
#define KP_SVF_MONSTER              0x00000004
#define KP_SVF_PROP                 0x00000008
#define KP_SVF_ENGINE_MASK          (KP_SVF_NOCLIENT | KP_SVF_DEADMONSTER | KP_SVF_MONSTER)

#define KP_CONTENTS_ALPHA           128

#define KP_SURF_BURNT               0x00000100u
#define KP_SURF_SPECULAR            0x00000400u
#define KP_SURF_DIFFUSE             0x00000800u
#define KP_SURF_ALPHA               0x00001000u
#define KP_SURF_WATER               0x00080000u
#define KP_SURF_CONCRETE            0x00100000u
#define KP_SURF_FABRIC              0x00200000u
#define KP_SURF_GRAVEL              0x00400000u
#define KP_SURF_METAL               0x00800000u
#define KP_SURF_METAL_L             0x01000000u
#define KP_SURF_SNOW                0x02000000u
#define KP_SURF_TILE                0x04000000u
#define KP_SURF_WOOD                0x08000000u
#define KP_SURF_REFLECT_FAKE        0x10000000u
#define KP_SURF_REFLECT_LIGHT       0x20000000u

/* Kingpin buttons */
#define KP_BUTTON_ATTACK            1
#define KP_BUTTON_USE               2
#define KP_BUTTON_ACTIVATE          4
#define KP_BUTTON_ANY               128

/* Kingpin effects & renderfx / renderfx2 */
#define KP_EF_FLASHLIGHT            0x00200000
#define KP_EF_REFL                  0x04000000
#define KP_EF_FLAMETHROWER          0x08000000
#define KP_EF_ANIM_ALLFAST_NEW      0x10000000

#define KP_RF_REFL_MAP              (1 << 13)
#define KP_RF_FACING                (1 << 14)
#define KP_RF_FACINGUP              (1 << 15)
#define KP_RF_DIMLIGHT              (1 << 16)

#define KP_RF2_FLAMESHOOTER         (1 << 0)
#define KP_RF2_FLAMESHOOTER_MOD     (1 << 1)
#define KP_RF2_MODULUS_FRAME        (1 << 2)
#define KP_RF2_ONLY_PARENTAL_LOCKED (1 << 5)
#define KP_RF2_SCALE50              (1 << 6)
#define KP_RF2_SCALE25              (1 << 7)
#define KP_RF2_MONEYBAG             (1 << 8)
#define KP_RF2_SURF_ALPHA           (1 << 9)
#define KP_RF2_DIR_LIGHTS           (1 << 10)
#define KP_RF2_FLAMETHROWER         (1 << 11)
#define KP_RF2_PASSALPHA            (1 << 12)
#define KP_RF2_NOSHADOW             (1 << 13)
#define KP_RF2_BEAM2                (1 << 14)
#define KP_RF2_PASSLIGHT            (1 << 15)

/* Kingpin player_state_t->rdflags */
#define KP_RDF_PAUSED               4
#define KP_RDF_NOLERP               8
#define KP_RDF_SKINPLUS             16
#define KP_RDF_SKINPLUSPLUS         32
#define KP_RDF_NOWORLDMODELALPHA    64
#define KP_RDF_ENGINE_MASK          (RDF_UNDERWATER | RDF_NOWORLDMODEL)

/* Kingpin pmtype_t */
typedef enum {
    KP_PM_NORMAL = 0,
    KP_PM_NORMAL_WITH_JETPACK,
    KP_PM_HOVERCAR,
    KP_PM_HOVERCAR_GROUND,
    KP_PM_BIKE,
    KP_PM_CAR,
    KP_PM_SPECTATOR,
    KP_PM_DEAD,
    KP_PM_GIB,
    KP_PM_FREEZE
} kp_pmtype_t;

#define KP_PMF_CHASECAM             128

/* Kingpin player_state_t->stats[] indices */
enum {
    KP_STAT_CASH_PICKUP         = 0,
    KP_STAT_HEALTH              = 1,
    KP_STAT_AMMO_ICON           = 2,
    KP_STAT_AMMO                = 3,
    KP_STAT_ARMOR1              = 4,
    KP_STAT_ARMOR2              = 5,
    KP_STAT_ARMOR3              = 6,
    KP_STAT_PICKUP_ICON         = 7,
    KP_STAT_PICKUP_STRING       = 8,
    KP_STAT_ENDPIC              = 9,
    KP_STAT_TIMER               = 10,
    KP_STAT_HELPICON            = 11,
    KP_STAT_SELECTED_ITEM       = 12,
    KP_STAT_LAYOUTS             = 13,
    KP_STAT_FRAGS               = 14,
    KP_STAT_FLASHES             = 15,
    KP_STAT_CASH                = 16,
    KP_STAT_PICKUP_COUNT        = 17,
    KP_STAT_CLIP                = 18,
    KP_STAT_CLIP_ICON           = 19,
    KP_STAT_HUD_INV             = 20,
    KP_STAT_HUD_ENEMY_TALK      = 21,
    KP_STAT_BAGCASH             = 21,
    KP_STAT_HUD_SELF_TALK       = 22,
    KP_STAT_DEPOSITED           = 22,
    KP_STAT_HUD_ENEMY_TALK_TIME = 23,
    KP_STAT_HUD_SELF_TALK_TIME  = 24,
    KP_STAT_FORCE_HUD           = 25,
    KP_STAT_HUD_HIRE1           = 26,
    KP_STAT_TEAM1_SCORE         = 26,
    KP_STAT_HUD_HIRE2           = 27,
    KP_STAT_TEAM2_SCORE         = 27,
    KP_STAT_HUD_HIRE1_CMD       = 28,
    KP_STAT_TEAM1_FLASH         = 28,
    KP_STAT_HUD_HIRE2_CMD       = 29,
    KP_STAT_TEAM2_FLASH         = 29,
    KP_STAT_HIDE_HUD            = 30,
    KP_STAT_SWITCH_CAMERA       = 31
};

/* Kingpin entity events */
typedef enum {
    KP_EV_NONE = 0,
    KP_EV_ITEM_RESPAWN,
    KP_EV_FOOTSTEP0,
    KP_EV_FOOTSTEP1,
    KP_EV_FOOTSTEP2,
    KP_EV_FOOTSTEP3,
    KP_EV_FOOTSTEP4,
    KP_EV_FOOTSTEP5,
    KP_EV_FOOTSTEP6,
    KP_EV_FOOTSTEP7,
    KP_EV_FOOTSTEP8,
    KP_EV_FALLSHORT0,
    KP_EV_FALLSHORT1,
    KP_EV_FALLSHORT2,
    KP_EV_FALLSHORT3,
    KP_EV_FALLSHORT4,
    KP_EV_FALLSHORT5,
    KP_EV_FALLSHORT6,
    KP_EV_FALLSHORT7,
    KP_EV_FALLSHORT8,
    KP_EV_FALL,
    KP_EV_FALLFAR,
    KP_EV_PLAYER_TELEPORT,
    KP_EV_OTHER_TELEPORT
} kp_entity_event_t;

/* Kingpin temp entity events */
typedef enum {
    KP_TE_GUNSHOT = 0,
    KP_TE_GUNSHOT_VISIBLE,
    KP_TE_BLOOD,
    KP_TE_BLASTER,
    KP_TE_RAILTRAIL,
    KP_TE_SHOTGUN,
    KP_TE_EXPLOSION1,
    KP_TE_EXPLOSION2,
    KP_TE_ROCKET_EXPLOSION,
    KP_TE_GRENADE_EXPLOSION,
    KP_TE_METAL_SPARKS,
    KP_TE_SPARKS,
    KP_TE_SPLASH,
    KP_TE_BUBBLETRAIL,
    KP_TE_SCREEN_SPARKS,
    KP_TE_SHIELD_SPARKS,
    KP_TE_BULLET_SPARKS,
    KP_TE_LASER_SPARKS,
    KP_TE_PARASITE_ATTACK,
    KP_TE_ROCKET_EXPLOSION_WATER,
    KP_TE_GRENADE_EXPLOSION_WATER,
    KP_TE_MEDIC_CABLE_ATTACK,
    KP_TE_BFG_EXPLOSION,
    KP_TE_BFG_BIGEXPLOSION,
    KP_TE_BOSSTPORT,
    KP_TE_BFG_LASER,
    KP_TE_GRAPPLE_CABLE,
    KP_TE_WELDING_SPARKS,
    KP_TE_GREENBLOOD,
    KP_TE_BLUEHYPERBLASTER,
    KP_TE_PLASMA_EXPLOSION,
    KP_TE_TUNNEL_SPARKS,
    KP_TE_SFXFIRE,
    KP_TE_SFXSMOKE,
    KP_TE_SFXFIREGO,
    KP_TE_SUN_FLARE,
    KP_TE_GUN_FLARE,
    KP_TE_SNOW,
    KP_TE_RAIN,
    KP_TE_LIGHT_FLARE,
    KP_TE_BLOOD_DRIP,
    KP_TE_BLOOD_SPLAT,
    KP_TE_BLOOD_POOL,
    KP_TE_SURFACE_SPRITE_ENTITY,
    KP_TE_BURN_TO_A_CRISP,
    KP_TE_CONCUSSION_EXPLOSION,
    KP_TE_CONCUSSION_EXPLOSION_WATER,
    KP_TE_EXPLOSION1B,
    KP_TE_IMPACT,
    KP_TE_EXPLOSION1C,
    KP_TE_SFXSTEAM,
    KP_TE_SFXSMOKE2,
    KP_TE_IMPACT_CONCUSSION,
    KP_TE_ART_BURN,
    KP_TE_FOG_BRUSH,
    KP_TE_GIBS,
    KP_TE_CONCUSSION_EXPLOSION_BIG,
    KP_TE_BARMACHINGUN,
    KP_TE_SFXFIRET
} kp_temp_event_t;

/* Kingpin muzzle flashes */
enum {
    KP_MZ_PISTOL            = 19,
    KP_MZ_BLACKJACK_SWING   = 20,
    KP_MZ_BLACKJACK_HIT     = 21,
    KP_MZ_SPISTOL           = 22,
    KP_MZ_PISTOL_DAMAGE_MOD = 23,
    KP_MZ_CROWBAR_SWING     = 24,
    KP_MZ_CROWBAR_HIT       = 25,
    KP_MZ_BARMACHINEGUN     = 26,
    KP_MZ_BARMACHINEGUN2    = 27,
    KP_MZ3_LEADHIT_METAL    = 1
};

/* Kingpin lightflare types */
enum {
    KP_FLARE_NORMAL = 0,
    KP_FLARE_SUN    = 1,
    KP_FLARE_AMBER  = 2,
    KP_FLARE_RED    = 3,
    KP_FLARE_BLUE   = 4,
    KP_FLARE_GREEN  = 5
};

/* Kingpin server-to-client svc opcodes (Protocol 31/32) */
typedef enum {
    KP_SVC_BAD = 0,
    KP_SVC_MUZZLEFLASH,
    KP_SVC_MUZZLEFLASH2,
    KP_SVC_MUZZLEFLASH3,
    KP_SVC_TEMP_ENTITY,
    KP_SVC_LAYOUT,
    KP_SVC_INVENTORY,
    KP_SVC_HUD,
    KP_SVC_NOP,
    KP_SVC_DISCONNECT,
    KP_SVC_RECONNECT,
    KP_SVC_SOUND,
    KP_SVC_PRINT,
    KP_SVC_STUFFTEXT,
    KP_SVC_SERVERDATA,
    KP_SVC_CONFIGSTRING,
    KP_SVC_SPAWNBASELINE,
    KP_SVC_CENTERPRINT,
    KP_SVC_DOWNLOAD,
    KP_SVC_PLAYERINFO,
    KP_SVC_PACKETENTITIES,
    KP_SVC_DELTAPACKETENTITIES,
    KP_SVC_FRAME,
    KP_SVC_CONFIGSTRING_POINTER,
    KP_SVC_PUSHDOWNLOAD
} kp_svc_ops_t;

/* Kingpin Protocol 31/32 entity delta bits */
#define KP_U_ORIGIN1        BIT(0)
#define KP_U_ORIGIN2        BIT(1)
#define KP_U_ANGLE2         BIT(2)
#define KP_U_ANGLE3         BIT(3)
#define KP_U_FRAME8         BIT(4)
#define KP_U_ORIGINDELTA    BIT(5)
#define KP_U_REMOVE         BIT(6)
#define KP_U_MOREBITS1      BIT(7)

#define KP_U_NUMBER16       BIT(8)
#define KP_U_ORIGIN3        BIT(9)
#define KP_U_ANGLE1         BIT(10)
#define KP_U_MODEL          BIT(11)
#define KP_U_RENDERFX8      BIT(12)
#define KP_U_EVENT          BIT(13)
#define KP_U_EFFECTS8       BIT(14)
#define KP_U_MOREBITS2      BIT(15)

#define KP_U_SKIN8          BIT(16)
#define KP_U_FRAME16        BIT(17)
#define KP_U_RENDERFX16     BIT(18)
#define KP_U_EFFECTS16      BIT(19)
#define KP_U_SOUND16        BIT(20)
#define KP_U_PART3MODEL     BIT(21)
#define KP_U_MOREBITS3      BIT(23)

#define KP_U_OLDORIGIN      BIT(24)
#define KP_U_SKIN16         BIT(25)
#define KP_U_SOUND          BIT(26)
#define KP_U_SOLID          BIT(27)
#define KP_U_NUMPARTS       BIT(28)
#define KP_U_MODELPARTS     BIT(29)
#define KP_U_MODELLIGHT     BIT(30)
#define KP_U_SCALE          BIT(31)

/* Kingpin Protocol 31/32 playerstate delta bits */
#define KP_PS_M_TYPE            BIT(0)
#define KP_PS_M_ORIGIN          BIT(1)
#define KP_PS_M_VELOCITY        BIT(2)
#define KP_PS_M_TIME            BIT(3)
#define KP_PS_M_FLAGS           BIT(4)
#define KP_PS_M_GRAVITY         BIT(5)
#define KP_PS_M_DELTA_ANGLES    BIT(6)
#define KP_PS_M_RUNSCALE        BIT(7)
#define KP_PS_VIEWOFFSET        BIT(8)
#define KP_PS_VIEWANGLES        BIT(9)
#define KP_PS_KICKANGLES        BIT(10)
#define KP_PS_BLEND             BIT(11)
#define KP_PS_FOV               BIT(12)
#define KP_PS_WEAPONINDEX       BIT(13)
#define KP_PS_WEAPONFRAME       BIT(14)
#define KP_PS_RDFLAGS           BIT(15)

/* Kingpin svc_sound flags */
#define KP_SND_VOLUME           BIT(0)
#define KP_SND_ATTENUATION      BIT(1)
#define KP_SND_POS              BIT(2)
#define KP_SND_ENT              BIT(3)
#define KP_SND_OFFSET           BIT(4)
#define KP_SND_INDEX16          BIT(5)
#define KP_SND_PITCH            BIT(6)

/*
 * Frozen Kingpin native-module ABI structures (32-bit x86 retail gamex86.dll).
 * Never mix these types with engine-internal types; marshal at the proxy boundary.
 */

typedef int32_t kp_qboolean_t;

typedef struct kp_cvar_s {
    char            *name;
    char            *string;
    char            *latched_string;
    int32_t         flags;
    kp_qboolean_t   modified;
    float           value;
    struct kp_cvar_s *next;
} kp_cvar_t;

typedef struct {
    vec3_t          normal;
    float           dist;
    uint8_t         type;
    uint8_t         signbits;
    uint8_t         pad[2];
    int32_t         spec_updateframe;
    int32_t         spec_updateframe_backface;
    uint8_t         spec_render;
    uint8_t         spec_render_back;
    uint8_t         spec_pad[2];
} kp_cplane_t;

typedef struct {
    char            name[16];
    int32_t         flags;
    int32_t         value;
} kp_csurface_t;

typedef struct kp_edict_s kp_edict_t;
typedef struct kp_gclient_s kp_gclient_t;

typedef struct {
    kp_qboolean_t   allsolid;
    kp_qboolean_t   startsolid;
    float           fraction;
    vec3_t          endpos;
    kp_cplane_t     plane;
    kp_csurface_t   *surface;
    int32_t         contents;
    kp_edict_t      *ent;
} kp_trace_t;

typedef struct {
    int32_t         pm_type;
    int16_t         origin[3];
    int16_t         velocity[3];
    uint8_t         pm_flags;
    uint8_t         pm_time;
    int16_t         gravity;
    int16_t         delta_angles[3];
    uint8_t         runscale;
    uint8_t         pad[1];
} kp_pmove_state_t;

typedef struct {
    uint8_t         msec;
    uint8_t         buttons;
    int16_t         angles[3];
    int16_t         forwardmove;
    int16_t         sidemove;
    int16_t         upmove;
    uint8_t         impulse;
    uint8_t         lightlevel;
} kp_usercmd_t;

typedef struct {
    kp_pmove_state_t s;
    kp_usercmd_t    cmd;
    kp_qboolean_t   snapinitial;

    int32_t         numtouch;
    kp_edict_t      *touchents[KP_MAXTOUCH];

    vec3_t          viewangles;
    float           viewheight;

    vec3_t          mins;
    vec3_t          maxs;

    kp_edict_t      *groundentity;
    int32_t         watertype;
    int32_t         waterlevel;

    kp_trace_t      (*trace)(vec3_t start, vec3_t mins, vec3_t maxs, vec3_t end);
    int32_t         (*pointcontents)(vec3_t point);

    int32_t         footsteptype;
    int32_t         wall_collision;
} kp_pmove_t;

typedef struct {
    int32_t         modelindex;
    uint8_t         invisible_objects;
    uint8_t         skinnum[KP_MAX_MODELPART_OBJECTS];
    int32_t         object_bounds[KP_MAX_MODELPART_OBJECTS];
    char            *objectbounds_filename;
    int32_t         baseskin;
    uint8_t         hitpoints[KP_MAX_MODELPART_OBJECTS];
    uint8_t         hit_scale[KP_MAX_MODELPART_OBJECTS];
} kp_model_part_t;

typedef struct {
    int32_t         light_indexes[KP_MAX_MODEL_DIR_LIGHTS];
    vec3_t          light_vecs[KP_MAX_MODEL_DIR_LIGHTS];
    vec3_t          light_colors[KP_MAX_MODEL_DIR_LIGHTS];
    float           light_intensities[KP_MAX_MODEL_DIR_LIGHTS];
    uint8_t         light_styles[KP_MAX_MODEL_DIR_LIGHTS];
    int32_t         num_dir_lights;
    vec3_t          light_orgs[KP_MAX_MODEL_DIR_LIGHTS];
} kp_model_lighting_t;

typedef struct {
    int32_t         number;

    vec3_t          origin;
    vec3_t          angles;
    vec3_t          old_origin;
    int32_t         modelindex;
    int32_t         frame;
    int32_t         skinnum;
    int32_t         effects;
    int32_t         renderfx;
    int32_t         solid;
    int32_t         sound;
    int32_t         event;

    int32_t         renderfx2;

    int32_t         num_parts;
    kp_model_part_t model_parts[KP_MAX_MODEL_PARTS];

    kp_model_lighting_t model_lighting;

    vec3_t          last_lighting_update_pos;
    vec3_t          last_lighting_vec_update_pos;

    void            *flamejunc_head;
    void            *flamejunc_head2;
    int32_t         last_time;
    int32_t         prev_last_time;
    uint8_t         broken_flag;

    float           alpha;
    float           scale;
} kp_entity_state_t;

typedef struct {
    kp_pmove_state_t pmove;

    vec3_t          viewangles;
    vec3_t          viewoffset;
    vec3_t          kick_angles;

    vec3_t          gunangles;
    vec3_t          gunoffset;
    int32_t         gunindex;
    int32_t         gunframe;

    float           blend[4];
    float           fov;
    int32_t         rdflags;

    int16_t         stats[KP_MAX_STATS];

    int32_t         num_parts;
    kp_model_part_t model_parts[KP_MAX_MODEL_PARTS];

    int32_t         weapon_usage;
} kp_player_state_t;

typedef struct kp_link_s {
    struct kp_link_s *prev;
    struct kp_link_s *next;
} kp_link_t;

struct kp_gclient_s {
    kp_player_state_t ps;
    int32_t         ping;
};

struct kp_edict_s {
    kp_entity_state_t s;
    kp_gclient_t    *client;
    kp_qboolean_t   inuse;
    int32_t         linkcount;

    kp_link_t       area;

    int32_t         num_clusters;
    int32_t         clusternums[KP_MAX_ENT_CLUSTERS];
    int32_t         headnode;
    int32_t         areanum;
    int32_t         areanum2;

    int32_t         svflags;
    vec3_t          mins;
    vec3_t          maxs;
    vec3_t          absmin;
    vec3_t          absmax;
    vec3_t          size;
    int32_t         solid;
    int32_t         clipmask;
    kp_edict_t      *owner;

    float           voice_pitch;
};

/*
 * 1999 Kingpin Demo entity_state_t / edict_t ABI layouts (observed against
 * official 1999 Kingpin Demo main/gamex86.dll):
 *   - Retains Q2 modelindex2/3/4 (+12 bytes before frame..model_parts).
 *   - model_parts[0..7] retains identical 72-byte kp_model_part_t stride.
 *   - Tail after model_lighting is 16 bytes shorter (total 844 bytes vs Retail 848).
 *   - edict_t omits voice_pitch (total 1020 bytes vs Retail 1028).
 */
typedef struct {
    int32_t         number;

    vec3_t          origin;
    vec3_t          angles;
    vec3_t          old_origin;
    int32_t         modelindex;
    int32_t         modelindex2;
    int32_t         modelindex3;
    int32_t         modelindex4;
    int32_t         frame;
    int32_t         skinnum;
    int32_t         effects;
    int32_t         renderfx;
    int32_t         solid;
    int32_t         sound;
    int32_t         event;

    int32_t         renderfx2;

    int32_t         num_parts;
    kp_model_part_t model_parts[KP_MAX_MODEL_PARTS];

    kp_model_lighting_t model_lighting;

    vec3_t          last_lighting_update_pos;
    vec3_t          last_lighting_vec_update_pos;
    void            *flamejunc_head;
    float           alpha;
    float           scale;
} kp_entity_state_demo_t;

typedef struct kp_edict_demo_s {
    kp_entity_state_demo_t s;
    kp_gclient_t    *client;
    kp_qboolean_t   inuse;
    int32_t         linkcount;

    kp_link_t       area;

    int32_t         num_clusters;
    int32_t         clusternums[KP_MAX_ENT_CLUSTERS];
    int32_t         headnode;
    int32_t         areanum;
    int32_t         areanum2;

    int32_t         svflags;
    vec3_t          mins;
    vec3_t          maxs;
    vec3_t          absmin;
    vec3_t          absmax;
    vec3_t          size;
    int32_t         solid;
    int32_t         clipmask;
    struct kp_edict_demo_s *owner;
} kp_edict_demo_t;

typedef struct {
    void        (*bprintf)(int32_t printlevel, const char *fmt, ...);
    void        (*dprintf)(const char *fmt, ...);
    void        (*cprintf)(kp_edict_t *ent, int32_t printlevel, const char *fmt, ...);
    void        (*centerprintf)(kp_edict_t *ent, const char *fmt, ...);
    void        (*sound)(kp_edict_t *ent, int32_t channel, int32_t soundindex, float volume, float attenuation, float timeofs);
    void        (*positioned_sound)(vec3_t origin, kp_edict_t *ent, int32_t channel, int32_t soundindex, float volume, float attenuation, float timeofs);

    void        (*configstring)(int32_t num, const char *string);

    void        (*error)(const char *fmt, ...);

    int32_t     (*modelindex)(const char *name);
    int32_t     (*soundindex)(const char *name);
    int32_t     (*imageindex)(const char *name);

    int32_t     (*skinindex)(int32_t modelindex, const char *name);

    void        (*setmodel)(kp_edict_t *ent, const char *name);

    kp_trace_t  (*trace)(vec3_t start, vec3_t mins, vec3_t maxs, vec3_t end, kp_edict_t *passent, int32_t contentmask);
    int32_t     (*pointcontents)(vec3_t point);
    kp_qboolean_t (*inPVS)(vec3_t p1, vec3_t p2);
    kp_qboolean_t (*inPHS)(vec3_t p1, vec3_t p2);
    void        (*SetAreaPortalState)(int32_t portalnum, kp_qboolean_t open);
    kp_qboolean_t (*AreasConnected)(int32_t area1, int32_t area2);

    void        (*linkentity)(kp_edict_t *ent);
    void        (*unlinkentity)(kp_edict_t *ent);
    int32_t     (*BoxEdicts)(vec3_t mins, vec3_t maxs, kp_edict_t **list, int32_t maxcount, int32_t areatype);
    void        (*Pmove)(kp_pmove_t *pmove);

    void        (*multicast)(vec3_t origin, multicast_t to);
    void        (*unicast)(kp_edict_t *ent, kp_qboolean_t reliable);
    void        (*WriteChar)(int32_t c);
    void        (*WriteByte)(int32_t c);
    void        (*WriteShort)(int32_t c);
    void        (*WriteLong)(int32_t c);
    void        (*WriteFloat)(float f);
    void        (*WriteString)(const char *s);
    void        (*WritePosition)(vec3_t pos);
    void        (*WriteDir)(vec3_t pos);
    void        (*WriteAngle)(float f);

    void        *(*TagMalloc)(int32_t size, int32_t tag);
    void        (*TagFree)(void *block);
    void        (*FreeTags)(int32_t tag);

    void        (*ClearObjectBoundsCached)(void);
    void        (*StopRender)(void);

    kp_cvar_t   *(*cvar)(const char *var_name, const char *value, int32_t flags);
    kp_cvar_t   *(*cvar_set)(const char *var_name, const char *value);
    kp_cvar_t   *(*cvar_forceset)(const char *var_name, const char *value);

    int32_t     (*argc)(void);
    char        *(*argv)(int32_t n);
    char        *(*args)(void);

    void        (*AddCommandString)(const char *text);

    void        (*DebugGraph)(float value, int32_t color);

    void        (*GetObjectBounds)(const char *mdx_filename, kp_model_part_t *model_part);
    void        (*SaveCurrentGame)(void);
} kp_game_import_t;

typedef struct {
    int32_t         apiversion;

    void            (*Init)(void);
    void            (*Shutdown)(void);

    void            (*SpawnEntities)(const char *mapname, const char *entstring, const char *spawnpoint);

    void            (*WriteGame)(const char *filename, kp_qboolean_t autosave);
    void            (*ReadGame)(const char *filename);

    void            (*WriteLevel)(const char *filename);
    void            (*ReadLevel)(const char *filename);

    kp_qboolean_t   (*ClientConnect)(kp_edict_t *ent, char *userinfo);
    void            (*ClientBegin)(kp_edict_t *ent);
    void            (*ClientUserinfoChanged)(kp_edict_t *ent, char *userinfo);
    void            (*ClientDisconnect)(kp_edict_t *ent);
    void            (*ClientCommand)(kp_edict_t *ent);
    void            (*ClientThink)(kp_edict_t *ent, kp_usercmd_t *cmd);

    void            (*RunFrame)(void);
    void            (*ServerCommand)(void);

    int32_t         *(*GetNumObjectBounds)(void);
    void            *(*GetObjectBoundsPointer)(void);
    int32_t         (*GetNumJuniors)(void);

    kp_edict_t      *edicts;
    int32_t         edict_size;
    int32_t         num_edicts;
    int32_t         max_edicts;
} kp_game_export_t;

/* 1999 Kingpin Demo export layout: omits GetNumJuniors (edicts..max_edicts shifted up by 1 slot) */
typedef struct {
    int32_t         apiversion;

    void            (*Init)(void);
    void            (*Shutdown)(void);
    void            (*SpawnEntities)(const char *mapname, const char *entstring, const char *spawnpoint);
    void            (*WriteGame)(const char *filename, kp_qboolean_t autosave);
    void            (*ReadGame)(const char *filename);
    void            (*WriteLevel)(const char *filename);
    void            (*ReadLevel)(const char *filename);

    kp_qboolean_t   (*ClientConnect)(kp_edict_t *ent, char *userinfo);
    void            (*ClientBegin)(kp_edict_t *ent);
    void            (*ClientUserinfoChanged)(kp_edict_t *ent, char *userinfo);
    void            (*ClientDisconnect)(kp_edict_t *ent);
    void            (*ClientCommand)(kp_edict_t *ent);
    void            (*ClientThink)(kp_edict_t *ent, kp_usercmd_t *cmd);

    void            (*RunFrame)(void);
    void            (*ServerCommand)(void);

    int32_t         *(*GetNumObjectBounds)(void);
    void            *(*GetObjectBoundsPointer)(void);

    kp_edict_t      *edicts;
    int32_t         edict_size;
    int32_t         num_edicts;
    int32_t         max_edicts;
} kp_game_export_demo_t;

typedef kp_game_export_t *(*kp_get_game_api_t)(kp_game_import_t *import);

void Kingpin_Pmove(kp_pmove_t *pmove, float airaccelerate);

#if !defined(__cplusplus)
_Static_assert(sizeof(kp_cplane_t) == 32u, "kp_cplane_t must be 32 bytes");
_Static_assert(sizeof(kp_csurface_t) == 24u, "kp_csurface_t must be 24 bytes");
_Static_assert(sizeof(kp_pmove_state_t) == 28u, "kp_pmove_state_t must be 28 bytes");
_Static_assert(sizeof(kp_usercmd_t) == 16u, "kp_usercmd_t must be 16 bytes");
_Static_assert(sizeof(kp_model_lighting_t) == 140u, "kp_model_lighting_t must be 140 bytes");
#if INTPTR_MAX == INT32_MAX
_Static_assert(sizeof(kp_cvar_t) == 28u, "32-bit kp_cvar_t must be 28 bytes");
_Static_assert(sizeof(kp_trace_t) == 68u, "32-bit kp_trace_t must be 68 bytes");
_Static_assert(sizeof(kp_model_part_t) == 72u, "32-bit kp_model_part_t must be 72 bytes");
_Static_assert(sizeof(kp_entity_state_t) == 848u, "32-bit kp_entity_state_t must be 848 bytes");
_Static_assert(sizeof(kp_entity_state_demo_t) == 844u, "32-bit kp_entity_state_demo_t must be 844 bytes");
_Static_assert(offsetof(kp_entity_state_demo_t, model_parts) == 92u, "Demo model_parts offset must be 92");
_Static_assert(sizeof(kp_player_state_t) == 768u, "32-bit kp_player_state_t must be 768 bytes");
_Static_assert(sizeof(kp_edict_t) == 1028u, "32-bit kp_edict_t must be 1028 bytes");
_Static_assert(sizeof(kp_edict_demo_t) == 1020u, "32-bit kp_edict_demo_t must be 1020 bytes");
_Static_assert(offsetof(kp_edict_demo_t, inuse) == 848u, "Demo inuse offset must be 848");
_Static_assert(offsetof(kp_edict_demo_t, mins) == 948u, "Demo mins offset must be 948");
_Static_assert(offsetof(kp_edict_demo_t, solid) == 1008u, "Demo solid offset must be 1008");
_Static_assert(sizeof(kp_game_import_t) == 49u * 4u, "32-bit kp_game_import_t must be 49 pointers");
_Static_assert(sizeof(kp_game_export_t) == 92u, "32-bit kp_game_export_t must be 92 bytes");
_Static_assert(sizeof(kp_game_export_demo_t) == 88u, "32-bit kp_game_export_demo_t must be 88 bytes");
#endif
#endif

#ifdef __cplusplus
}
#endif
