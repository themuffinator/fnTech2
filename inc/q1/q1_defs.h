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

#include "shared/shared.h"
#include "shared/list.h"

#ifdef __cplusplus
extern "C" {
#endif

/* =========================================================================
 * Protocol versions & limits
 * ========================================================================= */

#define Q1_PROTOCOL_NETQUAKE        15
#define Q1_PROTOCOL_FITZQUAKE       666
#define Q1_PROTOCOL_RMQ             999

#define Q1_DEFAULT_PORT             26000
#define Q1_MAX_SCOREBOARD           16
#define Q1_MAX_SCOREBOARDNAME       32
#define Q1_MAX_LIGHTSTYLES          64
#define Q1_MAX_MODELS               4096
#define Q1_MAX_SOUNDS               4096
#define Q1_MAX_MODELS_NQ            256
#define Q1_MAX_SOUNDS_NQ            256
#define Q1_MAX_EDICTS               32768
#define Q1_MIN_EDICTS               512
#define Q1_DEFAULT_EDICTS           8192
#define Q1_MAX_STATIC_ENTITIES      16384
#define Q1_MAX_TEMP_ENTITIES        256
#define Q1_MAX_DLIGHTS              64
#define Q1_MAX_BEAMS                32
#define Q1_MAX_DATAGRAM             65536
#define Q1_NQ_MAX_DATAGRAM          1024
#define Q1_MAX_MSGLEN               65536
#define Q1_NQ_MAX_MSGLEN            8000
#define Q1_SIGNON_CHUNK_SIZE        32000
#define Q1_NUM_SPAWN_PARMS          16
#define Q1_DEFAULT_VIEWHEIGHT       22
#define Q1_ENTSCALE_DEFAULT         16

#define Q1_GAME_COOP                0
#define Q1_GAME_DEATHMATCH          1

/* =========================================================================
 * Wire protocol flags (NetQuake 15 + FitzQuake 666)
 * ========================================================================= */

/* Entity update bits */
#define Q1_U_MOREBITS               (1u << 0)
#define Q1_U_ORIGIN1                (1u << 1)
#define Q1_U_ORIGIN2                (1u << 2)
#define Q1_U_ORIGIN3                (1u << 3)
#define Q1_U_ANGLE2                 (1u << 4)
#define Q1_U_STEP                   (1u << 5)
#define Q1_U_NOLERP                 Q1_U_STEP
#define Q1_U_FRAME                  (1u << 6)
#define Q1_U_SIGNAL                 (1u << 7)

#define Q1_U_ANGLE1                 (1u << 8)
#define Q1_U_ANGLE3                 (1u << 9)
#define Q1_U_MODEL                  (1u << 10)
#define Q1_U_COLORMAP               (1u << 11)
#define Q1_U_SKIN                   (1u << 12)
#define Q1_U_EFFECTS                (1u << 13)
#define Q1_U_LONGENTITY             (1u << 14)

/* FitzQuake 666 extended entity bits */
#define Q1_U_EXTEND1                (1u << 15)
#define Q1_U_ALPHA                  (1u << 16)
#define Q1_U_FRAME2                 (1u << 17)
#define Q1_U_MODEL2                 (1u << 18)
#define Q1_U_LERPFINISH             (1u << 19)
#define Q1_U_SCALE                  (1u << 20)
#define Q1_U_EXTEND2                (1u << 23)
/* Extended RMQ/DP entity bits (only emitted on Q1_PROTOCOL_RMQ) */
#define Q1_U_EFFECTS2               (1u << 24)
#define Q1_U_COLORMOD               (1u << 25)
#define Q1_U_GLOW                   (1u << 26)

/* Baseline2/Static2 flags (FitzQuake 666) */
#define Q1_B_LARGEMODEL             (1u << 0)
#define Q1_B_LARGEFRAME             (1u << 1)
#define Q1_B_ALPHA                  (1u << 2)
#define Q1_B_SCALE                  (1u << 4)

/* Clientdata bits */
#define Q1_SU_VIEWHEIGHT            (1u << 0)
#define Q1_SU_IDEALPITCH            (1u << 1)
#define Q1_SU_PUNCH1                (1u << 2)
#define Q1_SU_PUNCH2                (1u << 3)
#define Q1_SU_PUNCH3                (1u << 4)
#define Q1_SU_VELOCITY1             (1u << 5)
#define Q1_SU_VELOCITY2             (1u << 6)
#define Q1_SU_VELOCITY3             (1u << 7)
#define Q1_SU_ITEMS                 (1u << 9)
#define Q1_SU_ONGROUND              (1u << 10)
#define Q1_SU_INWATER               (1u << 11)
#define Q1_SU_WEAPONFRAME           (1u << 12)
#define Q1_SU_ARMOR                 (1u << 13)
#define Q1_SU_WEAPON                (1u << 14)
/* FitzQuake 666 clientdata extensions */
#define Q1_SU_EXTEND1               (1u << 15)
#define Q1_SU_WEAPON2               (1u << 16)
#define Q1_SU_ARMOR2                (1u << 17)
#define Q1_SU_AMMO2                 (1u << 18)
#define Q1_SU_SHELLS2               (1u << 19)
#define Q1_SU_NAILS2                (1u << 20)
#define Q1_SU_ROCKETS2              (1u << 21)
#define Q1_SU_CELLS2                (1u << 22)
#define Q1_SU_EXTEND2               (1u << 23)
#define Q1_SU_WEAPONFRAME2          (1u << 24)
#define Q1_SU_WEAPONALPHA           (1u << 25)

/* Sound flags */
#define Q1_SND_VOLUME               (1u << 0)
#define Q1_SND_ATTENUATION          (1u << 1)
#define Q1_SND_LOOPING              (1u << 2)
#define Q1_SND_LARGEENTITY          (1u << 3)
#define Q1_SND_LARGESOUND           (1u << 4)

/* Protocol flags (RMQ 999) */
#define Q1_PRFL_SHORTANGLE          (1u << 1)
#define Q1_PRFL_FLOATANGLE          (1u << 2)
#define Q1_PRFL_24BITCOORD          (1u << 3)
#define Q1_PRFL_FLOATCOORD          (1u << 4)
#define Q1_PRFL_EDICTSCALE          (1u << 5)
#define Q1_PRFL_ALPHASANITY         (1u << 6)
#define Q1_PRFL_INT32COORD          (1u << 7)
#define Q1_PRFL_MOREFLAGS           (1u << 31)

#define Q1_PRFL_SUPPORTED_MASK ( \
    Q1_PRFL_SHORTANGLE | Q1_PRFL_FLOATANGLE | \
    Q1_PRFL_24BITCOORD | Q1_PRFL_FLOATCOORD | \
    Q1_PRFL_EDICTSCALE | Q1_PRFL_ALPHASANITY | \
    Q1_PRFL_INT32COORD )

static inline bool Q1_ValidateRMQProtocolFlags(uint32_t flags, uint32_t *out_unsupported)
{
    uint32_t unsupported = flags & ~Q1_PRFL_SUPPORTED_MASK;
    if (out_unsupported) {
        *out_unsupported = unsupported;
    }
    return unsupported == 0u;
}

/* Server -> client messages */
enum {
    Q1_SVC_BAD              = 0,
    Q1_SVC_NOP              = 1,
    Q1_SVC_DISCONNECT       = 2,
    Q1_SVC_UPDATESTAT       = 3,
    Q1_SVC_VERSION          = 4,
    Q1_SVC_SETVIEW          = 5,
    Q1_SVC_SOUND            = 6,
    Q1_SVC_TIME             = 7,
    Q1_SVC_PRINT            = 8,
    Q1_SVC_STUFFTEXT        = 9,
    Q1_SVC_SETANGLE         = 10,
    Q1_SVC_SERVERINFO       = 11,
    Q1_SVC_LIGHTSTYLE       = 12,
    Q1_SVC_UPDATENAME       = 13,
    Q1_SVC_UPDATEFRAGS      = 14,
    Q1_SVC_CLIENTDATA       = 15,
    Q1_SVC_STOPSOUND        = 16,
    Q1_SVC_UPDATECOLORS     = 17,
    Q1_SVC_PARTICLE         = 18,
    Q1_SVC_DAMAGE           = 19,
    Q1_SVC_SPAWNSTATIC      = 20,
    Q1_SVC_SPAWNBINARY      = 21,
    Q1_SVC_SPAWNBASELINE    = 22,
    Q1_SVC_TEMP_ENTITY      = 23,
    Q1_SVC_SETPAUSE         = 24,
    Q1_SVC_SIGNONNUM        = 25,
    Q1_SVC_CENTERPRINT      = 26,
    Q1_SVC_KILLEDMONSTER    = 27,
    Q1_SVC_FOUNDSECRET      = 28,
    Q1_SVC_SPAWNSTATICSOUND = 29,
    Q1_SVC_INTERMISSION     = 30,
    Q1_SVC_FINALE           = 31,
    Q1_SVC_CDTRACK          = 32,
    Q1_SVC_SELLSCREEN       = 33,
    Q1_SVC_CUTSCENE         = 34,
    /* FitzQuake 666 extensions */
    Q1_SVC_SKYBOX           = 37,
    Q1_SVC_BF               = 40,
    Q1_SVC_FOG              = 41,
    Q1_SVC_SPAWNBASELINE2   = 42,
    Q1_SVC_SPAWNSTATIC2     = 43,
    Q1_SVC_SPAWNSTATICSOUND2 = 44,
    /* Quake 2021 Remaster / Ironwail achievement message */
    Q1_SVC_ACHIEVEMENT      = 52,
};

/* Client -> server messages */
enum {
    Q1_CLC_BAD              = 0,
    Q1_CLC_NOP              = 1,
    Q1_CLC_DISCONNECT       = 2,
    Q1_CLC_MOVE             = 3,
    Q1_CLC_STRINGCMD        = 4,
};

/* Temp entity events */
enum {
    Q1_TE_SPIKE             = 0,
    Q1_TE_SUPERSPIKE        = 1,
    Q1_TE_GUNSHOT           = 2,
    Q1_TE_EXPLOSION         = 3,
    Q1_TE_TAREXPLOSION      = 4,
    Q1_TE_LIGHTNING1        = 5,
    Q1_TE_LIGHTNING2        = 6,
    Q1_TE_WIZSPIKE          = 7,
    Q1_TE_KNIGHTSPIKE       = 8,
    Q1_TE_LIGHTNING3        = 9,
    Q1_TE_LAVASPLASH        = 10,
    Q1_TE_TELEPORT          = 11,
    Q1_TE_EXPLOSION2        = 12,
    Q1_TE_BEAM              = 13,
    /* DarkPlaces / FTE extended temp entities (emitted on protocol != 15) */
    Q1_TE_BLOOD             = 50,
    Q1_TE_SPARK             = 51,
    Q1_TE_BLOODSHOWER       = 52,
    Q1_TE_EXPLOSIONRGB      = 53,
    Q1_TE_PARTICLECUBE      = 54,
    Q1_TE_PARTICLERAIN      = 55,
    Q1_TE_PARTICLESNOW      = 56,
    Q1_TE_GUNSHOTQUAD       = 57,
    Q1_TE_SPIKEQUAD         = 58,
    Q1_TE_SUPERSPIKEQUAD    = 59,
    Q1_TE_EXPLOSIONQUAD     = 70,
    Q1_TE_SMALLFLASH        = 72,
    Q1_TE_CUSTOMFLASH       = 73,
    Q1_TE_FLAMEJET          = 74,
    Q1_TE_PLASMABURN        = 75,
    Q1_TE_POINTPARTICLES    = 76,
    Q1_TE_TRAILPARTICLES    = 77,
};

/* =========================================================================
 * Quake 1 gameplay & HUD constants
 * ========================================================================= */

/* Stats indices */
enum {
    Q1_STAT_HEALTH          = 0,
    Q1_STAT_FRAGS           = 1,
    Q1_STAT_WEAPON          = 2,
    Q1_STAT_AMMO            = 3,
    Q1_STAT_ARMOR           = 4,
    Q1_STAT_WEAPONFRAME     = 5,
    Q1_STAT_SHELLS          = 6,
    Q1_STAT_NAILS           = 7,
    Q1_STAT_ROCKETS         = 8,
    Q1_STAT_CELLS           = 9,
    Q1_STAT_ACTIVEWEAPON    = 10,
    Q1_STAT_TOTALSECRETS    = 11,
    Q1_STAT_TOTALMONSTERS   = 12,
    Q1_STAT_SECRETS         = 13,
    Q1_STAT_MONSTERS        = 14,
    Q1_STAT_WEAPONSKIN      = 25,
    Q1_MAX_CL_STATS         = 256,
};

/* Stock Quake 1 item bitmask */
#define Q1_IT_SHOTGUN               1u
#define Q1_IT_SUPER_SHOTGUN         2u
#define Q1_IT_NAILGUN               4u
#define Q1_IT_SUPER_NAILGUN         8u
#define Q1_IT_GRENADE_LAUNCHER      16u
#define Q1_IT_ROCKET_LAUNCHER       32u
#define Q1_IT_LIGHTNING             64u
#define Q1_IT_SUPER_LIGHTNING       128u
#define Q1_IT_SHELLS                256u
#define Q1_IT_NAILS                 512u
#define Q1_IT_ROCKETS               1024u
#define Q1_IT_CELLS                 2048u
#define Q1_IT_AXE                   4096u
#define Q1_IT_ARMOR1                8192u
#define Q1_IT_ARMOR2                16384u
#define Q1_IT_ARMOR3                32768u
#define Q1_IT_SUPERHEALTH           65536u
#define Q1_IT_KEY1                  131072u
#define Q1_IT_KEY2                  262144u
#define Q1_IT_INVISIBILITY          524288u
#define Q1_IT_INVULNERABILITY       1048576u
#define Q1_IT_SUIT                  2097152u
#define Q1_IT_QUAD                  4194304u
#define Q1_IT_SIGIL1                (1u << 28)
#define Q1_IT_SIGIL2                (1u << 29)
#define Q1_IT_SIGIL3                (1u << 30)
#define Q1_IT_SIGIL4                (1u << 31)

/* Hipnotic (Scourge of Armagon) item bits */
#define Q1_HIT_PROXIMITY_GUN_BIT    16
#define Q1_HIT_MJOLNIR_BIT          7
#define Q1_HIT_LASER_CANNON_BIT     23
#define Q1_HIT_PROXIMITY_GUN        (1u << Q1_HIT_PROXIMITY_GUN_BIT)
#define Q1_HIT_MJOLNIR              (1u << Q1_HIT_MJOLNIR_BIT)
#define Q1_HIT_LASER_CANNON         (1u << Q1_HIT_LASER_CANNON_BIT)
#define Q1_HIT_WETSUIT              (1u << 25)
#define Q1_HIT_EMPATHY_SHIELDS      (1u << 26)

/* Rogue (Dissolution of Eternity) item bits */
#define Q1_RIT_SHELLS               128u
#define Q1_RIT_NAILS                256u
#define Q1_RIT_ROCKETS              512u
#define Q1_RIT_CELLS                1024u
#define Q1_RIT_AXE                  2048u
#define Q1_RIT_LAVA_NAILGUN         4096u
#define Q1_RIT_LAVA_SUPER_NAILGUN   8192u
#define Q1_RIT_MULTI_GRENADE        16384u
#define Q1_RIT_MULTI_ROCKET         32768u
#define Q1_RIT_PLASMA_GUN           65536u
#define Q1_RIT_ARMOR1               8388608u
#define Q1_RIT_ARMOR2               16777216u
#define Q1_RIT_ARMOR3               33554432u
#define Q1_RIT_LAVA_NAILS           67108864u
#define Q1_RIT_PLASMA_AMMO          134217728u
#define Q1_RIT_MULTI_ROCKETS        268435456u
#define Q1_RIT_SHIELD               536870912u
#define Q1_RIT_ANTIGRAV             1073741824u
#define Q1_RIT_SUPERHEALTH          2147483648u

/* Entity alpha encoding (FitzQuake 666 / RMQ 999) */
#define Q1_ENTALPHA_DEFAULT     0
#define Q1_ENTALPHA_ZERO        1
#define Q1_ENTALPHA_OPAQUE      255

/* Client -> Server usercmd button bits */
#define Q1_BUTTON_ATTACK        1
#define Q1_BUTTON_JUMP          2
#define Q1_BUTTON_USE           4

/* Entity effects (stock NetQuake + DarkPlaces DP_EF_*) */
#define Q1_EF_BRIGHTFIELD           1
#define Q1_EF_MUZZLEFLASH           2
#define Q1_EF_BRIGHTLIGHT           4
#define Q1_EF_DIMLIGHT              8
#define Q1_EF_NODRAW                16
#define Q1_EF_ADDITIVE              32
#define Q1_EF_BLUE                  64
#define Q1_EF_RED                   128
#define Q1_EF_FULLBRIGHT            512
#define Q1_EF_NOSHADOW              4096
#define Q1_EF_NODEPTHTEST           8192

/* Entity movetypes */
enum {
    Q1_MOVETYPE_NONE            = 0,
    Q1_MOVETYPE_ANGLENOCLIP     = 1,
    Q1_MOVETYPE_ANGLECLIP       = 2,
    Q1_MOVETYPE_WALK            = 3,
    Q1_MOVETYPE_STEP            = 4,
    Q1_MOVETYPE_FLY             = 5,
    Q1_MOVETYPE_TOSS            = 6,
    Q1_MOVETYPE_PUSH            = 7,
    Q1_MOVETYPE_NOCLIP          = 8,
    Q1_MOVETYPE_FLYMISSILE      = 9,
    Q1_MOVETYPE_BOUNCE          = 10,
};

/* Entity solid types */
enum {
    Q1_SOLID_NOT                = 0,
    Q1_SOLID_TRIGGER            = 1,
    Q1_SOLID_BBOX               = 2,
    Q1_SOLID_SLIDEBOX           = 3,
    Q1_SOLID_BSP                = 4,
};

/* Entity flags */
#define Q1_FL_FLY                   1
#define Q1_FL_SWIM                  2
#define Q1_FL_CONVEYOR              4
#define Q1_FL_CLIENT                8
#define Q1_FL_INWATER               16
#define Q1_FL_MONSTER               32
#define Q1_FL_GODMODE               64
#define Q1_FL_NOTARGET              128
#define Q1_FL_ITEM                  256
#define Q1_FL_ONGROUND              512
#define Q1_FL_PARTIALGROUND         1024
#define Q1_FL_WATERJUMP             2048
#define Q1_FL_JUMPRELEASED          4096

/* Spawnflags */
#define Q1_SPAWNFLAG_NOT_EASY       256
#define Q1_SPAWNFLAG_NOT_MEDIUM     512
#define Q1_SPAWNFLAG_NOT_HARD       1024
#define Q1_SPAWNFLAG_NOT_DEATHMATCH 2048

/* QuakeC Write* destinations */
enum {
    Q1_MSG_BROADCAST            = 0,
    Q1_MSG_ONE                  = 1,
    Q1_MSG_ALL                  = 2,
    Q1_MSG_INIT                 = 3,
};

/* =========================================================================
 * QuakeC VM Binary Contract (PROG_VERSION 6, PROGHEADER_CRC 5927)
 * ========================================================================= */

typedef int32_t q1_func_t;
typedef int32_t q1_string_t;

typedef enum {
    Q1_EV_VOID      = 0,
    Q1_EV_STRING    = 1,
    Q1_EV_FLOAT     = 2,
    Q1_EV_VECTOR    = 3,
    Q1_EV_ENTITY    = 4,
    Q1_EV_FIELD     = 5,
    Q1_EV_FUNCTION  = 6,
    Q1_EV_POINTER   = 7,
    Q1_EV_INTEGER   = 8,
    Q1_EV_BAD       = -1,
} q1_etype_t;

#define Q1_OFS_NULL             0
#define Q1_OFS_RETURN           1
#define Q1_OFS_PARM0            4
#define Q1_OFS_PARM1            7
#define Q1_OFS_PARM2            10
#define Q1_OFS_PARM3            13
#define Q1_OFS_PARM4            16
#define Q1_OFS_PARM5            19
#define Q1_OFS_PARM6            22
#define Q1_OFS_PARM7            25
#define Q1_RESERVED_OFS         28
#define Q1_DEF_SAVEGLOBAL       (1u << 15)
#define Q1_PROG_VERSION         6
#define Q1_PROG_EXTENDEDVERSION 7
#define Q1_PROG_SECONDARYVERSION16 ((('1'<<0)|('F'<<8)|('T'<<16)|('E'<<24))^(('P'<<0)|('R'<<8)|('O'<<16)|('G'<<24)))
#define Q1_PROG_SECONDARYVERSION32 ((('1'<<0)|('F'<<8)|('T'<<16)|('E'<<24))^(('3'<<0)|('2'<<8)|('B'<<16)|(' '<<24)))
#define Q1_PROGHEADER_CRC       5927
#define Q1_MAX_PARMS            8

enum {
    Q1_OP_DONE = 0,
    Q1_OP_MUL_F,
    Q1_OP_MUL_V,
    Q1_OP_MUL_FV,
    Q1_OP_MUL_VF,
    Q1_OP_DIV_F,
    Q1_OP_ADD_F,
    Q1_OP_ADD_V,
    Q1_OP_SUB_F,
    Q1_OP_SUB_V,

    Q1_OP_EQ_F,
    Q1_OP_EQ_V,
    Q1_OP_EQ_S,
    Q1_OP_EQ_E,
    Q1_OP_EQ_FNC,

    Q1_OP_NE_F,
    Q1_OP_NE_V,
    Q1_OP_NE_S,
    Q1_OP_NE_E,
    Q1_OP_NE_FNC,

    Q1_OP_LE,
    Q1_OP_GE,
    Q1_OP_LT,
    Q1_OP_GT,

    Q1_OP_LOAD_F,
    Q1_OP_LOAD_V,
    Q1_OP_LOAD_S,
    Q1_OP_LOAD_ENT,
    Q1_OP_LOAD_FLD,
    Q1_OP_LOAD_FNC,

    Q1_OP_ADDRESS,

    Q1_OP_STORE_F,
    Q1_OP_STORE_V,
    Q1_OP_STORE_S,
    Q1_OP_STORE_ENT,
    Q1_OP_STORE_FLD,
    Q1_OP_STORE_FNC,

    Q1_OP_STOREP_F,
    Q1_OP_STOREP_V,
    Q1_OP_STOREP_S,
    Q1_OP_STOREP_ENT,
    Q1_OP_STOREP_FLD,
    Q1_OP_STOREP_FNC,

    Q1_OP_RETURN,
    Q1_OP_NOT_F,
    Q1_OP_NOT_V,
    Q1_OP_NOT_S,
    Q1_OP_NOT_ENT,
    Q1_OP_NOT_FNC,
    Q1_OP_IF,
    Q1_OP_IFNOT,
    Q1_OP_CALL0,
    Q1_OP_CALL1,
    Q1_OP_CALL2,
    Q1_OP_CALL3,
    Q1_OP_CALL4,
    Q1_OP_CALL5,
    Q1_OP_CALL6,
    Q1_OP_CALL7,
    Q1_OP_CALL8,
    Q1_OP_STATE,
    Q1_OP_GOTO,
    Q1_OP_AND,
    Q1_OP_OR,

    Q1_OP_BITAND,
    Q1_OP_BITOR,

    /* Extended Hexen II / FTEQCC / PR_EXT_QC_32BIT opcodes (canonical FTE numbering) */
    Q1_OP_MULSTORE_F    = 66,
    Q1_OP_MULSTORE_VF   = 67,
    Q1_OP_MULSTOREP_F   = 68,
    Q1_OP_MULSTOREP_VF  = 69,
    Q1_OP_DIVSTORE_F    = 70,
    Q1_OP_DIVSTOREP_F   = 71,
    Q1_OP_ADDSTORE_F    = 72,
    Q1_OP_ADDSTORE_V    = 73,
    Q1_OP_ADDSTOREP_F   = 74,
    Q1_OP_ADDSTOREP_V   = 75,
    Q1_OP_SUBSTORE_F    = 76,
    Q1_OP_SUBSTORE_V    = 77,
    Q1_OP_SUBSTOREP_F   = 78,
    Q1_OP_SUBSTOREP_V   = 79,
    Q1_OP_THINKTIME     = 87,
    Q1_OP_BITSETSTORE_F = 88,
    Q1_OP_BITSETSTOREP_F = 89,
    Q1_OP_BITCLRSTORE_F = 90,
    Q1_OP_BITCLRSTOREP_F = 91,
    Q1_OP_RAND0         = 92,
    Q1_OP_RAND1         = 93,
    Q1_OP_RAND2         = 94,
    Q1_OP_RANDV0        = 95,
    Q1_OP_RANDV1        = 96,
    Q1_OP_RANDV2        = 97,
    Q1_OP_SWITCH_F      = 98,
    Q1_OP_SWITCH_V      = 99,
    Q1_OP_SWITCH_S      = 100,
    Q1_OP_SWITCH_E      = 101,
    Q1_OP_SWITCH_FNC    = 102,
    Q1_OP_CASE          = 103,
    Q1_OP_CASERANGE     = 104,
    Q1_OP_STORE_I       = 113,
    Q1_OP_STORE_IF      = 114,
    Q1_OP_STORE_FI      = 115,
    Q1_OP_ADD_I         = 116,
    Q1_OP_ADD_FI        = 117,
    Q1_OP_ADD_IF        = 118,
    Q1_OP_SUB_I         = 119,
    Q1_OP_SUB_FI        = 120,
    Q1_OP_SUB_IF        = 121,
    Q1_OP_CONV_ITOF     = 122,
    Q1_OP_CONV_FTOI     = 123,
    Q1_OP_LOAD_I        = 126,
    Q1_OP_STOREP_I      = 127,
    Q1_OP_STOREP_IF     = 128,
    Q1_OP_STOREP_FI     = 129,
    Q1_OP_BITAND_I      = 130,
    Q1_OP_BITOR_I       = 131,
    Q1_OP_MUL_I         = 132,
    Q1_OP_DIV_I         = 133,
    Q1_OP_EQ_I          = 134,
    Q1_OP_NE_I          = 135,
    Q1_OP_IFNOT_S       = 136,
    Q1_OP_IF_S          = 137,
    Q1_OP_NOT_I         = 138,
    Q1_OP_DIV_VF        = 139,
    Q1_OP_BITXOR_I      = 140,
    Q1_OP_RSHIFT_I      = 141,
    Q1_OP_LSHIFT_I      = 142,
    Q1_OP_LE_I          = 161,
    Q1_OP_GE_I          = 162,
    Q1_OP_LT_I          = 163,
    Q1_OP_GT_I          = 164,
    Q1_OP_LE_IF         = 165,
    Q1_OP_GE_IF         = 166,
    Q1_OP_LT_IF         = 167,
    Q1_OP_GT_IF         = 168,
    Q1_OP_LE_FI         = 169,
    Q1_OP_GE_FI         = 170,
    Q1_OP_LT_FI         = 171,
    Q1_OP_GT_FI         = 172,
    Q1_OP_EQ_IF         = 173,
    Q1_OP_EQ_FI         = 174,
    Q1_OP_MUL_IF        = 179,
    Q1_OP_MUL_FI        = 180,
    Q1_OP_MUL_VI        = 181,
    Q1_OP_MUL_IV        = 182,
    Q1_OP_DIV_IF        = 183,
    Q1_OP_DIV_FI        = 184,
    Q1_OP_BITAND_IF     = 185,
    Q1_OP_BITOR_IF      = 186,
    Q1_OP_BITAND_FI     = 187,
    Q1_OP_BITOR_FI      = 188,
    Q1_OP_AND_I         = 189,
    Q1_OP_OR_I          = 190,
    Q1_OP_AND_IF        = 191,
    Q1_OP_OR_IF         = 192,
    Q1_OP_AND_FI        = 193,
    Q1_OP_OR_FI         = 194,
    Q1_OP_NE_IF         = 195,
    Q1_OP_NE_FI         = 196,
    Q1_OP_BOUNDCHECK    = 211,
    Q1_OP_SWITCH_I      = 215,
    Q1_OP_IF_F          = 217,
    Q1_OP_IFNOT_F       = 218,
    Q1_OP_LE_U          = 225,
    Q1_OP_LT_U          = 226,
    Q1_OP_DIV_U         = 227,
    Q1_OP_RSHIFT_U      = 228
};

typedef struct {
    uint16_t    op;
    int16_t     a, b, c;
} q1_dstatement_t;

typedef struct {
    uint32_t    op;
    int32_t     a, b, c;
} q1_dstatement32_t;

typedef struct {
    uint16_t    type;
    uint16_t    ofs;
    int32_t     s_name;
} q1_ddef_t;

typedef struct {
    uint32_t    type;
    uint32_t    ofs;
    int32_t     s_name;
} q1_ddef32_t;

typedef struct {
    int32_t     first_statement;
    int32_t     parm_start;
    int32_t     locals;
    int32_t     profile;
    int32_t     s_name;
    int32_t     s_file;
    int32_t     numparms;
    byte        parm_size[Q1_MAX_PARMS];
} q1_dfunction_t;

typedef struct {
    int32_t     version;
    int32_t     crc;
    int32_t     ofs_statements;
    int32_t     numstatements;
    int32_t     ofs_globaldefs;
    int32_t     numglobaldefs;
    int32_t     ofs_fielddefs;
    int32_t     numfielddefs;
    int32_t     ofs_functions;
    int32_t     numfunctions;
    int32_t     ofs_strings;
    int32_t     numstrings;
    int32_t     ofs_globals;
    int32_t     numglobals;
    int32_t     entityfields;
} q1_dprograms_t;

/* Exact retail Quake 1 globalvars_t layout (matched by CRC 5927) */
typedef struct {
    int32_t     pad[28];
    int32_t     self;
    int32_t     other;
    int32_t     world;
    float       time;
    float       frametime;
    float       force_retouch;
    q1_string_t mapname;
    float       deathmatch;
    float       coop;
    float       teamplay;
    float       serverflags;
    float       total_secrets;
    float       total_monsters;
    float       found_secrets;
    float       killed_monsters;
    float       parm1;
    float       parm2;
    float       parm3;
    float       parm4;
    float       parm5;
    float       parm6;
    float       parm7;
    float       parm8;
    float       parm9;
    float       parm10;
    float       parm11;
    float       parm12;
    float       parm13;
    float       parm14;
    float       parm15;
    float       parm16;
    vec3_t      v_forward;
    vec3_t      v_up;
    vec3_t      v_right;
    float       trace_allsolid;
    float       trace_startsolid;
    float       trace_fraction;
    vec3_t      trace_endpos;
    vec3_t      trace_plane_normal;
    float       trace_plane_dist;
    int32_t     trace_ent;
    float       trace_inopen;
    float       trace_inwater;
    int32_t     msg_entity;
    q1_func_t   main;
    q1_func_t   StartFrame;
    q1_func_t   PlayerPreThink;
    q1_func_t   PlayerPostThink;
    q1_func_t   ClientKill;
    q1_func_t   ClientConnect;
    q1_func_t   PutClientInServer;
    q1_func_t   ClientDisconnect;
    q1_func_t   SetNewParms;
    q1_func_t   SetChangeParms;
} q1_globalvars_t;

/* Exact retail Quake 1 entvars_t layout */
typedef struct {
    float       modelindex;
    vec3_t      absmin;
    vec3_t      absmax;
    float       ltime;
    float       movetype;
    float       solid;
    vec3_t      origin;
    vec3_t      oldorigin;
    vec3_t      velocity;
    vec3_t      angles;
    vec3_t      avelocity;
    vec3_t      punchangle;
    q1_string_t classname;
    q1_string_t model;
    float       frame;
    float       skin;
    float       effects;
    vec3_t      mins;
    vec3_t      maxs;
    vec3_t      size;
    q1_func_t   touch;
    q1_func_t   use;
    q1_func_t   think;
    q1_func_t   blocked;
    float       nextthink;
    int32_t     groundentity;
    float       health;
    float       frags;
    float       weapon;
    q1_string_t weaponmodel;
    float       weaponframe;
    float       currentammo;
    float       ammo_shells;
    float       ammo_nails;
    float       ammo_rockets;
    float       ammo_cells;
    float       items;
    float       takedamage;
    int32_t     chain;
    float       deadflag;
    vec3_t      view_ofs;
    float       button0;
    float       button1;
    float       button2;
    float       impulse;
    float       fixangle;
    vec3_t      v_angle;
    float       idealpitch;
    q1_string_t netname;
    int32_t     enemy;
    float       flags;
    float       colormap;
    float       team;
    float       max_health;
    float       teleport_time;
    float       armortype;
    float       armorvalue;
    float       waterlevel;
    float       watertype;
    float       ideal_yaw;
    float       yaw_speed;
    int32_t     aiment;
    int32_t     goalentity;
    float       spawnflags;
    q1_string_t target;
    q1_string_t targetname;
    float       dmg_take;
    float       dmg_save;
    int32_t     dmg_inflictor;
    int32_t     owner;
    vec3_t      movedir;
    q1_string_t message;
    float       sounds;
    q1_string_t noise;
    q1_string_t noise1;
    q1_string_t noise2;
    q1_string_t noise3;
} q1_entvars_t;

_Static_assert(sizeof(q1_dstatement_t) == 8, "q1_dstatement_t size");
_Static_assert(sizeof(q1_ddef_t) == 8, "q1_ddef_t size");
_Static_assert(sizeof(q1_dfunction_t) == 36, "q1_dfunction_t size");
_Static_assert(sizeof(q1_dprograms_t) == 60, "q1_dprograms_t size");
_Static_assert(offsetof(q1_globalvars_t, SetChangeParms) == 91 * 4, "q1_globalvars_t layout");
_Static_assert(sizeof(q1_globalvars_t) == 92 * 4, "q1_globalvars_t size");
_Static_assert(offsetof(q1_entvars_t, noise3) == 104 * 4, "q1_entvars_t layout");

#define Q1_MAX_ENT_LEAFS 32

typedef struct {
    vec3_t      origin;
    vec3_t      angles;
    uint16_t    modelindex;
    uint16_t    frame;
    byte        colormap;
    byte        skin;
    byte        alpha;
    byte        scale;
    byte        drawflags;
    byte        abslight;
    int         effects;
    byte        colormod[3];
    byte        glow_size;
    byte        glow_color;
} q1_entity_state_t;

typedef struct q1_link_s {
    struct q1_link_s *prev;
    struct q1_link_s *next;
} q1_link_t;

typedef struct q1_edict_s {
    bool                free;
    q1_link_t           area;
    int                 num_leafs;
    int                 leafnums[Q1_MAX_ENT_LEAFS];
    q1_entity_state_t   baseline;
    byte                alpha;
    byte                scale;
    bool                sendinterval;
    float               freetime;
    q1_entvars_t        v;
    /* Additional fields from progs->entityfields follow v in memory. */
} q1_edict_t;

typedef struct {
    vec3_t      viewangles;
    float       forwardmove;
    float       sidemove;
    float       upmove;
    byte        buttons;
    byte        impulse;
} q1_usercmd_t;

#define Q1_IMPULSE_QUEUE_SIZE       16

typedef struct {
    uint8_t     entries[Q1_IMPULSE_QUEUE_SIZE];
    uint8_t     head;
    uint8_t     count;
} q1_impulse_queue_t;

static inline void Q1_ImpulseQueue_Clear(q1_impulse_queue_t *q)
{
    if (!q) return;
    q->head = 0;
    q->count = 0;
}

static inline bool Q1_ImpulseQueue_Push(q1_impulse_queue_t *q, int impulse)
{
    if (!q) return false;
    uint8_t val = (uint8_t)(impulse & 0xff);
    if (!val) return false;
    if (q->count >= Q1_IMPULSE_QUEUE_SIZE) {
        /* Keep queue bounded by dropping the oldest queued impulse so the latest
         * weapon-selection command in a long alias chain is never lost. */
        q->head = (uint8_t)((q->head + 1u) % Q1_IMPULSE_QUEUE_SIZE);
        q->count = Q1_IMPULSE_QUEUE_SIZE - 1u;
    }
    uint8_t tail = (uint8_t)((q->head + q->count) % Q1_IMPULSE_QUEUE_SIZE);
    q->entries[tail] = val;
    q->count++;
    return true;
}

static inline int Q1_ImpulseQueue_Pop(q1_impulse_queue_t *q)
{
    if (!q || q->count == 0) return 0;
    int val = (int)q->entries[q->head];
    q->head = (uint8_t)((q->head + 1u) % Q1_IMPULSE_QUEUE_SIZE);
    q->count--;
    return val;
}

#ifdef __cplusplus
}
#endif
