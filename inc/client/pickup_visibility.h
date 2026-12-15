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

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    PICKUP_VISIBILITY_GAME_Q2 = 0, /* Quake II & Quake II Rerelease */
    PICKUP_VISIBILITY_GAME_Q1 = 1  /* Quake & Quake Rerelease */
} pickup_visibility_game_t;

typedef enum {
    PICKUP_VISIBILITY_MODE_OFF = 0,
    PICKUP_VISIBILITY_MODE_ALWAYS = 1,
    PICKUP_VISIBILITY_MODE_MULTIPLAYER = 2
} pickup_visibility_mode_t;

/*
 * Arena-Quake color-coded pickup and held-weapon families for q1, q1re, q2,
 * and q2re.
 *
 * Values fit inside uint8_t so model precache caches stay compact.
 */
typedef enum {
    PICKUP_VISIBILITY_FAMILY_NONE = 0,

    /* Health: mint -> yellow -> orange -> mega azure blue */
    PICKUP_VISIBILITY_FAMILY_HEALTH_STIMPACK,
    PICKUP_VISIBILITY_FAMILY_HEALTH_MEDIUM,
    PICKUP_VISIBILITY_FAMILY_HEALTH_LARGE,
    PICKUP_VISIBILITY_FAMILY_HEALTH_MEGA,

    /* Armor: shard/green -> yellow -> red + energy aqua/emerald shields */
    PICKUP_VISIBILITY_FAMILY_ARMOR_SHARD,
    PICKUP_VISIBILITY_FAMILY_ARMOR_JACKET,
    PICKUP_VISIBILITY_FAMILY_ARMOR_COMBAT,
    PICKUP_VISIBILITY_FAMILY_ARMOR_BODY,
    PICKUP_VISIBILITY_FAMILY_ARMOR_SCREEN,
    PICKUP_VISIBILITY_FAMILY_ARMOR_SHIELD,

    /* Weapons and matching ammunition */
    PICKUP_VISIBILITY_FAMILY_WEAPON_BLASTER,
    PICKUP_VISIBILITY_FAMILY_WEAPON_CHAINFIST,
    PICKUP_VISIBILITY_FAMILY_WEAPON_GRAPPLE,
    PICKUP_VISIBILITY_FAMILY_WEAPON_SHOTGUN,
    PICKUP_VISIBILITY_FAMILY_WEAPON_SUPER_SHOTGUN,
    PICKUP_VISIBILITY_FAMILY_WEAPON_MACHINEGUN,
    PICKUP_VISIBILITY_FAMILY_WEAPON_CHAINGUN,
    PICKUP_VISIBILITY_FAMILY_WEAPON_ETF_RIFLE,
    PICKUP_VISIBILITY_FAMILY_WEAPON_GRENADE_LAUNCHER,
    PICKUP_VISIBILITY_FAMILY_WEAPON_PROX_LAUNCHER,
    PICKUP_VISIBILITY_FAMILY_WEAPON_ROCKET_LAUNCHER,
    PICKUP_VISIBILITY_FAMILY_WEAPON_HYPERBLASTER,
    PICKUP_VISIBILITY_FAMILY_WEAPON_IONRIPPER,
    PICKUP_VISIBILITY_FAMILY_WEAPON_PLASMA_BEAM,
    PICKUP_VISIBILITY_FAMILY_WEAPON_RAILGUN,
    PICKUP_VISIBILITY_FAMILY_WEAPON_PHALANX,
    PICKUP_VISIBILITY_FAMILY_WEAPON_BFG,
    PICKUP_VISIBILITY_FAMILY_WEAPON_DISRUPTOR,
    PICKUP_VISIBILITY_FAMILY_AMMO_TESLA,
    PICKUP_VISIBILITY_FAMILY_AMMO_TRAP,
    PICKUP_VISIBILITY_FAMILY_AMMO_NUKE,
    PICKUP_VISIBILITY_FAMILY_WEAPON_OTHER,
    PICKUP_VISIBILITY_FAMILY_AMMO_OTHER,

    /* Powerups, holdables, CTF techs and runes */
    PICKUP_VISIBILITY_FAMILY_POWERUP_QUAD,
    PICKUP_VISIBILITY_FAMILY_POWERUP_INVULNERABILITY,
    PICKUP_VISIBILITY_FAMILY_POWERUP_QUADFIRE,
    PICKUP_VISIBILITY_FAMILY_POWERUP_DOUBLE,
    PICKUP_VISIBILITY_FAMILY_POWERUP_INVISIBILITY,
    PICKUP_VISIBILITY_FAMILY_POWERUP_ENVIRO,
    PICKUP_VISIBILITY_FAMILY_POWERUP_BREATHER,
    PICKUP_VISIBILITY_FAMILY_POWERUP_ADRENALINE,
    PICKUP_VISIBILITY_FAMILY_POWERUP_HEAD,
    PICKUP_VISIBILITY_FAMILY_POWERUP_SUPPLY,
    PICKUP_VISIBILITY_FAMILY_POWERUP_GOGGLES,
    PICKUP_VISIBILITY_FAMILY_POWERUP_SILENCER,
    PICKUP_VISIBILITY_FAMILY_POWERUP_FLASHLIGHT,
    PICKUP_VISIBILITY_FAMILY_POWERUP_DEFENDER,
    PICKUP_VISIBILITY_FAMILY_POWERUP_HUNTER,
    PICKUP_VISIBILITY_FAMILY_POWERUP_VENGEANCE,
    PICKUP_VISIBILITY_FAMILY_POWERUP_DOPPELGANGER,
    PICKUP_VISIBILITY_FAMILY_POWERUP_TAG_TOKEN,
    PICKUP_VISIBILITY_FAMILY_POWERUP_TELEPORTER,
    PICKUP_VISIBILITY_FAMILY_TECH_RESISTANCE,
    PICKUP_VISIBILITY_FAMILY_TECH_STRENGTH,
    PICKUP_VISIBILITY_FAMILY_TECH_HASTE,
    PICKUP_VISIBILITY_FAMILY_TECH_REGENERATION,
    PICKUP_VISIBILITY_FAMILY_POWERUP_OTHER,

    /* Keys and mission objectives */
    PICKUP_VISIBILITY_FAMILY_KEY_RED,
    PICKUP_VISIBILITY_FAMILY_KEY_GREEN,
    PICKUP_VISIBILITY_FAMILY_KEY_BLUE,
    PICKUP_VISIBILITY_FAMILY_KEY_YELLOW,
    PICKUP_VISIBILITY_FAMILY_KEY_SILVER,
    PICKUP_VISIBILITY_FAMILY_KEY_POWER_CORE,
    PICKUP_VISIBILITY_FAMILY_KEY_EXPLOSIVE,
    PICKUP_VISIBILITY_FAMILY_KEY_GOLD,

    PICKUP_VISIBILITY_FAMILY_COUNT
} pickup_visibility_family_t;

/*
 * Returns true when `model_path` is a dual-use Q2 weapon/mine model
 * (g_trap / g_nuke) that is a pickup only when EF_ROTATE is set and a live
 * deployed device when stationary.
 */
bool PickupVisibilityRequiresRotate(pickup_visibility_game_t game,
                                    const char *model_path);

/*
 * Classifies one world pickup model path for the requested game lineage.
 * `skinnum` resolves multi-tier shared models such as Quake 1 `progs/armor.mdl`
 * (0 = green, 1 = yellow, 2 = red).  `has_rotate` gates dual-use Q2 models
 * (`g_trap`, `g_nuke`) so live deployed traps/bombs stay untouched.
 */
pickup_visibility_family_t PickupVisibilityClassifyModelForGame(
    pickup_visibility_game_t game,
    const char *model_path,
    int skinnum,
    bool has_rotate);

/* Convenience wrapper for Quake II / Quake II Rerelease static model paths. */
pickup_visibility_family_t PickupVisibilityClassifyModel(const char *model_path);

/*
 * Classifies a third-person carried weapon model name (Q2 `#w_*.md2`,
 * `a_grenades.md2`, `players/male/w_railgun.md5mesh`, or Q1 `progs/w_*.mdl`,
 * `progs/vw_*.mdl`, `progs/v_*.mdl` viewmodel name, `progs/playham.mdl`).
 */
pickup_visibility_family_t PickupVisibilityClassifyVwepForGame(
    pickup_visibility_game_t game,
    const char *vwep_name);

/* Convenience wrapper for Quake II / Quake II Rerelease VWep names. */
pickup_visibility_family_t PickupVisibilityClassifyVwep(const char *vwep_name);

/*
 * Classifies a Quake 1 / Q1RE `ent->v.weapon` bitmask (including standard id1,
 * Hipnotic, and Rogue weapon bits) into the matching weapon family.
 */
pickup_visibility_family_t PickupVisibilityClassifyQ1WeaponBits(uint32_t weapon_bits);

/*
 * Infers a Quake 1 / Q1RE player's held weapon family from a weapon firing
 * sound path (used on remote NetQuake servers where protocol 15 does not
 * transmit other players' active weapon slot).
 */
pickup_visibility_family_t PickupVisibilityClassifyQ1Sound(const char *sound_path);

/*
 * Resolves whether pickup or vwep shading is active for the configured mode
 * (`0` = off, `1` = always, `2` = multiplayer only) and session state.
 */
bool PickupVisibilityModeActive(int mode, bool is_multiplayer);

/*
 * Writes the sRGB-space tint color (0..1 per channel) for `family` into
 * `out_rgb` and returns true.  Returns false (zeroing `out_rgb` when non-NULL)
 * for NONE or out-of-range values.
 */
bool PickupVisibilityColor(pickup_visibility_family_t family,
                           float out_rgb[3]);

/*
 * Packs `family` and clamped `strength` (0..1) into RGBA8 bytes suitable for
 * entity_t.rgba with RF_ITEM_COLORIZE.  Returns false when family is invalid
 * or strength produces zero alpha.
 */
bool PickupVisibilityColorRGBA8(pickup_visibility_family_t family,
                                float strength,
                                uint8_t out_rgba[4]);

/* Diagnostic / test name for a family. */
const char *PickupVisibilityFamilyName(pickup_visibility_family_t family);

#ifdef __cplusplus
}
#endif
