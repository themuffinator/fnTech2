/*
===========================================================================
Copyright (C) 1996-1997 Id Software, Inc.
Copyright (C) 1997-1998 Raven Software Corp.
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
#include "common/sizebuf.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* =========================================================================
 * Hexen II Protocol & Network Constants (Raven 1.11 / Portal of Praevus 1.12)
 * ========================================================================= */

#define H2_PROTOCOL_RAVEN_111           18
#define H2_PROTOCOL_RAVEN_112           19
#define H2_DEFAULT_PORT                 26900
#define H2_NET_GAME_NAME                "HEXENII"
#define H2_NET_PROTOCOL_VERSION         3

/* =========================================================================
 * HexenC VM Binary Contract (PROG_VERSION 6 + HexenC opcodes)
 * ========================================================================= */

#define H2_PROGHEADER_CRC_103           14046   /* Original v1.03 / Demo */
#define H2_PROGHEADER_CRC_111           38488   /* Retail Hexen II v1.11 */
#define H2_PROGHEADER_CRC_MP            26905   /* Portal of Praevus v1.12 */

/* HexenC extra opcodes (canonical Hexen II / FTEQCC numbering) */
#define H2_OP_FETCH_GBL_F               80
#define H2_OP_FETCH_GBL_V               81
#define H2_OP_FETCH_GBL_S               82
#define H2_OP_FETCH_GBL_E               83
#define H2_OP_FETCH_GBL_FNC             84
#define H2_OP_CSTATE                    85
#define H2_OP_CWSTATE                   86
#define H2_OP_CALL1H                    105
#define H2_OP_CALL2H                    106
#define H2_OP_CALL3H                    107
#define H2_OP_CALL4H                    108
#define H2_OP_CALL5H                    109
#define H2_OP_CALL6H                    110
#define H2_OP_CALL7H                    111
#define H2_OP_CALL8H                    112

/* =========================================================================
 * Hexen II Asset Format Constants (8-hull BSP29, RAPO v50 MDL, SPR v1/v2)
 * ========================================================================= */

#define H2_MAX_MAP_HULLS                8
#define H2_DMODEL_DISK_SIZE             80      /* 6*4 + 3*4 + 8*4 + 3*4 */

#define H2_MDL_IDENT                    MakeLittleLong('R', 'A', 'P', 'O')
#define H2_MDL_VERSION                  50
#define H2_SPR_VERSION_2                2

/* Hexen II entity hull override values (ent.hull) */
enum {
    H2_HULL_IMPLICIT        = 0,
    H2_HULL_POINT           = 1,
    H2_HULL_PLAYER          = 2,
    H2_HULL_SCORPION        = 3,
    H2_HULL_CROUCH          = 4,
    H2_HULL_HYDRA           = 5,
    H2_HULL_GOLEM           = 6,
};

/* Hexen II MDL flags (stored in mdl_t::flags) */
#define H2_MF_FIREBALL                  (1u << 8)
#define H2_MF_ICE                       (1u << 9)
#define H2_MF_MIP_MAP                   (1u << 10)
#define H2_MF_SPIT                      (1u << 11)
#define H2_MF_TRANSPARENT               (1u << 12)  /* T7G1: index 0 trans, odd 50% alpha */
#define H2_MF_SPELL                     (1u << 13)
#define H2_MF_HOLEY                     (1u << 14)  /* Cutout transparency at palette index 0 */
#define H2_MF_SPECIAL_TRANS             (1u << 15)  /* T4A4: hi nibble color, lo nibble alpha */
#define H2_MF_FACE_VIEW                 (1u << 16)  /* Billboarded poly model */
#define H2_MF_VORP_MISSILE              (1u << 17)
#define H2_MF_SET_STAFF                 (1u << 18)
#define H2_MF_MAGICMISSILE              (1u << 19)
#define H2_MF_BONESHARD                 (1u << 20)
#define H2_MF_SCARAB                    (1u << 21)
#define H2_MF_ACIDBALL                  (1u << 22)
#define H2_MF_BLOODSHOT                 (1u << 23)

/* Hexen II entity drawflags */
#define H2_MLS_MASK                     7u
#define H2_MLS_NONE                     0u
#define H2_MLS_FULLBRIGHT               1u
#define H2_MLS_POWERMODE                2u
#define H2_MLS_TORCH                    3u
#define H2_MLS_FIREFLICKER              4u
#define H2_MLS_CRYSTALGOLEM             5u
#define H2_MLS_ADDLIGHT                 6u
#define H2_MLS_ABSLIGHT                 7u

#define H2_SCALE_TYPE_MASK              24u
#define H2_SCALE_TYPE_UNIFORM           0u
#define H2_SCALE_TYPE_XYONLY            8u
#define H2_SCALE_TYPE_ZONLY             16u

#define H2_SCALE_ORIGIN_MASK            96u
#define H2_SCALE_ORIGIN_CENTER          0u
#define H2_SCALE_ORIGIN_BOTTOM          32u
#define H2_SCALE_ORIGIN_TOP             64u
#define H2_SCALE_ORIGIN_ORIGIN          96u

#define H2_DRF_TRANSLUCENT              128u

/* =========================================================================
 * Hexen II Physics, Movetypes, Solid & Entity Flags
 * ========================================================================= */

#define H2_MOVETYPE_BOUNCEMISSILE       11
#define H2_MOVETYPE_FOLLOW              12
#define H2_MOVETYPE_PUSHPULL            13
#define H2_MOVETYPE_SWIM                14

#define H2_SOLID_PHASE                  5       /* Passes through FL_MONSTER & MOVETYPE_WALK */

#define H2_FL_MOVECHAIN_ANGLE           (1u << 15)
#define H2_FL_HUNTFACE                  (1u << 16)
#define H2_FL_NOZ                       (1u << 17)
#define H2_FL_SET_MODELINDEX            (1u << 18)
#define H2_FL_CLASS_DEPENDENT           (1u << 21)
#define H2_FL_HUBSAVERESET              (1u << 20)
#define H2_FL_SPECIAL_ABILITY1          (1u << 22)
#define H2_FL_SPECIAL_ABILITY2          (1u << 23)

/* Hexen II Entity Effects (EF_*) */
#define H2_EF_BRIGHTFIELD               1
#define H2_EF_MUZZLEFLASH               2
#define H2_EF_BRIGHTLIGHT               4
#define H2_EF_DIMLIGHT                  8
#define H2_EF_DARKLIGHT                 16
#define H2_EF_DARKFIELD                 32
#define H2_EF_LIGHT                     64
#define H2_EF_NODRAW                    128

/* =========================================================================
 * Hexen II Player Classes & Artifacts
 * ========================================================================= */

enum {
    H2_CLASS_NONE           = 0,
    H2_CLASS_PALADIN        = 1,
    H2_CLASS_CRUSADER       = 2,
    H2_CLASS_NECROMANCER    = 3,
    H2_CLASS_ASSASSIN       = 4,
    H2_CLASS_DEMONESS       = 5,    /* Portal of Praevus */
    H2_NUM_CLASSES          = 5
};

/* 15 Artifacts (inventory impulse = 100 + index) */
#define H2_NUM_ARTIFACTS                15

/* =========================================================================
 * Hexen II Wire Protocol (Protocol 18 Raven 1.11 / Protocol 19 Raven 1.12)
 * ========================================================================= */

/* Server -> client messages specific to Hexen II (34..53) */
enum {
    H2_SVC_PARTICLE2            = 34,
    H2_SVC_CUTSCENE             = 35,
    H2_SVC_MIDI_NAME            = 36,
    H2_SVC_UPDATECLASS          = 37,
    H2_SVC_PARTICLE3            = 38,
    H2_SVC_PARTICLE4            = 39,
    H2_SVC_SET_VIEW_FLAGS       = 40,
    H2_SVC_CLEAR_VIEW_FLAGS     = 41,
    H2_SVC_START_EFFECT         = 42,
    H2_SVC_END_EFFECT           = 43,
    H2_SVC_PLAQUE               = 44,
    H2_SVC_PARTICLE_EXPLOSION   = 45,
    H2_SVC_SET_VIEW_TINT        = 46,
    H2_SVC_REFERENCE            = 47,
    H2_SVC_CLEAR_EDICTS         = 48,
    H2_SVC_UPDATE_INV           = 49,
    H2_SVC_SETANGLE_INTERPOLATE = 50,
    H2_SVC_UPDATE_KINGOFHILL    = 51,
    H2_SVC_TOGGLE_STATBAR       = 52,
    H2_SVC_SOUND_UPDATE_POS     = 53,
};

/* Client -> server messages specific to Hexen II */
enum {
    H2_CLC_INV_SELECT           = 5,
    H2_CLC_GET_EFFECT           = 6,
    H2_CLC_FRAME                = 7,
};

/* Hexen II Protocol 18/19 Entity Update Bits (UH2_*) */
#define H2_U_MOREBITS                   (1u << 0)
#define H2_U_ORIGIN1                    (1u << 1)
#define H2_U_ORIGIN2                    (1u << 2)
#define H2_U_ORIGIN3                    (1u << 3)
#define H2_U_ANGLE2                     (1u << 4)
#define H2_U_NOLERP                     (1u << 5)
#define H2_U_FRAME                      (1u << 6)
#define H2_U_SIGNAL                     (1u << 7)

#define H2_U_ANGLE1                     (1u << 8)
#define H2_U_ANGLE3                     (1u << 9)
#define H2_U_MODEL                      (1u << 10)
#define H2_U_CLEAR_ENTITIES             (1u << 11)
#define H2_U_LONGENTITY                 (1u << 14)
#define H2_U_EVENMORE                   (1u << 15)

#define H2_U_SKIN                       (1u << 16)  /* sends skin + drawflags */
#define H2_U_EFFECTS                    (1u << 17)
#define H2_U_SCALE                      (1u << 18)  /* sends scale + abslight */
#define H2_U_COLORMAP                   (1u << 19)

/* Hexen II Clientdata extra bit */
#define H2_SU_IDEALROLL                 (1u << 8)

/* Hexen II Temp Entity Stream IDs */
enum {
    H2_TE_STREAM_LIGHTNING_SMALL    = 24,
    H2_TE_STREAM_CHAIN              = 25,
    H2_TE_STREAM_SUNSTAFF1          = 26,
    H2_TE_STREAM_SUNSTAFF2          = 27,
    H2_TE_STREAM_LIGHTNING          = 28,
    H2_TE_STREAM_COLORBEAM          = 29,
    H2_TE_STREAM_ICECHUNKS          = 30,
    H2_TE_STREAM_GAZE               = 31,
    H2_TE_STREAM_FAMINE             = 32,
    H2_TE_PARTICLEEXPLOSION         = 33,
};

/* Hexen II Client Effects (CE_*) */
enum {
    H2_CE_NONE                      = 0,
    H2_CE_RAIN                      = 1,
    H2_CE_FOUNTAIN                  = 2,
    H2_CE_QUAKE                     = 3,
    H2_CE_WHITE_SMOKE               = 4,
    H2_CE_BLUESPARK                 = 5,
    H2_CE_YELLOWSPARK               = 6,
    H2_CE_SM_CIRCLE_EXP             = 7,
    H2_CE_BG_CIRCLE_EXP             = 8,
    H2_CE_SM_WHITE_FLASH            = 9,
    H2_CE_WHITE_FLASH               = 10,
    H2_CE_YELLOWRED_FLASH           = 11,
    H2_CE_BLUE_FLASH                = 12,
    H2_CE_SM_BLUE_FLASH             = 13,
    H2_CE_RED_FLASH                 = 14,
    H2_CE_SM_EXPLOSION              = 15,
    H2_CE_LG_EXPLOSION              = 16,
    H2_CE_FLOOR_EXPLOSION           = 17,
    H2_CE_RIDER_DEATH               = 18,
    H2_CE_BLUE_EXPLOSION            = 19,
    H2_CE_GREEN_SMOKE               = 20,
    H2_CE_GREY_SMOKE                = 21,
    H2_CE_RED_SMOKE                 = 22,
    H2_CE_SLOW_WHITE_SMOKE          = 23,
    H2_CE_REDSPARK                  = 24,
    H2_CE_GREENSPARK                = 25,
    H2_CE_TELESMK1                  = 26,
    H2_CE_TELESMK2                  = 27,
    H2_CE_ICEHIT                    = 28,
    H2_CE_MEDUSA_HIT                = 29,
    H2_CE_MEZZO_REFLECT             = 30,
    H2_CE_FLOOR_EXPLOSION2          = 31,
    H2_CE_XBOW_EXPLOSION            = 32,
    H2_CE_NEW_EXPLOSION             = 33,
    H2_CE_MAGIC_MISSILE_EXPLOSION   = 34,
    H2_CE_GHOST                     = 35,
    H2_CE_BONE_EXPLOSION            = 36,
    H2_CE_REDCLOUD                  = 37,
    H2_CE_TELEPORTERPUFFS           = 38,
    H2_CE_TELEPORTERBODY            = 39,
    H2_CE_BONESHARD                 = 40,
    H2_CE_BONESHRAPNEL              = 41,
    H2_CE_FLAMESTREAM               = 42,
    H2_CE_SNOW                      = 43,
    H2_CE_GRAVITYWELL               = 44,
    H2_CE_BLDRN_EXPL                = 45,
    H2_CE_ACID_MUZZFL               = 46,
    H2_CE_ACID_HIT                  = 47,
    H2_CE_FIREWALL_SMALL            = 48,
    H2_CE_FIREWALL_MEDIUM           = 49,
    H2_CE_FIREWALL_LARGE            = 50,
    H2_CE_LBALL_EXPL                = 51,
    H2_CE_ACID_SPLAT                = 52,
    H2_CE_ACID_EXPL                 = 53,
    H2_CE_FBOOM                     = 54,
    H2_CE_CHUNK                     = 55,
    H2_CE_BOMB                      = 56,
    H2_CE_BRN_BOUNCE                = 57,
    H2_CE_LSHOCK                    = 58,
    H2_CE_FLAMEWALL                 = 59,
    H2_CE_FLAMEWALL2                = 60,
    H2_CE_FLOOR_EXPLOSION3          = 61,
    H2_CE_ONFIRE                    = 62,
    H2_CE_MAX                       = 63,
};

/* =========================================================================
 * Hexen II Client Stat Indices (stored in q1_cl.stats[H2_STAT_*])
 * ========================================================================= */

enum {
    H2_STAT_LEVEL               = 32,
    H2_STAT_INTELLIGENCE        = 33,
    H2_STAT_WISDOM              = 34,
    H2_STAT_STRENGTH            = 35,
    H2_STAT_DEXTERITY           = 36,
    H2_STAT_BLUEMANA            = 37,
    H2_STAT_GREENMANA           = 38,
    H2_STAT_EXPERIENCE          = 39,
    H2_STAT_CNT_FIRST           = 40,   /* 15 artifacts: 40..54 */
    H2_STAT_CNT_TORCH           = 40,
    H2_STAT_CNT_H_BOOST         = 41,
    H2_STAT_CNT_SH_BOOST        = 42,
    H2_STAT_CNT_MANA_BOOST      = 43,
    H2_STAT_CNT_TELEPORT        = 44,
    H2_STAT_CNT_TOME            = 45,
    H2_STAT_CNT_SUMMON          = 46,
    H2_STAT_CNT_INVISIBILITY    = 47,
    H2_STAT_CNT_GLYPH           = 48,
    H2_STAT_CNT_HASTE           = 49,
    H2_STAT_CNT_BLAST           = 50,
    H2_STAT_CNT_POLYMORPH       = 51,
    H2_STAT_CNT_FLIGHT          = 52,
    H2_STAT_CNT_CUBEOFFORCE     = 53,
    H2_STAT_CNT_INVINCIBILITY   = 54,
    H2_STAT_ARTIFACT_ACTIVE     = 55,
    H2_STAT_ARTIFACT_LOW        = 56,
    H2_STAT_MOVETYPE            = 57,
    H2_STAT_CAMERAMODE          = 58,
    H2_STAT_HASTED              = 59,   /* fixed-point * 100 */
    H2_STAT_INVENTORY           = 60,
    H2_STAT_RINGS_ACTIVE        = 61,
    H2_STAT_RINGS_LOW           = 62,
    H2_STAT_ARMOUR1             = 63,   /* armor_helmet */
    H2_STAT_ARMOUR2             = 64,   /* armor_amulet */
    H2_STAT_ARMOUR3             = 65,   /* armor_breastplate */
    H2_STAT_ARMOUR4             = 66,   /* armor_bracer */
    H2_STAT_FLIGHT_T            = 67,
    H2_STAT_WATER_T             = 68,
    H2_STAT_TURNING_T           = 69,
    H2_STAT_REGEN_T             = 70,
    H2_STAT_MAXHEALTH           = 71,
    H2_STAT_MAXMANA             = 72,
    H2_STAT_FLAGS               = 73,
    H2_STAT_OBJECTIVE1          = 74,
    H2_STAT_OBJECTIVE2          = 75,
    H2_STAT_PLAYERCLASS         = 76,
    H2_STAT_KINGOFHILL          = 77,
};

/* =========================================================================
 * Hexen II Strings, Puzzles, Objectives & Maplist (src/q1/h2_strings.c)
 * ========================================================================= */

void        H2_Strings_Init(void);
void        H2_Strings_Shutdown(void);
bool        H2_Strings_LoadFromMemory(const char *data, size_t len);
const char *H2_Strings_Get(int index_0based);
int         H2_Strings_Count(void);

bool        H2_Puzzles_LoadFromMemory(const char *data, size_t len);
const char *H2_Puzzles_GetDisplayName(const char *puzzle_id);

bool        H2_InfoList_LoadFromMemory(const char *data, size_t len);
const char *H2_InfoList_Get(int index_0based);
int         H2_InfoList_Count(void);

bool        H2_MapList_LoadFromMemory(const char *data, size_t len);
const char *H2_MapList_ProgsForMap(const char *mapname);

const char *H2_ClassName(int class_id);
const char *H2_DifficultyName(int class_id, int skill);

/* Hexen II skin transparency helpers (T7G1 / T4A4 / Holey-0) */
bool        H2_UnpackSkinRGBA(const byte *src, int width, int height,
                              int mdl_flags, byte *dst_rgba, bool *out_has_alpha);

/* Hexen II Armor Class calculation (matches retail Hexen II sbar.c) */
int         H2_CalcArmorValue(int class_id, const int armor_pieces[4]);

struct q1_client_s;

/* Hexen II Client Effects & Status Bar / Menus entrypoints */
void        H2_CL_InitEffects(void);
void        H2_CL_ClearEffects(void);
void        H2_CL_ParseStartEffectMsg(sizebuf_t *msg);
void        H2_CL_ParseEndEffectMsg(sizebuf_t *msg);
void        H2_CL_RunEffects(void);
void        H2_CL_PlayMidiTrack(const char *midi_name);

void        H2_Sbar_Init(void);
void        H2_Sbar_RegisterMedia(void);
void        H2_Sbar_Draw(void);
void        H2_Sbar_ToggleBar(void);
void        H2_Sbar_SetPlaque(const char *text);

void        H2_Menu_Init(void);
void        H2_Menu_RegisterMedia(void);
void        H2_Menu_Open(int page);
void        H2_Menu_Close(void);
bool        H2_Menu_IsOpen(void);
void        H2_Menu_Draw(void);
void        H2_Menu_KeyEvent(int key, bool down);
void        H2_Menu_CharEvent(int ch);

/* Hexen II Inventory Wire Helpers (Protocol 18/19 SVC_UPDATE_INV) */
void        H2_SV_WriteInventoryUpdate(struct q1_client_s *cl, sizebuf_t *msg, bool force_all);
void        H2_CL_ParseInventoryUpdate(sizebuf_t *msg);

/* Hexen II Hub Save / Transition helpers */
void        H2_Hub_ClearTempSaves(void);
bool        H2_Hub_SaveCurrentLevel(void);
bool        H2_Hub_LoadLevelIfExists(const char *mapname);
bool        H2_Hub_CopyTempToSlot(const char *slot_name);
bool        H2_Hub_CopySlotToTemp(const char *slot_name);

#ifdef __cplusplus
}
#endif
