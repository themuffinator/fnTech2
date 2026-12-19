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

#pragma once

#include "q1/q1_defs.h"
#include "q1/q1_bsp.h"
#include "q1/q1_progs.h"
#include "q1/h2_defs.h"
#include "q1/qw_defs.h"
#include "common/sizebuf.h"

#ifdef __cplusplus
extern "C" {
#endif

/* =========================================================================
 * HexenWorld Protocol 24 / 25 / 26 constants & limits
 * ========================================================================= */

#define HW_OLD_PROTOCOL_VERSION     24
#define HW_PROTOCOL_VERSION         25
#define HW_PROTOCOL_VERSION_EXT     26

#define HW_PORT_MASTER              26900
#define HW_PORT_CLIENT              26901
#define HW_PORT_SERVER              26950

/* Official HexenWorld hwprogs.dat CRCs (v0.09 through v0.15 / Siege) */
#define HW_PROGS_V009_CRC           27922u
#define HW_PROGS_V011_CRC           48691u
#define HW_PROGS_V012_CRC           40218u
#define HW_PROGS_V014_CRC           61593u
#define HW_PROGS_V015_CRC           25203u

#define HW_MAX_CLIENTS              32
#define HW_MAX_MODELS               512
#define HW_MAX_SOUNDS               256
#define HW_MAX_WIRE_EDICTS          512
#define HW_UPDATE_BACKUP            64
#define HW_UPDATE_MASK              (HW_UPDATE_BACKUP - 1)
#define HW_MAX_PACKET_ENTITIES      64
#define HW_MAX_MSGLEN               7500
#define HW_MAX_DATAGRAM             1400
#define HW_PACKET_HEADER            8
#define HW_MAX_INFO_STRING          196
#define HW_MAX_SERVERINFO_STRING    512
#define HW_MAX_LOCALINFO_STRING     32768
#define HW_MAX_SCOREBOARDNAME       32
#define HW_MAX_PHYSENTS             64
#define HW_MAX_MISSILES             32
#define HW_MAX_PLAYER_CLASS         6       /* Paladin..Succubus + Siege Dwarf */
#define HW_CLASS_DWARF              6

/* HexenWorld Deathmatch / Siege modes */
#define HW_DM_CAPTURE_THE_TOKEN     1
#define HW_DM_HUNTER                2
#define HW_DM_SIEGE                 3

#define HW_ST_DEFENDER              1
#define HW_ST_ATTACKER              2

/* HexenWorld hull / movement / artifact flags */
#define HW_HULL_CROUCH              4
#define HW_FL2_CROUCHED             4096
#define HW_FL_CLASS_DEPENDENT       2048
#define HW_EF_NODRAW                128

#define HW_ARTFLAG_FROZEN           (1u << 4)
#define HW_ARTFLAG_STONED           (1u << 5)
#define HW_ARTFLAG_DIVINE           (1u << 6)
#define HW_ARTFLAG_BOOTS            (1u << 7)

/* Out-of-band (connectionless) tags following 4x 0xFF header */
#define HW_S2C_CONNECTION           'j'
#define HW_A2A_PING                 'k'
#define HW_A2A_ACK                  'l'
#define HW_A2A_NACK                 'm'
#define HW_A2S_ECHO                 'e'
#define HW_A2C_PRINT                'n'
#define HW_S2M_HEARTBEAT            'a'
#define HW_A2C_CLIENT_COMMAND       'B'
#define HW_S2M_SHUTDOWN             'C'

/* Server -> Client message opcodes (HexenWorld Protocol 24/25/26) */
enum {
    HW_SVC_BAD                      = 0,
    HW_SVC_NOP                      = 1,
    HW_SVC_DISCONNECT               = 2,
    HW_SVC_UPDATESTAT               = 3,
    HW_SVC_VERSION                  = 4,
    HW_SVC_SETVIEW                  = 5,
    HW_SVC_SOUND                    = 6,
    HW_SVC_TIME                     = 7,
    HW_SVC_PRINT                    = 8,
    HW_SVC_STUFFTEXT                = 9,
    HW_SVC_SETANGLE                 = 10,
    HW_SVC_SERVERDATA               = 11,
    HW_SVC_LIGHTSTYLE               = 12,
    HW_SVC_UPDATENAME               = 13,
    HW_SVC_UPDATEFRAGS              = 14,
    HW_SVC_CLIENTDATA               = 15,
    HW_SVC_STOPSOUND                = 16,
    HW_SVC_UPDATECOLORS             = 17,
    HW_SVC_PARTICLE                 = 18,
    HW_SVC_DAMAGE                   = 19,
    HW_SVC_SPAWNSTATIC              = 20,
    HW_SVC_SPAWNBINARY              = 21,
    HW_SVC_SPAWNBASELINE            = 22,
    HW_SVC_TEMP_ENTITY              = 23,
    HW_SVC_SETPAUSE                 = 24,
    HW_SVC_SIGNONNUM                = 25,
    HW_SVC_CENTERPRINT              = 26,
    HW_SVC_KILLEDMONSTER            = 27,
    HW_SVC_FOUNDSECRET              = 28,
    HW_SVC_SPAWNSTATICSOUND         = 29,
    HW_SVC_INTERMISSION             = 30,
    HW_SVC_FINALE                   = 31,
    HW_SVC_CDTRACK                  = 32,
    HW_SVC_SELLSCREEN               = 33,
    HW_SVC_SMALLKICK                = 34,
    HW_SVC_BIGKICK                  = 35,
    HW_SVC_UPDATEPING               = 36,
    HW_SVC_UPDATEENTERTIME          = 37,
    HW_SVC_UPDATESTATLONG           = 38,
    HW_SVC_MUZZLEFLASH              = 39,
    HW_SVC_UPDATEUSERINFO           = 40,
    HW_SVC_DOWNLOAD                 = 41,
    HW_SVC_PLAYERINFO               = 42,
    HW_SVC_NAILS                    = 43,   /* Overloaded for packed ravens */
    HW_SVC_CHOKECOUNT               = 44,
    HW_SVC_MODELLIST                = 45,
    HW_SVC_SOUNDLIST                = 46,
    HW_SVC_PACKETENTITIES           = 47,
    HW_SVC_DELTAPACKETENTITIES      = 48,
    HW_SVC_MAXSPEED                 = 49,
    HW_SVC_ENTGRAVITY               = 50,

    /* HexenWorld extensions (51..83) */
    HW_SVC_PLAQUE                   = 51,
    HW_SVC_PARTICLE_EXPLOSION       = 52,
    HW_SVC_SET_VIEW_TINT            = 53,
    HW_SVC_START_EFFECT             = 54,
    HW_SVC_END_EFFECT               = 55,
    HW_SVC_SET_VIEW_FLAGS           = 56,
    HW_SVC_CLEAR_VIEW_FLAGS         = 57,
    HW_SVC_UPDATE_INV               = 58,
    HW_SVC_PARTICLE2                = 59,
    HW_SVC_PARTICLE3                = 60,
    HW_SVC_PARTICLE4                = 61,
    HW_SVC_TURN_EFFECT              = 62,
    HW_SVC_UPDATE_EFFECT            = 63,
    HW_SVC_MULTIEFFECT              = 64,
    HW_SVC_MIDI_NAME                = 65,
    HW_SVC_RAINEFFECT               = 66,
    HW_SVC_PACKMISSILE              = 67,
    HW_SVC_INDEXED_PRINT            = 68,
    HW_SVC_TARGETUPDATE             = 69,
    HW_SVC_NAME_PRINT               = 70,
    HW_SVC_SOUND_UPDATE_POS         = 71,
    HW_SVC_UPDATE_PIV               = 72,
    HW_SVC_PLAYER_SOUND             = 73,
    HW_SVC_UPDATEPCLASS             = 74,
    HW_SVC_UPDATEDMINFO             = 75,
    HW_SVC_UPDATESIEGEINFO          = 76,
    HW_SVC_UPDATESIEGETEAM          = 77,
    HW_SVC_UPDATESIEGELOSSES        = 78,
    HW_SVC_HASKEY                   = 79,
    HW_SVC_NONEHASKEY               = 80,
    HW_SVC_ISDOC                    = 81,
    HW_SVC_NODOC                    = 82,
    HW_SVC_PLAYERSKIPPED            = 83,
};

/* Client -> Server message opcodes */
enum {
    HW_CLC_BAD                      = 0,
    HW_CLC_NOP                      = 1,
    HW_CLC_MOVE                     = 3,    /* 3x HW_MSG_WriteUsercmd (no CRC/pl) */
    HW_CLC_STRINGCMD                = 4,
    HW_CLC_DELTA                    = 5,
    HW_CLC_TMOVE                    = 6,    /* spectator teleport [coord3] */
    HW_CLC_INV_SELECT               = 7,    /* [byte] inventory */
    HW_CLC_GET_EFFECT               = 8,    /* [byte] effect_idx */
};

/* svc_playerinfo 16-bit flags */
#define HW_PF_MSEC                  (1u << 0)
#define HW_PF_COMMAND               (1u << 1)
#define HW_PF_VELOCITY1             (1u << 2)
#define HW_PF_VELOCITY2             (1u << 3)
#define HW_PF_VELOCITY3             (1u << 4)
#define HW_PF_MODEL                 (1u << 5)
#define HW_PF_SKINNUM               (1u << 6)
#define HW_PF_EFFECTS               (1u << 7)
#define HW_PF_WEAPONFRAME           (1u << 8)
#define HW_PF_DEAD                  (1u << 9)
#define HW_PF_CROUCH                (1u << 10)
#define HW_PF_EFFECTS2              (1u << 11)
#define HW_PF_DRAWFLAGS             (1u << 12)
#define HW_PF_SCALE                 (1u << 13)
#define HW_PF_ABSLIGHT              (1u << 14)
#define HW_PF_SOUND                 (1u << 15)

/* HexenWorld usercmd_t bits */
#define HW_CM_ANGLE1                (1u << 0)
#define HW_CM_ANGLE3                (1u << 1)
#define HW_CM_FORWARD               (1u << 2)
#define HW_CM_SIDE                  (1u << 3)
#define HW_CM_UP                    (1u << 4)
#define HW_CM_BUTTONS               (1u << 5)
#define HW_CM_IMPULSE               (1u << 6)
#define HW_CM_MSEC                  (1u << 7)

/* Packet-entity 3-byte delta bits */
/* Word 1 (bits 0..8 = entnum, bits 9..15 = flags) */
#define HW_U_ORIGIN1                (1u << 9)
#define HW_U_ORIGIN2                (1u << 10)
#define HW_U_ORIGIN3                (1u << 11)
#define HW_U_ANGLE2                 (1u << 12)
#define HW_U_FRAME                  (1u << 13)
#define HW_U_REMOVE                 (1u << 14)
#define HW_U_MOREBITS               (1u << 15)
/* Byte 2 (bits 0..7 when HW_U_MOREBITS is set) */
#define HW_U_ANGLE1                 (1u << 0)
#define HW_U_ANGLE3                 (1u << 1)
#define HW_U_SCALE                  (1u << 2)
#define HW_U_COLORMAP               (1u << 3)
#define HW_U_SKIN                   (1u << 4)
#define HW_U_EFFECTS                (1u << 5)
#define HW_U_MODEL16                (1u << 6)
#define HW_U_MOREBITS2              (1u << 7)
/* Byte 3 (bits 16..23 when HW_U_MOREBITS2 is set) */
#define HW_U_MODEL                  (1u << 16)
#define HW_U_SOUND                  (1u << 17)
#define HW_U_DRAWFLAGS              (1u << 18)
#define HW_U_ABSLIGHT               (1u << 19)

/* svc_sound header flags */
#define HW_SND_VOLUME               (1u << 15)
#define HW_SND_ATTENUATION          (1u << 14)
#define HW_SND_OVERFLOW             (1u << 13)

/* Print levels (0..4) */
enum {
    HW_PRINT_LOW                    = 0,
    HW_PRINT_MEDIUM                 = 1,
    HW_PRINT_HIGH                   = 2,
    HW_PRINT_CHAT                   = 3,
    HW_PRINT_SOUND                  = 4,    /* taunt/taunt%03d.wav */
};

/* svc_update_inv bitmasks (exact HexenWorld SC1_* / SC2_*) */
#define HW_SC1_HEALTH               (1u << 0)
#define HW_SC1_LEVEL                (1u << 1)
#define HW_SC1_INTELLIGENCE         (1u << 2)
#define HW_SC1_WISDOM               (1u << 3)
#define HW_SC1_STRENGTH             (1u << 4)
#define HW_SC1_DEXTERITY            (1u << 5)
#define HW_SC1_TELEPORT_TIME        (1u << 6)
#define HW_SC1_BLUEMANA             (1u << 7)
#define HW_SC1_GREENMANA            (1u << 8)
#define HW_SC1_EXPERIENCE           (1u << 9)
#define HW_SC1_CNT_TORCH            (1u << 10)
#define HW_SC1_CNT_H_BOOST          (1u << 11)
#define HW_SC1_CNT_SH_BOOST         (1u << 12)
#define HW_SC1_CNT_MANA_BOOST       (1u << 13)
#define HW_SC1_CNT_TELEPORT         (1u << 14)
#define HW_SC1_CNT_TOME             (1u << 15)
#define HW_SC1_CNT_SUMMON           (1u << 16)
#define HW_SC1_CNT_INVISIBILITY     (1u << 17)
#define HW_SC1_CNT_GLYPH            (1u << 18)
#define HW_SC1_CNT_HASTE            (1u << 19)
#define HW_SC1_CNT_BLAST            (1u << 20)
#define HW_SC1_CNT_POLYMORPH        (1u << 21)
#define HW_SC1_CNT_FLIGHT           (1u << 22)
#define HW_SC1_CNT_CUBEOFFORCE      (1u << 23)
#define HW_SC1_CNT_INVINCIBILITY    (1u << 24)
#define HW_SC1_ARTIFACT_ACTIVE      (1u << 25)
#define HW_SC1_ARTIFACT_LOW         (1u << 26)
#define HW_SC1_MOVETYPE             (1u << 27)
#define HW_SC1_CAMERAMODE           (1u << 28)
#define HW_SC1_HASTED               (1u << 29)
#define HW_SC1_INVENTORY            (1u << 30)
#define HW_SC1_RINGS_ACTIVE         (1u << 31)

#define HW_SC2_RINGS_LOW            (1u << 0)
#define HW_SC2_AMULET               (1u << 1)
#define HW_SC2_BRACER               (1u << 2)
#define HW_SC2_BREASTPLATE          (1u << 3)
#define HW_SC2_HELMET               (1u << 4)
#define HW_SC2_FLIGHT_T             (1u << 5)
#define HW_SC2_WATER_T              (1u << 6)
#define HW_SC2_TURNING_T            (1u << 7)
#define HW_SC2_REGEN_T              (1u << 8)
#define HW_SC2_HASTE_T              (1u << 9)
#define HW_SC2_TOME_T               (1u << 10)
#define HW_SC2_PUZZLE1              (1u << 11)
#define HW_SC2_PUZZLE2              (1u << 12)
#define HW_SC2_PUZZLE3              (1u << 13)
#define HW_SC2_PUZZLE4              (1u << 14)
#define HW_SC2_PUZZLE5              (1u << 15)
#define HW_SC2_PUZZLE6              (1u << 16)
#define HW_SC2_PUZZLE7              (1u << 17)
#define HW_SC2_PUZZLE8              (1u << 18)
#define HW_SC2_MAXHEALTH            (1u << 19)
#define HW_SC2_MAXMANA              (1u << 20)
#define HW_SC2_FLAGS                (1u << 21)

/* HexenWorld temp entities (TE_* 0..81) */
enum {
    HW_TE_SPIKE                     = 0,
    HW_TE_SUPERSPIKE                = 1,
    HW_TE_GUNSHOT                   = 2,
    HW_TE_EXPLOSION                 = 3,
    HW_TE_TAREXPLOSION              = 4,
    HW_TE_LIGHTNING1                = 5,
    HW_TE_LIGHTNING2                = 6,
    HW_TE_WIZSPIKE                  = 7,
    HW_TE_KNIGHTSPIKE               = 8,
    HW_TE_LIGHTNING3                = 9,
    HW_TE_LAVASPLASH                = 10,
    HW_TE_TELEPORT                  = 11,
    HW_TE_BLOOD                     = 12,
    HW_TE_LIGHTNINGBLOOD            = 13,
    HW_TE_STREAM_CHAIN              = 25,
    HW_TE_STREAM_SUNSTAFF1          = 26,
    HW_TE_STREAM_SUNSTAFF2          = 27,
    HW_TE_STREAM_LIGHTNING          = 28,
    HW_TE_STREAM_COLORBEAM          = 29,
    HW_TE_STREAM_ICECHUNKS          = 30,
    HW_TE_STREAM_GAZE               = 31,
    HW_TE_STREAM_FAMINE             = 32,
    HW_TE_BIGGRENADE                = 33,
    HW_TE_CHUNK                     = 34,
    HW_TE_HWBONEPOWER               = 35,
    HW_TE_HWBONEPOWER2              = 36,
    HW_TE_METEORHIT                 = 37,
    HW_TE_HWRAVENDIE                = 38,
    HW_TE_HWRAVENEXPLODE            = 39,
    HW_TE_XBOWHIT                   = 40,
    HW_TE_CHUNK2                    = 41,
    HW_TE_ICEHIT                    = 42,
    HW_TE_ICESTORM                  = 43,
    HW_TE_HWMISSILEFLASH            = 44,
    HW_TE_SUNSTAFF_CHEAT            = 45,
    HW_TE_LIGHTNING_HAMMER          = 46,
    HW_TE_DRILLA_EXPLODE            = 47,
    HW_TE_DRILLA_DRILL              = 48,
    HW_TE_HWTELEPORT                = 49,
    HW_TE_SWORD_EXPLOSION           = 50,
    HW_TE_AXE_BOUNCE                = 51,
    HW_TE_AXE_EXPLODE               = 52,
    HW_TE_TIME_BOMB                 = 53,
    HW_TE_FIREBALL                  = 54,
    HW_TE_SUNSTAFF_POWER            = 55,
    HW_TE_PURIFY2_EXPLODE           = 56,
    HW_TE_PLAYER_DEATH              = 57,
    HW_TE_PURIFY1_EFFECT            = 58,
    HW_TE_TELEPORT_LINGER           = 59,
    HW_TE_LINE_EXPLOSION            = 60,
    HW_TE_METEOR_CRUSH              = 61,
    HW_TE_STREAM_LIGHTNING_SMALL    = 62,
    HW_TE_ACIDBALL                  = 63,
    HW_TE_ACIDBLOB                  = 64,
    HW_TE_FIREWALL                  = 65,
    HW_TE_FIREWALL_IMPACT           = 66,
    HW_TE_HWBONERIC                 = 67,
    HW_TE_POWERFLAME                = 68,
    HW_TE_BLOODRAIN                 = 69,
    HW_TE_AXE                       = 70,
    HW_TE_PURIFY2_MISSILE           = 71,
    HW_TE_SWORD_SHOT                = 72,
    HW_TE_ICESHARD                  = 73,
    HW_TE_BARREL_EXPLODE            = 74,
    HW_TE_METEOR_POWER              = 75,
    HW_TE_CATAPULT_STONE            = 76,
    HW_TE_CATAPULT_EXPLODE          = 77,
    HW_TE_ARROWS                    = 78,
    HW_TE_ARROWS_FLAMING            = 79,
    HW_TE_SWORD_SPARKS              = 80,
    HW_TE_PURIFY1_HIT               = 81,
};

/* HexenWorld extra CE_* client effects beyond base Hexen II */
enum {
    HW_CE_HWBONEBALL                = 63,
    HW_CE_HWRAVENSTAFF              = 64,
    HW_CE_HWRAVENPOWER              = 65,
    HW_CE_HWMISSILESTAR             = 66,
    HW_CE_HWEIDOLONSTAR             = 67,
    HW_CE_HWSHEEPINATOR             = 68,
    HW_CE_HWXBOWSHOOT               = 69,
    HW_CE_HWDRILLA                  = 70,
    HW_CE_SCARABCHAIN               = 71,
    HW_CE_TRIPMINE                  = 72,
    HW_CE_TRIPMINESTILL             = 73,
    HW_CE_HWSPLITFLASH              = 74,
    HW_CE_SM_EXPLOSION2             = 75,
    HW_CE_RIPPLE                    = 76,
};

/* HexenWorld .qwd demo frame types */
enum {
    HW_DEM_CMD                      = 0,
    HW_DEM_READ                     = 1,
    HW_DEM_SET                      = 2,
};

/* HexenWorld portable .qwd usercmd byte size (struct layout in 32-bit retail hwcl) */
#define HW_DEMO_USERCMD_BYTES       28

/* =========================================================================
 * Core HexenWorld structs
 * ========================================================================= */

typedef struct {
    bool            fatal_error;
    double          last_received;
    double          cleartime;
    double          rate;

    int             dropped;
    int             incoming_sequence;
    int             incoming_acknowledged;
    int             incoming_reliable_acknowledged;
    int             incoming_reliable_sequence;

    int             outgoing_sequence;
    int             reliable_sequence;
    int             last_reliable_sequence;

    qw_netsrc_t     sock;
    qw_netadr_t     remote_address;

    sizebuf_t       message;
    byte            message_buf[HW_MAX_MSGLEN];

    int             reliable_length;
    byte            reliable_buf[HW_MAX_MSGLEN];

    int             good_count;
} hw_netchan_t;

typedef struct {
    byte            msec;
    vec3_t          angles;
    int16_t         forwardmove;
    int16_t         sidemove;
    int16_t         upmove;
    byte            buttons;        /* bit0=attack, bit1=jump, bit2=crouch */
    byte            impulse;
    byte            light_level;    /* HexenWorld-specific light level */
} hw_usercmd_t;

typedef struct {
    int             number;
    int             flags;
    vec3_t          origin;
    vec3_t          angles;
    int             modelindex;
    int             frame;
    int             colormap;
    int             skinnum;
    int             effects;
    byte            scale;          /* (int)(v.scale * 100.0) & 255 */
    byte            drawflags;
    byte            abslight;       /* (int)(v.abslight * 255.0) & 255 */
    uint16_t        wpn_sound;      /* non-delta weapon sound index */
} hw_entity_state_t;

typedef struct {
    int                 num_entities;
    hw_entity_state_t   entities[HW_MAX_PACKET_ENTITIES];
} hw_packet_entities_t;

typedef struct {
    int             messagenum;
    double          state_time;
    hw_usercmd_t    command;
    vec3_t          origin;
    vec3_t          viewangles;
    vec3_t          velocity;
    int             weaponframe;
    int             modelindex;
    int             skinnum;
    int             effects;
    int             flags;
    int             drawflags;
    byte            scale;
    byte            abslight;
    float           waterjumptime;
    int             onground;
    int             oldbuttons;
    bool            crouched;
} hw_player_state_t;

typedef struct {
    int             sequence;
    vec3_t          origin;
    vec3_t          angles;
    vec3_t          velocity;
    int             oldbuttons;
    float           waterjumptime;
    bool            dead;
    bool            spectator;
    bool            crouched;
    float           hasted;         /* 0 or 1 = normal; >1 = hasted speed scale */
    int             movetype;       /* Q1_MOVETYPE_WALK/FLY/NONE/... */
    double          teleport_time;  /* realtime deadline suppressing airmove */
    double          realtime;
    hw_usercmd_t    cmd;

    int             numphysent;
    qw_physent_t    physents[HW_MAX_PHYSENTS];

    int             numtouch;
    int             touchindex[HW_MAX_PHYSENTS];

    int             onground;
    int             waterlevel;
    int             watertype;
} hw_playermove_t;

/* Scoreboard / player info shared between hw_cl.c and h2_sbar.c */
typedef struct {
    int             userid;
    char            userinfo[HW_MAX_INFO_STRING];
    char            name[HW_MAX_SCOREBOARDNAME];
    char            team[16];
    char            skin[64];
    int             frags;
    int             ping;
    int             pl;
    double          entertime;
    int             topcolor;
    int             bottomcolor;
    int             playerclass;    /* 1..6 (Paladin..Dwarf) */
    int             level;          /* 1..31 */
    int             siege_team;     /* 0=none, 1=defender, 2=attacker */
    bool            spectator;
} hw_player_info_t;

typedef struct {
    bool            active;
    int             timelimit_sec;
    int             fraglimit;
    int             def_losses;
    int             att_losses;
    int             keyholder;      /* client slot or -1 */
    int             doc;            /* Defender of the Crown slot or -1 */
    double          server_time_offset;
} hw_siege_state_t;

/* =========================================================================
 * Raven Huffman packet compression, usercmd, netchan, and UDP/loopback API
 * (src/q1/hw_common.c)
 * ========================================================================= */

void HW_Huff_Init(void);
bool HW_Huff_Encode(const byte *in, int inlen, byte *out, int out_cap, int *outlen);
bool HW_Huff_Decode(const byte *in, int inlen, byte *out, int out_cap, int *outlen);

void HW_MSG_WriteUsercmd(sizebuf_t *buf, const hw_usercmd_t *cmd, bool long_msg);
void HW_MSG_ReadUsercmd(sizebuf_t *msg, hw_usercmd_t *move, bool long_msg);

void HW_WriteDemoUsercmd(byte out[HW_DEMO_USERCMD_BYTES], const hw_usercmd_t *cmd);
void HW_ReadDemoUsercmd(const byte in[HW_DEMO_USERCMD_BYTES], hw_usercmd_t *cmd);

void HW_PackMissileBits(const vec3_t origin, int type, byte out_bits[5]);
void HW_UnpackMissileBits(const byte bits[5], vec3_t out_origin, int *out_type);

void HW_Netchan_Init(void);
void HW_Netchan_Setup(qw_netsrc_t sock, hw_netchan_t *chan, const qw_netadr_t *adr);
bool HW_Netchan_CanPacket(const hw_netchan_t *chan, double curtime);
bool HW_Netchan_CanReliable(const hw_netchan_t *chan, double curtime);
void HW_Netchan_Transmit(hw_netchan_t *chan, int length, const byte *data, double curtime);
bool HW_Netchan_Process(hw_netchan_t *chan, sizebuf_t *msg, double curtime);
void HW_Netchan_OutOfBand(qw_netsrc_t sock, const qw_netadr_t *adr, int length, const byte *data);
void HW_Netchan_OutOfBandPrint(qw_netsrc_t sock, const qw_netadr_t *adr, const char *fmt, ...) q_printf(3, 4);

void HW_NET_Init(void);
void HW_NET_Shutdown(void);
bool HW_NET_Listen(bool enable, int port);
bool HW_NET_IsListening(void);
int  HW_NET_ListenPort(void);
void HW_NET_EnsureClientSocket(void);
void HW_NET_ClearLoopback(void);
void HW_NET_SendPacket(qw_netsrc_t sock, int length, const void *data, const qw_netadr_t *to);
bool HW_NET_GetPacket(qw_netsrc_t sock, qw_netadr_t *from, sizebuf_t *msg);

/* =========================================================================
 * Shared 6-hull HexenWorld player movement physics (src/q1/hw_pmove.c)
 * ========================================================================= */

extern const vec3_t hw_player_mins;
extern const vec3_t hw_player_maxs;
extern const vec3_t hw_player_maxs_crouch;

void         HW_Pmove_DefaultMovevars(qw_movevars_t *mv);
int          HW_PM_PointContents(const hw_playermove_t *pm, const vec3_t p);
bool         HW_PM_TestPlayerPosition(const hw_playermove_t *pm, const vec3_t pos);
qw_pmtrace_t HW_PM_PlayerMove(const hw_playermove_t *pm, const vec3_t start, const vec3_t end);
void         HW_PlayerMove(hw_playermove_t *pm, const qw_movevars_t *mv);

/* =========================================================================
 * HexenWorld HexenC VM Builtins (src/q1/hw_pr_cmds.c)
 * ========================================================================= */

extern q1_builtin_t hw_pr_builtins[];
extern const int    hw_pr_numbuiltins;

/* =========================================================================
 * HexenWorld Server API (src/q1/hw_sv.c)
 * ========================================================================= */

void     HW_SV_Init(void);
void     HW_SV_Shutdown(bool crash);
unsigned HW_SV_Frame(unsigned msec);
bool     HW_SV_SpawnServer(const char *mapname);
bool     HW_SV_IsActive(void);
void     HW_SV_Listen(bool enable, int port);

/* Server hooks invoked by hw_pr_cmds.c */
void        HW_SV_StartSound(q1_edict_t *entity, int channel, const char *sample,
                             int volume, float attenuation);
void        HW_SV_StopSound(q1_edict_t *entity, int channel);
void        HW_SV_UpdateSoundPos(q1_edict_t *entity, int channel);
void        HW_SV_BroadcastPrint(int level, const char *text);
void        HW_SV_ClientPrint(int slot, int level, const char *text);
void        HW_SV_IndexedPrint(int slot, int level, int str_index, bool broadcast);
void        HW_SV_NamePrint(int slot, int level, int name_slot, bool broadcast);
void        HW_SV_StuffCmd(int slot, const char *text);
void        HW_SV_CenterPrint(int slot, const char *text);
void        HW_SV_BroadcastCenterPrint(const char *text);
void        HW_SV_PlaqueDraw(int slot, int str_index);
void        HW_SV_Multicast(const vec3_t origin, int to);
sizebuf_t  *HW_SV_WriteDest(int dest);
void        HW_SV_ChangeLevel(const char *mapname);
void        HW_SV_SetSpawnParms(q1_edict_t *ent);
void        HW_SV_LogFrag(q1_edict_t *killer, q1_edict_t *victim);
const char *HW_SV_InfoKey(q1_edict_t *ent, const char *key);
void        HW_SV_MakeStatic(q1_edict_t *ent);
void        HW_SV_AmbientSound(const vec3_t pos, const char *sample, float vol, float atten);
void        HW_SV_SetPlayerClass(q1_edict_t *ent, int playerclass);
void        HW_SV_SetSiegeTeam(q1_edict_t *ent, int team);
void        HW_SV_UpdateSiegeInfo(void);
void        HW_SV_SendParticleExplosion(const vec3_t org, int color, int radius, int counter);
void        HW_SV_SendParticle2(const vec3_t org, const vec3_t dmin, const vec3_t dmax,
                                int color, int type, int count);
void        HW_SV_SendParticle3(const vec3_t org, const vec3_t box, int color, int type, int count);
void        HW_SV_SendParticle4(const vec3_t org, float radius, int color, int type, int count);
void        HW_SV_SendRainEffect(const vec3_t org, const vec3_t e_size, float x_dir, float y_dir,
                                 int color, int count);
void        HW_SV_SetSeed(int seed);
float       HW_SV_SeedRand(void);
int         HW_SV_GetMultiEffectId(void);
void        HW_SV_StartEffectFromMulticast(void);
void        HW_SV_EndEffect(int idx);
void        HW_SV_TurnEffect(int idx, const vec3_t pos, const vec3_t vel);
void        HW_SV_UpdateEffect(int idx, int type, int flags, const vec3_t pos, const vec3_t vel);
void        HW_SV_MultiEffect(void);

/* =========================================================================
 * HexenWorld Client API (src/q1/hw_cl.c)
 * ========================================================================= */

#if USE_CLIENT
void HW_CL_Init(void);
void HW_CL_Shutdown(void);
void HW_CL_Frame(double frametime);
void HW_CL_Disconnect(void);
void HW_CL_Connect(const char *host);
bool HW_CL_IsConnected(void);
bool HW_CL_IsActive(void);
void HW_CL_ForwardToServer(void);
void HW_CL_Rcon_f(void);
void HW_CL_OnGameChanged(void);
void HW_CL_RegisterMedia(void);
void HW_CL_SelectInventory(int inv_slot);

/* Demo recording & playback (.qwd) */
void HW_CL_PlayDemo(const char *name, bool timedemo);
void HW_CL_RecordDemo(const char *name);
void HW_CL_StopDemo(void);
void HW_CL_StopPlayback(void);
bool HW_CL_IsDemoPlayback(void);
bool HW_CL_IsDemoRecording(void);
bool HW_CL_GetDemoBarInfo(float *out_progress, bool *out_paused, float *out_speed,
                          double *out_cur_time, double *out_total_time);
void HW_CL_DemoPauseToggle(void);
void HW_CL_DemoAdjustSpeed(bool faster);
void HW_CL_DemoSetSpeed(double speed);
double HW_CL_DemoGetSpeed(void);
bool HW_CL_DemoIsPaused(void);
bool HW_CL_DemoSeek(double target_time);
bool HW_CL_DemoRewind(double delta_seconds);
void HW_CL_DemoStep(int delta_frames);
void HW_CL_DemoSeekPercent(float percent);

/* Scoreboard / Siege / Render accessors for h2_sbar.c / q1_cl_main.c */
int  HW_CL_GetMaxPlayers(void);
const hw_player_info_t *HW_CL_GetPlayerInfo(int slot);
const hw_siege_state_t *HW_CL_GetSiegeState(void);
const char *HW_CL_GetServerInfoValue(const char *key);
bool HW_CL_IsSpectator(void);
int  HW_CL_GetSpectatorTrack(void);
double HW_CL_GetRealTime(void);
void HW_CL_SyncRenderEntities(void);
#endif

/* =========================================================================
 * Testable demo/wire helpers (exposed for hw_compat_tests.c)
 * ========================================================================= */

bool HW_ParseDemoFrameHeader(const byte *buf, size_t len,
                             double *out_time, int *out_type,
                             size_t *out_header_bytes);

#ifdef __cplusplus
}
#endif
