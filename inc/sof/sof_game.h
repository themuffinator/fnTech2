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
 * Clean-room Soldier of Fortune (2000) built-in server runtime and HUD
 * stat contract. Architecture-neutral (runs on Win64, Win32, Linux, macOS).
 */

#pragma once

#include "shared/shared.h"
#include "shared/game.h"
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* -------------------------------------------------------------------------
 * Soldier of Fortune weapons & equipment
 * ------------------------------------------------------------------------- */
typedef enum {
    SOF_WEAP_NONE = 0,
    SOF_WEAP_KNIFE = 1,
    SOF_WEAP_PISTOL1 = 2,      /* 9mm "Black Panther" */
    SOF_WEAP_PISTOL2 = 3,      /* .44 "Silver Talon" */
    SOF_WEAP_SHOTGUN = 4,      /* B-42 "Berserker" Combat Shotgun */
    SOF_WEAP_SMG = 5,          /* Raptor / T-31 Suppressed SMG */
    SOF_WEAP_ASSAULT = 6,      /* M-75 Guardian Assault Rifle + GL */
    SOF_WEAP_SNIPER = 7,       /* Eagle Eye Suppressed Sniper Rifle */
    SOF_WEAP_SLUGGER = 8,      /* H-24 Heavy Hitter Slugthrower */
    SOF_WEAP_MPG = 9,          /* R-22 Microwave Pulse Gun */
    SOF_WEAP_FLAMEGUN = 10,    /* M343D Flamegun */
    SOF_WEAP_ROCKET = 11,      /* M202A2 FLASH Rocket Launcher */
    SOF_WEAP_MACHINEGUN = 12,  /* Heavy Machine Gun */
    SOF_WEAP_COUNT
} sof_weapon_id_t;

typedef enum {
    SOF_ITEM_NONE = 0,
    SOF_ITEM_FLASHPAK = 1,
    SOF_ITEM_GRENADE = 2,
    SOF_ITEM_C4 = 3,
    SOF_ITEM_MEDKIT = 4,
    SOF_ITEM_NVG = 5,
    SOF_ITEM_COUNT
} sof_item_id_t;

/* Regional hit zones (GHOUL-style multi-zone damage model) */
typedef enum {
    SOF_HITZONE_NONE = 0,
    SOF_HITZONE_HEAD = 1,
    SOF_HITZONE_NECK = 2,
    SOF_HITZONE_CHEST = 3,
    SOF_HITZONE_STOMACH = 4,
    SOF_HITZONE_GROIN = 5,
    SOF_HITZONE_ARM = 6,
    SOF_HITZONE_LEG = 7
} sof_hitzone_t;

/* -------------------------------------------------------------------------
 * Shared player_state_t::stats[] slots for the native SoF HUD
 * Keep STAT_HEALTH (1), STAT_AMMO (3), STAT_ARMOR (5), STAT_FRAGS (14),
 * STAT_LAYOUTS (13) compatible with standard Q2 conventions.
 * ------------------------------------------------------------------------- */
#define SOF_STAT_HEALTH         STAT_HEALTH      /* 1 */
#define SOF_STAT_CLIP           STAT_AMMO        /* 3: rounds in current magazine */
#define SOF_STAT_ARMOR          STAT_ARMOR       /* 5 */
#define SOF_STAT_FRAGS          STAT_FRAGS       /* 14 */
#define SOF_STAT_WEAPON         18               /* sof_weapon_id_t */
#define SOF_STAT_RESERVE        19               /* reserve ammo for current weapon */
#define SOF_STAT_ITEM           20               /* sof_item_id_t */
#define SOF_STAT_ITEM_COUNT     21               /* active equipment count */
#define SOF_STAT_NOISE          22               /* 0..100 stealth/noise meter */
#define SOF_STAT_KILLS          23               /* enemies neutralized */
#define SOF_STAT_TOTAL_ENEMIES  24               /* total hostiles in level */
#define SOF_STAT_HOSTAGES_LOST  25               /* civilian casualties */
#define SOF_STAT_MAX_HOSTAGES   26               /* mission max casualties */
#define SOF_STAT_FLAGS          27               /* SOF_HUDFLAG_* bitmask */
#define SOF_STAT_HITZONE        28               /* last sof_hitzone_t hit */
#define SOF_STAT_OWNED_WEAPS    29               /* bitmask of owned weapons (1<<id) */

#define SOF_HUDFLAG_SCOPE       (1 << 0)
#define SOF_HUDFLAG_NVG         (1 << 1)
#define SOF_HUDFLAG_OBJECTIVES  (1 << 2)
#define SOF_HUDFLAG_SCOREBOARD  (1 << 3)
#define SOF_HUDFLAG_FLASHED     (1 << 4)
#define SOF_HUDFLAG_RELOADING   (1 << 5)

typedef struct {
    sof_weapon_id_t id;
    const char      *name;
    const char      *short_name;
    const char      *icon;
    const char      *view_model;
    int             clip_size;
    int             max_reserve;
    int             damage;
    int             fire_ms;
    int             pellets;
    float           spread;
    bool            uses_ammo;
    bool            is_explosive;
} sof_weapon_def_t;

const sof_weapon_def_t *SoF_GetWeaponDef(sof_weapon_id_t id);
const char *SoF_ItemName(sof_item_id_t id);
const char *SoF_ItemIcon(sof_item_id_t id);
const char *SoF_HitZoneName(sof_hitzone_t zone);

/* Server entry point for FNTECH2_MODULE_ABI_SOF */
const game_export_t *GetSoFGameAPI(const game_import_t *import);

/* Engine-internal TE_SPLASH magic color for SoF tactical/equipment/weather effects */
#define SOF_TE_SPLASH_MAGIC     0xFC
#define SOF_TE_SPLASH_FLASHPAK  1
#define SOF_TE_SPLASH_FLAME     2
#define SOF_TE_SPLASH_GLASS     3
#define SOF_TE_SPLASH_RAIN      4
#define SOF_TE_SPLASH_SNOW      5
#define SOF_TE_SPLASH_STEAM     6

#ifdef __cplusplus
}
#endif
