/*
Copyright (C) 2026 fnTech2 contributors

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
GNU General Public License for more details.

You should have received a copy of the GNU General Public License along
with this program; if not, write to the Free Software Foundation, Inc.,
51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.
*/

#pragma once

#include "shared/shared.h"
#include "shared/game.h"

/* Default retail Daikatana multiplayer UDP port */
#define DK_DEFAULT_PORT         27992

/*
 * Daikatana HUD & progression stats packed into player_state_t::stats[]
 * (slots 32..55 are available under Q2PRO extended v2 where MAX_STATS == 64).
 */
#define DK_STAT_EPISODE         32  /* 1..4 */
#define DK_STAT_WEAPON_ID       33  /* dk_weapon_id_t */
#define DK_STAT_WEAPON_SLOT     34  /* 0..5 = episode slots 1..6, 6 = Daikatana */
#define DK_STAT_WEAPONS_LO      35  /* low 16 bits of owned weapons bitmask */
#define DK_STAT_WEAPONS_HI      36  /* high 16 bits of owned weapons bitmask */
#define DK_STAT_MAX_HEALTH      37
#define DK_STAT_MAX_ARMOR       38
#define DK_STAT_XP              39  /* clamped 0..32767 */
#define DK_STAT_XP_LEVEL        40  /* 0..25 */
#define DK_STAT_BOOST_POINTS    41  /* unspent stat points */
#define DK_STAT_BOOST_POWER     42  /* 0..5 */
#define DK_STAT_BOOST_ATTACK    43  /* 0..5 */
#define DK_STAT_BOOST_SPEED     44  /* 0..5 */
#define DK_STAT_BOOST_ACRO      45  /* 0..5 */
#define DK_STAT_BOOST_VITALITY  46  /* 0..5 */
#define DK_STAT_SAVEGEMS        47
#define DK_STAT_SUPERFLY_HP     48  /* 0 if absent, >0 if active */
#define DK_STAT_MIKIKO_HP       49  /* 0 if absent, >0 if active */
#define DK_STAT_SIDEKICK_CMD    50  /* 0=come/follow, 1=stay, 2=attack */
#define DK_STAT_SECRETS_FOUND   51
#define DK_STAT_SECRETS_TOTAL   52
#define DK_STAT_MONSTERS_KILLED 53
#define DK_STAT_MONSTERS_TOTAL  54
#define DK_STAT_DEATHMATCH      55

typedef enum {
    DK_WEAP_NONE = 0,

    /* Episode 1 — San Francisco 2455 AD */
    DK_WEAP_DISRUPTOR,
    DK_WEAP_IONBLASTER,
    DK_WEAP_C4,
    DK_WEAP_SHOTCYCLER,
    DK_WEAP_SIDEWINDER,
    DK_WEAP_SHOCKWAVE,

    /* Episode 2 — Ancient Greece 1200 BC */
    DK_WEAP_DISCUS,
    DK_WEAP_VENOMOUS,
    DK_WEAP_SUNFLARE,
    DK_WEAP_HAMMER,
    DK_WEAP_TRIDENT,
    DK_WEAP_ZEUS,

    /* Episode 3 — Dark Ages Norway 995 AD */
    DK_WEAP_SILVERCLAW,
    DK_WEAP_BOLTER,
    DK_WEAP_STAVROS,
    DK_WEAP_BALLISTA,
    DK_WEAP_WYNDRAX,
    DK_WEAP_NIGHTMARE,

    /* Episode 4 — Alcatraz 2030 AD */
    DK_WEAP_GLOCK,
    DK_WEAP_SLUGGER,
    DK_WEAP_KINETICORE,
    DK_WEAP_RIPGUN,
    DK_WEAP_NOVABEAM,
    DK_WEAP_METAMASER,

    /* Universal — The Daikatana */
    DK_WEAP_DAIKATANA,

    DK_WEAP_COUNT
} dk_weapon_id_t;

typedef enum {
    DK_FIRE_MELEE = 0,
    DK_FIRE_HITSCAN,
    DK_FIRE_PROJECTILE,
    DK_FIRE_BEAM
} dk_fire_mode_t;

typedef struct {
    dk_weapon_id_t  id;
    int             episode;            /* 1..4, or 0 for universal (Daikatana) */
    int             slot;               /* 0..5 episode slots, 6 = Daikatana */
    const char      *classname;         /* e.g. "weapon_ionblaster" */
    const char      *display_name;      /* e.g. "Ion Blaster" */
    const char      *ammo_classname;    /* e.g. "ammo_ionpack", or NULL for melee */
    const char      *view_model;        /* e.g. "models/e1/w_ionblaster.dkm" */
    const char      *world_model;       /* e.g. "models/e1/a_ion.dkm" */
    const char      *ammo_model;        /* e.g. "models/e1/wa_ion.dkm" */
    const char      *fire_sound;        /* e.g. "e1/we_ionfire.wav" */
    const char      *hud_icon;          /* optional icon name under pics/ */
    dk_fire_mode_t  fire_mode;
    int             damage;
    int             ammo_max;
    int             ammo_per_use;
    int             initial_ammo;
    float           speed;
    float           range;
    float           fire_interval;      /* seconds between shots */
    int             pellets;            /* >1 for shotgun spread */
    float           splash_radius;
} dk_weapon_static_t;

const dk_weapon_static_t *DK_GetStaticWeaponInfo(int id);
int DK_FindWeaponByClassname(const char *classname);
int DK_FindWeaponByAmmoClassname(const char *ammo_classname);
int DK_FindWeaponForEpisodeSlot(int episode, int slot);

/* Entry point for fnTech2's built-in clean-room Daikatana server runtime. */
game_export_t *DK_GetGameAPI(game_import_t *import);

/* Engine-internal TE_SPLASH magic color for Daikatana weather & episode ambience */
#define DK_TE_SPLASH_MAGIC      0xFB
#define DK_TE_SPLASH_RAIN       1
#define DK_TE_SPLASH_SNOW       2
#define DK_TE_SPLASH_COMPLEX    3
