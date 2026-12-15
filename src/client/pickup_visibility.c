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

/*
 * pickup_visibility.c -- client-state-free classification and arena-Quake
 * palette for colored world pickups and third-person held weapons across
 * Quake (q1), Quake Rerelease (q1re), Quake II (q2), and Quake II Rerelease
 * (q2re).
 */

#include "client/pickup_visibility.h"

#include <math.h>
#include <stddef.h>
#include <string.h>

typedef struct {
    const char *name;
    float color[3];
} pickup_visibility_entry_t;

/* Indexed directly by pickup_visibility_family_t. */
static const pickup_visibility_entry_t
    pickup_visibility_entries[PICKUP_VISIBILITY_FAMILY_COUNT] = {
    [PICKUP_VISIBILITY_FAMILY_NONE] = { "none", { 0.00f, 0.00f, 0.00f } },

    /* Health: mint -> yellow -> orange -> mega azure blue */
    [PICKUP_VISIBILITY_FAMILY_HEALTH_STIMPACK] =
        { "health_stimpack", { 0.36f, 0.96f, 0.34f } },
    [PICKUP_VISIBILITY_FAMILY_HEALTH_MEDIUM] =
        { "health_medium", { 1.00f, 0.90f, 0.06f } },
    [PICKUP_VISIBILITY_FAMILY_HEALTH_LARGE] =
        { "health_large", { 1.00f, 0.34f, 0.02f } },
    [PICKUP_VISIBILITY_FAMILY_HEALTH_MEGA] =
        { "health_mega", { 0.04f, 0.32f, 1.00f } },

    /* Armor: Quake green/yellow/red hierarchy + energy aqua/emerald shields */
    [PICKUP_VISIBILITY_FAMILY_ARMOR_SHARD] =
        { "armor_shard", { 0.28f, 0.96f, 0.24f } },
    [PICKUP_VISIBILITY_FAMILY_ARMOR_JACKET] =
        { "armor_jacket", { 0.08f, 0.78f, 0.12f } },
    [PICKUP_VISIBILITY_FAMILY_ARMOR_COMBAT] =
        { "armor_combat", { 1.00f, 0.88f, 0.04f } },
    [PICKUP_VISIBILITY_FAMILY_ARMOR_BODY] =
        { "armor_body", { 0.96f, 0.07f, 0.04f } },
    [PICKUP_VISIBILITY_FAMILY_ARMOR_SCREEN] =
        { "armor_screen", { 0.16f, 0.86f, 0.72f } },
    [PICKUP_VISIBILITY_FAMILY_ARMOR_SHIELD] =
        { "armor_shield", { 0.04f, 0.95f, 0.52f } },

    /* Weapons and matching ammo */
    [PICKUP_VISIBILITY_FAMILY_WEAPON_BLASTER] =
        { "weapon_blaster", { 0.80f, 0.82f, 0.86f } },
    [PICKUP_VISIBILITY_FAMILY_WEAPON_CHAINFIST] =
        { "weapon_chainfist", { 0.30f, 0.78f, 0.92f } },
    [PICKUP_VISIBILITY_FAMILY_WEAPON_GRAPPLE] =
        { "weapon_grapple", { 0.05f, 0.80f, 0.56f } },
    [PICKUP_VISIBILITY_FAMILY_WEAPON_SHOTGUN] =
        { "weapon_shotgun", { 1.00f, 0.34f, 0.02f } },
    [PICKUP_VISIBILITY_FAMILY_WEAPON_SUPER_SHOTGUN] =
        { "weapon_super_shotgun", { 0.96f, 0.22f, 0.02f } },
    [PICKUP_VISIBILITY_FAMILY_WEAPON_MACHINEGUN] =
        { "weapon_machinegun", { 1.00f, 0.90f, 0.04f } },
    [PICKUP_VISIBILITY_FAMILY_WEAPON_CHAINGUN] =
        { "weapon_chaingun", { 1.00f, 0.58f, 0.04f } },
    [PICKUP_VISIBILITY_FAMILY_WEAPON_ETF_RIFLE] =
        { "weapon_etf_rifle", { 0.12f, 0.92f, 0.64f } },
    [PICKUP_VISIBILITY_FAMILY_WEAPON_GRENADE_LAUNCHER] =
        { "weapon_grenade_launcher", { 0.14f, 0.54f, 0.04f } },
    [PICKUP_VISIBILITY_FAMILY_WEAPON_PROX_LAUNCHER] =
        { "weapon_prox_launcher", { 0.98f, 0.06f, 0.44f } },
    [PICKUP_VISIBILITY_FAMILY_WEAPON_ROCKET_LAUNCHER] =
        { "weapon_rocket_launcher", { 1.00f, 0.08f, 0.04f } },
    [PICKUP_VISIBILITY_FAMILY_WEAPON_HYPERBLASTER] =
        { "weapon_hyperblaster", { 0.06f, 0.22f, 1.00f } },
    [PICKUP_VISIBILITY_FAMILY_WEAPON_IONRIPPER] =
        { "weapon_ionripper", { 1.00f, 0.48f, 0.08f } },
    [PICKUP_VISIBILITY_FAMILY_WEAPON_PLASMA_BEAM] =
        { "weapon_plasma_beam", { 0.02f, 0.92f, 1.00f } },
    [PICKUP_VISIBILITY_FAMILY_WEAPON_RAILGUN] =
        { "weapon_railgun", { 0.06f, 0.98f, 0.06f } },
    [PICKUP_VISIBILITY_FAMILY_WEAPON_PHALANX] =
        { "weapon_phalanx", { 0.96f, 0.18f, 0.16f } },
    [PICKUP_VISIBILITY_FAMILY_WEAPON_BFG] =
        { "weapon_bfg", { 0.72f, 0.06f, 1.00f } },
    [PICKUP_VISIBILITY_FAMILY_WEAPON_DISRUPTOR] =
        { "weapon_disruptor", { 0.34f, 0.12f, 1.00f } },
    [PICKUP_VISIBILITY_FAMILY_AMMO_TESLA] =
        { "ammo_tesla", { 0.12f, 0.76f, 1.00f } },
    [PICKUP_VISIBILITY_FAMILY_AMMO_TRAP] =
        { "ammo_trap", { 0.96f, 0.64f, 0.10f } },
    [PICKUP_VISIBILITY_FAMILY_AMMO_NUKE] =
        { "ammo_nuke", { 1.00f, 0.72f, 0.04f } },
    [PICKUP_VISIBILITY_FAMILY_WEAPON_OTHER] =
        { "weapon", { 0.42f, 0.60f, 0.95f } },
    [PICKUP_VISIBILITY_FAMILY_AMMO_OTHER] =
        { "ammo", { 0.86f, 0.66f, 0.22f } },

    /* Powerups, holdables, CTF techs and runes */
    [PICKUP_VISIBILITY_FAMILY_POWERUP_QUAD] =
        { "powerup_quad", { 0.00f, 0.88f, 1.00f } },
    [PICKUP_VISIBILITY_FAMILY_POWERUP_INVULNERABILITY] =
        { "powerup_invulnerability", { 0.98f, 0.08f, 0.08f } },
    [PICKUP_VISIBILITY_FAMILY_POWERUP_QUADFIRE] =
        { "powerup_quadfire", { 0.74f, 0.98f, 0.04f } },
    [PICKUP_VISIBILITY_FAMILY_POWERUP_DOUBLE] =
        { "powerup_double", { 0.98f, 0.66f, 0.04f } },
    [PICKUP_VISIBILITY_FAMILY_POWERUP_INVISIBILITY] =
        { "powerup_invisibility", { 0.42f, 0.46f, 1.00f } },
    [PICKUP_VISIBILITY_FAMILY_POWERUP_ENVIRO] =
        { "powerup_enviro", { 1.00f, 0.44f, 0.02f } },
    [PICKUP_VISIBILITY_FAMILY_POWERUP_BREATHER] =
        { "powerup_breather", { 0.10f, 0.82f, 0.92f } },
    [PICKUP_VISIBILITY_FAMILY_POWERUP_ADRENALINE] =
        { "powerup_adrenaline", { 1.00f, 0.16f, 0.24f } },
    [PICKUP_VISIBILITY_FAMILY_POWERUP_HEAD] =
        { "powerup_head", { 0.24f, 0.72f, 1.00f } },
    [PICKUP_VISIBILITY_FAMILY_POWERUP_SUPPLY] =
        { "powerup_supply", { 0.86f, 0.66f, 0.22f } },
    [PICKUP_VISIBILITY_FAMILY_POWERUP_GOGGLES] =
        { "powerup_goggles", { 0.96f, 0.12f, 0.18f } },
    [PICKUP_VISIBILITY_FAMILY_POWERUP_SILENCER] =
        { "powerup_silencer", { 0.60f, 0.66f, 0.76f } },
    [PICKUP_VISIBILITY_FAMILY_POWERUP_FLASHLIGHT] =
        { "powerup_flashlight", { 0.98f, 0.92f, 0.50f } },
    [PICKUP_VISIBILITY_FAMILY_POWERUP_DEFENDER] =
        { "powerup_defender", { 0.20f, 0.64f, 0.96f } },
    [PICKUP_VISIBILITY_FAMILY_POWERUP_HUNTER] =
        { "powerup_hunter", { 0.98f, 0.28f, 0.08f } },
    [PICKUP_VISIBILITY_FAMILY_POWERUP_VENGEANCE] =
        { "powerup_vengeance", { 0.96f, 0.10f, 0.36f } },
    [PICKUP_VISIBILITY_FAMILY_POWERUP_DOPPELGANGER] =
        { "powerup_doppelganger", { 0.56f, 0.24f, 1.00f } },
    [PICKUP_VISIBILITY_FAMILY_POWERUP_TAG_TOKEN] =
        { "powerup_tag_token", { 1.00f, 0.84f, 0.06f } },
    [PICKUP_VISIBILITY_FAMILY_POWERUP_TELEPORTER] =
        { "powerup_teleporter", { 0.04f, 0.90f, 1.00f } },
    [PICKUP_VISIBILITY_FAMILY_TECH_RESISTANCE] =
        { "tech_resistance", { 0.08f, 0.28f, 1.00f } },
    [PICKUP_VISIBILITY_FAMILY_TECH_STRENGTH] =
        { "tech_strength", { 1.00f, 0.46f, 0.04f } },
    [PICKUP_VISIBILITY_FAMILY_TECH_HASTE] =
        { "tech_haste", { 0.76f, 0.98f, 0.06f } },
    [PICKUP_VISIBILITY_FAMILY_TECH_REGENERATION] =
        { "tech_regeneration", { 0.96f, 0.10f, 0.10f } },
    [PICKUP_VISIBILITY_FAMILY_POWERUP_OTHER] =
        { "powerup", { 0.82f, 0.18f, 0.96f } },

    /* Keys and mission objectives */
    [PICKUP_VISIBILITY_FAMILY_KEY_RED] =
        { "key_red", { 0.96f, 0.08f, 0.06f } },
    [PICKUP_VISIBILITY_FAMILY_KEY_GREEN] =
        { "key_green", { 0.08f, 0.86f, 0.12f } },
    [PICKUP_VISIBILITY_FAMILY_KEY_BLUE] =
        { "key_blue", { 0.06f, 0.26f, 1.00f } },
    [PICKUP_VISIBILITY_FAMILY_KEY_YELLOW] =
        { "key_yellow", { 1.00f, 0.86f, 0.06f } },
    [PICKUP_VISIBILITY_FAMILY_KEY_SILVER] =
        { "key_silver", { 0.74f, 0.86f, 1.00f } },
    [PICKUP_VISIBILITY_FAMILY_KEY_POWER_CORE] =
        { "key_power_core", { 0.30f, 0.36f, 1.00f } },
    [PICKUP_VISIBILITY_FAMILY_KEY_EXPLOSIVE] =
        { "key_explosive", { 0.98f, 0.24f, 0.06f } },
    [PICKUP_VISIBILITY_FAMILY_KEY_GOLD] =
        { "key", { 0.98f, 0.74f, 0.10f } }
};

static char pv_fold(char value)
{
    if (value >= 'A' && value <= 'Z')
        return (char)(value - 'A' + 'a');
    if (value == '\\')
        return '/';
    return value;
}

static bool pv_has_prefix(const char *text, const char *prefix)
{
    size_t i;

    while (*text == '/' || *text == '\\')
        ++text;
    for (i = 0; prefix[i] != '\0'; ++i) {
        if (text[i] == '\0' || pv_fold(text[i]) != prefix[i])
            return false;
    }
    return true;
}

static bool pv_stem_equals(const char *stem, size_t stem_len, const char *expected)
{
    size_t i;

    for (i = 0; i < stem_len; ++i) {
        if (expected[i] == '\0' || pv_fold(stem[i]) != expected[i])
            return false;
    }
    return expected[stem_len] == '\0';
}

static bool pv_stem_has_prefix(const char *stem, size_t stem_len, const char *prefix)
{
    size_t i;

    for (i = 0; prefix[i] != '\0'; ++i) {
        if (i >= stem_len || pv_fold(stem[i]) != prefix[i])
            return false;
    }
    return true;
}

/* Extracts basename without extension (stripping optional leading '#' and directory). */
static size_t pv_extract_stem(const char *path, const char **out_base)
{
    const char *base;
    const char *cursor;
    const char *dot = NULL;

    if (!path || !path[0]) {
        *out_base = "";
        return 0;
    }
    base = path;
    if (base[0] == '#')
        ++base;
    for (cursor = base; *cursor != '\0'; ++cursor) {
        if (*cursor == '/' || *cursor == '\\')
            base = cursor + 1;
    }
    for (cursor = base; *cursor != '\0'; ++cursor) {
        if (*cursor == '.')
            dot = cursor;
    }
    *out_base = base;
    return dot ? (size_t)(dot - base) : (size_t)(cursor - base);
}

bool PickupVisibilityRequiresRotate(pickup_visibility_game_t game,
                                    const char *model_path)
{
    if (game != PICKUP_VISIBILITY_GAME_Q2 || !model_path || !model_path[0])
        return false;

    /* In Xatrix/Rogue/Q2RE, g_trap and g_nuke reuse the exact same model path
     * for both rotating floor pickups (EF_ROTATE) and stationary live deployed
     * devices (no EF_ROTATE).  Requiring EF_ROTATE keeps deployed hazards in
     * their authored appearance while coloring pickup boxes normally. */
    return pv_has_prefix(model_path, "models/weapons/g_trap/") ||
           pv_has_prefix(model_path, "models/weapons/g_nuke/");
}

static pickup_visibility_family_t pv_classify_q2_model(const char *model_path,
                                                       bool has_rotate)
{
    static const struct {
        const char *prefix;
        pickup_visibility_family_t family;
    } rules[] = {
        /* Explicit exclusions for non-pickup effect/deployed models */
        { "models/items/armor/effect/", PICKUP_VISIBILITY_FAMILY_NONE },
        { "models/items/shell/", PICKUP_VISIBILITY_FAMILY_NONE },
        { "models/items/spawngro/", PICKUP_VISIBILITY_FAMILY_NONE },
        { "models/items/spawngro2/", PICKUP_VISIBILITY_FAMILY_NONE },
        { "models/items/spawngro3/", PICKUP_VISIBILITY_FAMILY_NONE },
        { "models/weapons/g_prox/", PICKUP_VISIBILITY_FAMILY_NONE },
        { "models/weapons/g_tesla/", PICKUP_VISIBILITY_FAMILY_NONE },

        /* Health */
        { "models/items/healing/stimpack/", PICKUP_VISIBILITY_FAMILY_HEALTH_STIMPACK },
        { "models/items/healing/medium/", PICKUP_VISIBILITY_FAMILY_HEALTH_MEDIUM },
        { "models/items/healing/large/", PICKUP_VISIBILITY_FAMILY_HEALTH_LARGE },
        { "models/items/healing/", PICKUP_VISIBILITY_FAMILY_HEALTH_MEDIUM },
        { "models/items/mega_h/", PICKUP_VISIBILITY_FAMILY_HEALTH_MEGA },
        { "models/objects/trapfx/", PICKUP_VISIBILITY_FAMILY_HEALTH_STIMPACK },
        { "models/vault/items/healing/stimpack/", PICKUP_VISIBILITY_FAMILY_HEALTH_STIMPACK },
        { "models/vault/items/healing/", PICKUP_VISIBILITY_FAMILY_HEALTH_MEDIUM },

        /* Armor */
        { "models/items/armor/shard/", PICKUP_VISIBILITY_FAMILY_ARMOR_SHARD },
        { "models/items/armor/jacket/", PICKUP_VISIBILITY_FAMILY_ARMOR_JACKET },
        { "models/items/armor/combat/", PICKUP_VISIBILITY_FAMILY_ARMOR_COMBAT },
        { "models/items/armor/body/", PICKUP_VISIBILITY_FAMILY_ARMOR_BODY },
        { "models/items/armor/screen/", PICKUP_VISIBILITY_FAMILY_ARMOR_SCREEN },
        { "models/items/armor/shield/", PICKUP_VISIBILITY_FAMILY_ARMOR_SHIELD },
        { "models/items/armor/", PICKUP_VISIBILITY_FAMILY_ARMOR_JACKET },

        /* Weapons (world pickup models) */
        { "models/weapons/g_blast/", PICKUP_VISIBILITY_FAMILY_WEAPON_BLASTER },
        { "models/weapons/g_chainf/", PICKUP_VISIBILITY_FAMILY_WEAPON_CHAINFIST },
        { "models/weapons/g_flareg/", PICKUP_VISIBILITY_FAMILY_WEAPON_GRAPPLE },
        { "models/weapons/g_shotg2/", PICKUP_VISIBILITY_FAMILY_WEAPON_SUPER_SHOTGUN },
        { "models/weapons/g_shotg/", PICKUP_VISIBILITY_FAMILY_WEAPON_SHOTGUN },
        { "models/weapons/g_machn/", PICKUP_VISIBILITY_FAMILY_WEAPON_MACHINEGUN },
        { "models/weapons/g_chain/", PICKUP_VISIBILITY_FAMILY_WEAPON_CHAINGUN },
        { "models/weapons/g_etf_rifle/", PICKUP_VISIBILITY_FAMILY_WEAPON_ETF_RIFLE },
        { "models/weapons/g_launch/", PICKUP_VISIBILITY_FAMILY_WEAPON_GRENADE_LAUNCHER },
        { "models/weapons/g_plaunch/", PICKUP_VISIBILITY_FAMILY_WEAPON_PROX_LAUNCHER },
        { "models/weapons/g_rocket/", PICKUP_VISIBILITY_FAMILY_WEAPON_ROCKET_LAUNCHER },
        { "models/weapons/g_hyperb/", PICKUP_VISIBILITY_FAMILY_WEAPON_HYPERBLASTER },
        { "models/weapons/g_boom/", PICKUP_VISIBILITY_FAMILY_WEAPON_IONRIPPER },
        { "models/weapons/g_beamer/", PICKUP_VISIBILITY_FAMILY_WEAPON_PLASMA_BEAM },
        { "models/weapons/g_rail/", PICKUP_VISIBILITY_FAMILY_WEAPON_RAILGUN },
        { "models/weapons/g_shotx/", PICKUP_VISIBILITY_FAMILY_WEAPON_PHALANX },
        { "models/weapons/g_bfg/", PICKUP_VISIBILITY_FAMILY_WEAPON_BFG },
        { "models/weapons/g_disint/", PICKUP_VISIBILITY_FAMILY_WEAPON_BFG },
        { "models/weapons/g_dist/", PICKUP_VISIBILITY_FAMILY_WEAPON_DISRUPTOR },
        { "models/weapons/g_trap/", PICKUP_VISIBILITY_FAMILY_AMMO_TRAP },
        { "models/weapons/g_nuke/", PICKUP_VISIBILITY_FAMILY_AMMO_NUKE },
        { "models/weapons/g_", PICKUP_VISIBILITY_FAMILY_WEAPON_OTHER },

        /* Ammunition (paired with matching weapon colors) */
        { "models/items/ammo/shells/", PICKUP_VISIBILITY_FAMILY_WEAPON_SHOTGUN },
        { "models/items/ammo/bullets/", PICKUP_VISIBILITY_FAMILY_WEAPON_MACHINEGUN },
        { "models/items/ammo/grenades/", PICKUP_VISIBILITY_FAMILY_WEAPON_GRENADE_LAUNCHER },
        { "models/items/ammo/rockets/", PICKUP_VISIBILITY_FAMILY_WEAPON_ROCKET_LAUNCHER },
        { "models/items/ammo/cells/", PICKUP_VISIBILITY_FAMILY_WEAPON_HYPERBLASTER },
        { "models/items/ammo/slugs/", PICKUP_VISIBILITY_FAMILY_WEAPON_RAILGUN },
        { "models/items/ammo/nuke/", PICKUP_VISIBILITY_FAMILY_AMMO_NUKE },
        { "models/items/ammo/", PICKUP_VISIBILITY_FAMILY_AMMO_OTHER },

        /* Expansion and Vault/MMREX ammunition paths */
        { "models/ammo/am_flechette/", PICKUP_VISIBILITY_FAMILY_WEAPON_ETF_RIFLE },
        { "models/ammo/am_prox/", PICKUP_VISIBILITY_FAMILY_WEAPON_PROX_LAUNCHER },
        { "models/ammo/am_disr/", PICKUP_VISIBILITY_FAMILY_WEAPON_DISRUPTOR },
        { "models/ammo/am_tesl/", PICKUP_VISIBILITY_FAMILY_AMMO_TESLA },
        { "models/ammo/", PICKUP_VISIBILITY_FAMILY_AMMO_OTHER },
        { "models/objects/ammo/", PICKUP_VISIBILITY_FAMILY_WEAPON_PHALANX },
        { "models/vault/items/ammo/shells/", PICKUP_VISIBILITY_FAMILY_WEAPON_SHOTGUN },
        { "models/vault/items/ammo/bullets/", PICKUP_VISIBILITY_FAMILY_WEAPON_MACHINEGUN },
        { "models/vault/items/ammo/cells/", PICKUP_VISIBILITY_FAMILY_WEAPON_HYPERBLASTER },
        { "models/vault/items/ammo/rockets/", PICKUP_VISIBILITY_FAMILY_WEAPON_ROCKET_LAUNCHER },
        { "models/vault/items/ammo/slugs/", PICKUP_VISIBILITY_FAMILY_WEAPON_RAILGUN },
        { "models/vault/items/ammo/nuke/", PICKUP_VISIBILITY_FAMILY_POWERUP_TELEPORTER },
        { "models/vault/items/ammo/", PICKUP_VISIBILITY_FAMILY_AMMO_OTHER },

        /* Keys and mission objectives */
        { "models/items/keys/red_key/", PICKUP_VISIBILITY_FAMILY_KEY_RED },
        { "models/items/keys/green_key/", PICKUP_VISIBILITY_FAMILY_KEY_GREEN },
        { "models/items/keys/key/", PICKUP_VISIBILITY_FAMILY_KEY_BLUE },
        { "models/items/keys/target/", PICKUP_VISIBILITY_FAMILY_KEY_EXPLOSIVE },
        { "models/items/keys/", PICKUP_VISIBILITY_FAMILY_KEY_GOLD },
        { "models/items/n64/yellow_key/", PICKUP_VISIBILITY_FAMILY_KEY_YELLOW },
        { "models/items/n64/power_core/", PICKUP_VISIBILITY_FAMILY_KEY_POWER_CORE },
        { "models/items/n64/charge/", PICKUP_VISIBILITY_FAMILY_KEY_EXPLOSIVE },

        /* Powerups and holdables */
        { "models/items/quaddama/", PICKUP_VISIBILITY_FAMILY_POWERUP_QUAD },
        { "models/items/invulner/", PICKUP_VISIBILITY_FAMILY_POWERUP_INVULNERABILITY },
        { "models/items/quadfire/", PICKUP_VISIBILITY_FAMILY_POWERUP_QUADFIRE },
        { "models/items/ddamage/", PICKUP_VISIBILITY_FAMILY_POWERUP_DOUBLE },
        { "models/items/cloaker/", PICKUP_VISIBILITY_FAMILY_POWERUP_INVISIBILITY },
        { "models/items/enviro/", PICKUP_VISIBILITY_FAMILY_POWERUP_ENVIRO },
        { "models/items/breather/", PICKUP_VISIBILITY_FAMILY_POWERUP_BREATHER },
        { "models/items/adrenal/", PICKUP_VISIBILITY_FAMILY_POWERUP_ADRENALINE },
        { "models/items/c_head/", PICKUP_VISIBILITY_FAMILY_POWERUP_HEAD },
        { "models/items/legacyhead/", PICKUP_VISIBILITY_FAMILY_POWERUP_HEAD },
        { "models/items/band/", PICKUP_VISIBILITY_FAMILY_POWERUP_SUPPLY },
        { "models/items/pack/", PICKUP_VISIBILITY_FAMILY_POWERUP_SUPPLY },
        { "models/items/goggles/", PICKUP_VISIBILITY_FAMILY_POWERUP_GOGGLES },
        { "models/items/silencer/", PICKUP_VISIBILITY_FAMILY_POWERUP_SILENCER },
        { "models/items/flashlight/", PICKUP_VISIBILITY_FAMILY_POWERUP_FLASHLIGHT },
        { "models/items/defender/", PICKUP_VISIBILITY_FAMILY_POWERUP_DEFENDER },
        { "models/items/hunter/", PICKUP_VISIBILITY_FAMILY_POWERUP_HUNTER },
        { "models/items/vengnce/", PICKUP_VISIBILITY_FAMILY_POWERUP_VENGEANCE },
        { "models/items/dopple/", PICKUP_VISIBILITY_FAMILY_POWERUP_DOPPELGANGER },
        { "models/items/tagtoken/", PICKUP_VISIBILITY_FAMILY_POWERUP_TAG_TOKEN },

        /* CTF techs */
        { "models/ctf/resistance/", PICKUP_VISIBILITY_FAMILY_TECH_RESISTANCE },
        { "models/ctf/strength/", PICKUP_VISIBILITY_FAMILY_TECH_STRENGTH },
        { "models/ctf/haste/", PICKUP_VISIBILITY_FAMILY_TECH_HASTE },
        { "models/ctf/regeneration/", PICKUP_VISIBILITY_FAMILY_TECH_REGENERATION }
    };
    size_t i;

    if (!has_rotate && PickupVisibilityRequiresRotate(PICKUP_VISIBILITY_GAME_Q2, model_path))
        return PICKUP_VISIBILITY_FAMILY_NONE;

    for (i = 0; i < sizeof(rules) / sizeof(rules[0]); ++i) {
        if (pv_has_prefix(model_path, rules[i].prefix))
            return rules[i].family;
    }

    if (pv_has_prefix(model_path, "models/items/"))
        return PICKUP_VISIBILITY_FAMILY_POWERUP_OTHER;

    return PICKUP_VISIBILITY_FAMILY_NONE;
}

static pickup_visibility_family_t pv_classify_q1_model(const char *model_path,
                                                       int skinnum)
{
    static const struct {
        const char *stem;
        pickup_visibility_family_t family;
    } bsp_rules[] = {
        /* Explicit non-pickup exploding hazards */
        { "b_explob", PICKUP_VISIBILITY_FAMILY_NONE },
        { "b_exbox2", PICKUP_VISIBILITY_FAMILY_NONE },

        /* Health boxes */
        { "b_bh10",  PICKUP_VISIBILITY_FAMILY_HEALTH_STIMPACK },
        { "b_bh25",  PICKUP_VISIBILITY_FAMILY_HEALTH_MEDIUM },
        { "b_bh100", PICKUP_VISIBILITY_FAMILY_HEALTH_MEGA },

        /* Ammo boxes (paired with matching Q1 weapon colors) */
        { "b_shell0", PICKUP_VISIBILITY_FAMILY_WEAPON_SHOTGUN },
        { "b_shell1", PICKUP_VISIBILITY_FAMILY_WEAPON_SHOTGUN },
        { "b_nail0",  PICKUP_VISIBILITY_FAMILY_WEAPON_MACHINEGUN },
        { "b_nail1",  PICKUP_VISIBILITY_FAMILY_WEAPON_MACHINEGUN },
        { "b_lnail0", PICKUP_VISIBILITY_FAMILY_WEAPON_CHAINGUN },
        { "b_lnail1", PICKUP_VISIBILITY_FAMILY_WEAPON_CHAINGUN },
        { "b_rock0",  PICKUP_VISIBILITY_FAMILY_WEAPON_ROCKET_LAUNCHER },
        { "b_rock1",  PICKUP_VISIBILITY_FAMILY_WEAPON_ROCKET_LAUNCHER },
        { "b_mrock0", PICKUP_VISIBILITY_FAMILY_WEAPON_ROCKET_LAUNCHER },
        { "b_mrock1", PICKUP_VISIBILITY_FAMILY_WEAPON_ROCKET_LAUNCHER },
        { "b_batt0",  PICKUP_VISIBILITY_FAMILY_WEAPON_PLASMA_BEAM },
        { "b_batt1",  PICKUP_VISIBILITY_FAMILY_WEAPON_PLASMA_BEAM },
        { "b_plas0",  PICKUP_VISIBILITY_FAMILY_WEAPON_HYPERBLASTER },
        { "b_plas1",  PICKUP_VISIBILITY_FAMILY_WEAPON_HYPERBLASTER }
    };
    static const struct {
        const char *stem;
        pickup_visibility_family_t family;
    } progs_rules[] = {
        /* Explicit non-pickup active effects / deployed hazards / flags */
        { "p_shield",  PICKUP_VISIBILITY_FAMILY_NONE },
        { "proxbomb",  PICKUP_VISIBILITY_FAMILY_NONE },
        { "flag",      PICKUP_VISIBILITY_FAMILY_NONE },
        { "ctfbase",   PICKUP_VISIBILITY_FAMILY_NONE },
        { "ctfmodel",  PICKUP_VISIBILITY_FAMILY_NONE },

        /* Q1RE standalone MD5 health & ammo models */
        { "health15",      PICKUP_VISIBILITY_FAMILY_HEALTH_STIMPACK },
        { "health25",      PICKUP_VISIBILITY_FAMILY_HEALTH_MEDIUM },
        { "health100",     PICKUP_VISIBILITY_FAMILY_HEALTH_MEGA },
        { "shellssmall",   PICKUP_VISIBILITY_FAMILY_WEAPON_SHOTGUN },
        { "shellslarge",   PICKUP_VISIBILITY_FAMILY_WEAPON_SHOTGUN },
        { "nailssmall",    PICKUP_VISIBILITY_FAMILY_WEAPON_MACHINEGUN },
        { "nailslarge",    PICKUP_VISIBILITY_FAMILY_WEAPON_MACHINEGUN },
        { "rocketssmall",  PICKUP_VISIBILITY_FAMILY_WEAPON_ROCKET_LAUNCHER },
        { "rocketslarge",  PICKUP_VISIBILITY_FAMILY_WEAPON_ROCKET_LAUNCHER },
        { "cellssmall",    PICKUP_VISIBILITY_FAMILY_WEAPON_PLASMA_BEAM },
        { "cellslarge",    PICKUP_VISIBILITY_FAMILY_WEAPON_PLASMA_BEAM },

        /* Armor & shields (progs/armor.* handled below via skinnum) */
        { "armorshard",    PICKUP_VISIBILITY_FAMILY_ARMOR_SHARD },
        { "empathy",       PICKUP_VISIBILITY_FAMILY_ARMOR_SCREEN },
        { "shield",        PICKUP_VISIBILITY_FAMILY_ARMOR_SHIELD },

        /* Weapons (id1, Hipnotic, Rogue, Q1RE mg3) */
        { "g_shot",        PICKUP_VISIBILITY_FAMILY_WEAPON_SUPER_SHOTGUN },
        { "g_bloodshot",   PICKUP_VISIBILITY_FAMILY_WEAPON_SHOTGUN },
        { "g_bloodshot2",  PICKUP_VISIBILITY_FAMILY_WEAPON_SUPER_SHOTGUN },
        { "g_nail",        PICKUP_VISIBILITY_FAMILY_WEAPON_MACHINEGUN },
        { "g_nail2",       PICKUP_VISIBILITY_FAMILY_WEAPON_CHAINGUN },
        { "g_rock",        PICKUP_VISIBILITY_FAMILY_WEAPON_GRENADE_LAUNCHER },
        { "g_rock2",       PICKUP_VISIBILITY_FAMILY_WEAPON_ROCKET_LAUNCHER },
        { "g_light",       PICKUP_VISIBILITY_FAMILY_WEAPON_PLASMA_BEAM },
        { "g_hammer",      PICKUP_VISIBILITY_FAMILY_WEAPON_CHAINFIST },
        { "g_laserg",      PICKUP_VISIBILITY_FAMILY_WEAPON_IONRIPPER },
        { "g_prox",        PICKUP_VISIBILITY_FAMILY_WEAPON_PROX_LAUNCHER },

        /* Backpacks & supplies */
        { "backpack",       PICKUP_VISIBILITY_FAMILY_AMMO_OTHER },
        { "backpackshells", PICKUP_VISIBILITY_FAMILY_WEAPON_SHOTGUN },
        { "backpacknails",  PICKUP_VISIBILITY_FAMILY_WEAPON_MACHINEGUN },
        { "backpackcells",  PICKUP_VISIBILITY_FAMILY_WEAPON_PLASMA_BEAM },
        { "backpacker",     PICKUP_VISIBILITY_FAMILY_POWERUP_SUPPLY },

        /* Powerups */
        { "quaddama",       PICKUP_VISIBILITY_FAMILY_POWERUP_QUAD },
        { "invulner",       PICKUP_VISIBILITY_FAMILY_POWERUP_INVULNERABILITY },
        { "invisibl",       PICKUP_VISIBILITY_FAMILY_POWERUP_INVISIBILITY },
        { "suit",           PICKUP_VISIBILITY_FAMILY_POWERUP_ENVIRO },
        { "lavasuit",       PICKUP_VISIBILITY_FAMILY_POWERUP_ENVIRO },
        { "wetsuit",        PICKUP_VISIBILITY_FAMILY_POWERUP_BREATHER },
        { "beltup",         PICKUP_VISIBILITY_FAMILY_POWERUP_TELEPORTER },
        { "horn",           PICKUP_VISIBILITY_FAMILY_POWERUP_DOPPELGANGER },
        { "g_bunny",        PICKUP_VISIBILITY_FAMILY_POWERUP_OTHER },
        { "item_h_player",  PICKUP_VISIBILITY_FAMILY_POWERUP_HEAD },

        /* Episode runes / CTF techs */
        { "end1",           PICKUP_VISIBILITY_FAMILY_TECH_RESISTANCE },
        { "end2",           PICKUP_VISIBILITY_FAMILY_TECH_STRENGTH },
        { "end3",           PICKUP_VISIBILITY_FAMILY_TECH_HASTE },
        { "end4",           PICKUP_VISIBILITY_FAMILY_TECH_REGENERATION },

        /* Keys & Dimension of the Machine runes */
        { "w_s_key",        PICKUP_VISIBILITY_FAMILY_KEY_SILVER },
        { "m_s_key",        PICKUP_VISIBILITY_FAMILY_KEY_SILVER },
        { "b_s_key",        PICKUP_VISIBILITY_FAMILY_KEY_SILVER },
        { "w_g_key",        PICKUP_VISIBILITY_FAMILY_KEY_GOLD },
        { "m_g_key",        PICKUP_VISIBILITY_FAMILY_KEY_GOLD },
        { "b_g_key",        PICKUP_VISIBILITY_FAMILY_KEY_GOLD },
        { "mg1_rune1",      PICKUP_VISIBILITY_FAMILY_KEY_GOLD },
        { "mg1_rune2",      PICKUP_VISIBILITY_FAMILY_KEY_GOLD },
        { "mg1_rune3",      PICKUP_VISIBILITY_FAMILY_KEY_GOLD },
        { "mg1_rune4",      PICKUP_VISIBILITY_FAMILY_KEY_GOLD },
        { "mg1_rune5",      PICKUP_VISIBILITY_FAMILY_KEY_GOLD },
        { "mg1_rune6",      PICKUP_VISIBILITY_FAMILY_KEY_GOLD }
    };
    const char *stem;
    size_t stem_len;
    size_t i;

    stem_len = pv_extract_stem(model_path, &stem);
    if (stem_len == 0)
        return PICKUP_VISIBILITY_FAMILY_NONE;

    if (pv_has_prefix(model_path, "maps/")) {
        for (i = 0; i < sizeof(bsp_rules) / sizeof(bsp_rules[0]); ++i) {
            if (pv_stem_equals(stem, stem_len, bsp_rules[i].stem))
                return bsp_rules[i].family;
        }
        return PICKUP_VISIBILITY_FAMILY_NONE;
    }

    if (pv_has_prefix(model_path, "progs/")) {
        /* Quake 1 armor uses one model with 3 skins: 0=green, 1=yellow, 2=red. */
        if (pv_stem_equals(stem, stem_len, "armor")) {
            if (skinnum == 1)
                return PICKUP_VISIBILITY_FAMILY_ARMOR_COMBAT;
            if (skinnum >= 2)
                return PICKUP_VISIBILITY_FAMILY_ARMOR_BODY;
            return PICKUP_VISIBILITY_FAMILY_ARMOR_JACKET;
        }
        for (i = 0; i < sizeof(progs_rules) / sizeof(progs_rules[0]); ++i) {
            if (pv_stem_equals(stem, stem_len, progs_rules[i].stem))
                return progs_rules[i].family;
        }
        /* Custom Q1 mod world weapon pickups following progs/g_*.mdl */
        if (stem_len > 2 && pv_stem_has_prefix(stem, stem_len, "g_"))
            return PICKUP_VISIBILITY_FAMILY_WEAPON_OTHER;
        return PICKUP_VISIBILITY_FAMILY_NONE;
    }

    return PICKUP_VISIBILITY_FAMILY_NONE;
}

pickup_visibility_family_t PickupVisibilityClassifyModelForGame(
    pickup_visibility_game_t game,
    const char *model_path,
    int skinnum,
    bool has_rotate)
{
    if (!model_path || !model_path[0] || model_path[0] == '*')
        return PICKUP_VISIBILITY_FAMILY_NONE;

    if (game == PICKUP_VISIBILITY_GAME_Q1)
        return pv_classify_q1_model(model_path, skinnum);

    return pv_classify_q2_model(model_path, has_rotate);
}

pickup_visibility_family_t PickupVisibilityClassifyModel(const char *model_path)
{
    return PickupVisibilityClassifyModelForGame(PICKUP_VISIBILITY_GAME_Q2,
                                                model_path, 0, true);
}

static pickup_visibility_family_t pv_classify_q2_vwep(const char *stem,
                                                      size_t stem_len)
{
    static const struct {
        const char *stem;
        pickup_visibility_family_t family;
    } rules[] = {
        { "w_blaster",      PICKUP_VISIBILITY_FAMILY_WEAPON_BLASTER },
        { "w_chainfist",    PICKUP_VISIBILITY_FAMILY_WEAPON_CHAINFIST },
        { "w_grapple",      PICKUP_VISIBILITY_FAMILY_WEAPON_GRAPPLE },
        { "w_shotgun",      PICKUP_VISIBILITY_FAMILY_WEAPON_SHOTGUN },
        { "w_sshotgun",     PICKUP_VISIBILITY_FAMILY_WEAPON_SUPER_SHOTGUN },
        { "w_machinegun",   PICKUP_VISIBILITY_FAMILY_WEAPON_MACHINEGUN },
        { "w_chaingun",     PICKUP_VISIBILITY_FAMILY_WEAPON_CHAINGUN },
        { "w_etfrifle",     PICKUP_VISIBILITY_FAMILY_WEAPON_ETF_RIFLE },
        { "w_glauncher",    PICKUP_VISIBILITY_FAMILY_WEAPON_GRENADE_LAUNCHER },
        { "a_grenades",     PICKUP_VISIBILITY_FAMILY_WEAPON_GRENADE_LAUNCHER },
        { "w_plauncher",    PICKUP_VISIBILITY_FAMILY_WEAPON_PROX_LAUNCHER },
        { "w_rlauncher",    PICKUP_VISIBILITY_FAMILY_WEAPON_ROCKET_LAUNCHER },
        { "w_hyperblaster", PICKUP_VISIBILITY_FAMILY_WEAPON_HYPERBLASTER },
        { "w_ripper",       PICKUP_VISIBILITY_FAMILY_WEAPON_IONRIPPER },
        { "w_plasma",       PICKUP_VISIBILITY_FAMILY_WEAPON_PLASMA_BEAM },
        { "w_railgun",      PICKUP_VISIBILITY_FAMILY_WEAPON_RAILGUN },
        { "w_phalanx",      PICKUP_VISIBILITY_FAMILY_WEAPON_PHALANX },
        { "w_bfg",          PICKUP_VISIBILITY_FAMILY_WEAPON_BFG },
        { "w_disrupt",      PICKUP_VISIBILITY_FAMILY_WEAPON_DISRUPTOR },
        { "a_tesla",        PICKUP_VISIBILITY_FAMILY_AMMO_TESLA },
        { "a_trap",         PICKUP_VISIBILITY_FAMILY_AMMO_TRAP }
    };
    size_t i;

    for (i = 0; i < sizeof(rules) / sizeof(rules[0]); ++i) {
        if (pv_stem_equals(stem, stem_len, rules[i].stem))
            return rules[i].family;
    }
    if (stem_len > 2 && pv_stem_has_prefix(stem, stem_len, "w_"))
        return PICKUP_VISIBILITY_FAMILY_WEAPON_OTHER;
    return PICKUP_VISIBILITY_FAMILY_NONE;
}

static pickup_visibility_family_t pv_classify_q1_vwep(const char *stem,
                                                      size_t stem_len)
{
    static const struct {
        const char *stem;
        pickup_visibility_family_t family;
    } rules[] = {
        /* Q1 / Q1RE viewmodel names (v_*) and third-person VWep names (w_*, vw_*) */
        { "v_axe",          PICKUP_VISIBILITY_FAMILY_WEAPON_BLASTER },
        { "w_axe",          PICKUP_VISIBILITY_FAMILY_WEAPON_BLASTER },
        { "vw_axe",         PICKUP_VISIBILITY_FAMILY_WEAPON_BLASTER },
        { "v_shot",         PICKUP_VISIBILITY_FAMILY_WEAPON_SHOTGUN },
        { "w_shot",         PICKUP_VISIBILITY_FAMILY_WEAPON_SHOTGUN },
        { "vw_shot",        PICKUP_VISIBILITY_FAMILY_WEAPON_SHOTGUN },
        { "v_bloodshot",    PICKUP_VISIBILITY_FAMILY_WEAPON_SHOTGUN },
        { "v_shot2",        PICKUP_VISIBILITY_FAMILY_WEAPON_SUPER_SHOTGUN },
        { "w_shot2",        PICKUP_VISIBILITY_FAMILY_WEAPON_SUPER_SHOTGUN },
        { "vw_shot2",       PICKUP_VISIBILITY_FAMILY_WEAPON_SUPER_SHOTGUN },
        { "w_sshot",        PICKUP_VISIBILITY_FAMILY_WEAPON_SUPER_SHOTGUN },
        { "v_bloodshot2",   PICKUP_VISIBILITY_FAMILY_WEAPON_SUPER_SHOTGUN },
        { "v_nail",         PICKUP_VISIBILITY_FAMILY_WEAPON_MACHINEGUN },
        { "w_nail",         PICKUP_VISIBILITY_FAMILY_WEAPON_MACHINEGUN },
        { "vw_nail",        PICKUP_VISIBILITY_FAMILY_WEAPON_MACHINEGUN },
        { "v_nail2",        PICKUP_VISIBILITY_FAMILY_WEAPON_CHAINGUN },
        { "w_nail2",        PICKUP_VISIBILITY_FAMILY_WEAPON_CHAINGUN },
        { "vw_nail2",       PICKUP_VISIBILITY_FAMILY_WEAPON_CHAINGUN },
        { "v_lava",         PICKUP_VISIBILITY_FAMILY_WEAPON_CHAINGUN },
        { "v_lava2",        PICKUP_VISIBILITY_FAMILY_WEAPON_CHAINGUN },
        { "v_rock",         PICKUP_VISIBILITY_FAMILY_WEAPON_GRENADE_LAUNCHER },
        { "w_rock",         PICKUP_VISIBILITY_FAMILY_WEAPON_GRENADE_LAUNCHER },
        { "vw_rock",        PICKUP_VISIBILITY_FAMILY_WEAPON_GRENADE_LAUNCHER },
        { "v_multi",        PICKUP_VISIBILITY_FAMILY_WEAPON_GRENADE_LAUNCHER },
        { "v_rock2",        PICKUP_VISIBILITY_FAMILY_WEAPON_ROCKET_LAUNCHER },
        { "w_rock2",        PICKUP_VISIBILITY_FAMILY_WEAPON_ROCKET_LAUNCHER },
        { "vw_rock2",       PICKUP_VISIBILITY_FAMILY_WEAPON_ROCKET_LAUNCHER },
        { "v_multi2",       PICKUP_VISIBILITY_FAMILY_WEAPON_ROCKET_LAUNCHER },
        { "v_light",        PICKUP_VISIBILITY_FAMILY_WEAPON_PLASMA_BEAM },
        { "w_light",        PICKUP_VISIBILITY_FAMILY_WEAPON_PLASMA_BEAM },
        { "vw_light",       PICKUP_VISIBILITY_FAMILY_WEAPON_PLASMA_BEAM },
        { "v_plasma",       PICKUP_VISIBILITY_FAMILY_WEAPON_HYPERBLASTER },
        { "w_plasma",       PICKUP_VISIBILITY_FAMILY_WEAPON_HYPERBLASTER },
        { "v_hammer",       PICKUP_VISIBILITY_FAMILY_WEAPON_CHAINFIST },
        { "v_hammer_glow",  PICKUP_VISIBILITY_FAMILY_WEAPON_CHAINFIST },
        { "w_hammer",       PICKUP_VISIBILITY_FAMILY_WEAPON_CHAINFIST },
        { "playham",        PICKUP_VISIBILITY_FAMILY_WEAPON_CHAINFIST },
        { "v_laserg",       PICKUP_VISIBILITY_FAMILY_WEAPON_IONRIPPER },
        { "w_laserg",       PICKUP_VISIBILITY_FAMILY_WEAPON_IONRIPPER },
        { "v_prox",         PICKUP_VISIBILITY_FAMILY_WEAPON_PROX_LAUNCHER },
        { "w_prox",         PICKUP_VISIBILITY_FAMILY_WEAPON_PROX_LAUNCHER },
        { "v_star",         PICKUP_VISIBILITY_FAMILY_WEAPON_GRAPPLE },
        { "v_grpple",       PICKUP_VISIBILITY_FAMILY_WEAPON_GRAPPLE },
        { "w_grapple",      PICKUP_VISIBILITY_FAMILY_WEAPON_GRAPPLE }
    };
    size_t i;

    for (i = 0; i < sizeof(rules) / sizeof(rules[0]); ++i) {
        if (pv_stem_equals(stem, stem_len, rules[i].stem))
            return rules[i].family;
    }
    /* Exclude known non-weapon Q1 progs matching w_* (wizard spike, wrath ball, keys) */
    if (pv_stem_equals(stem, stem_len, "w_spike") ||
        pv_stem_equals(stem, stem_len, "w_spike2") ||
        pv_stem_equals(stem, stem_len, "w_ball") ||
        pv_stem_equals(stem, stem_len, "w_s_key") ||
        pv_stem_equals(stem, stem_len, "w_g_key")) {
        return PICKUP_VISIBILITY_FAMILY_NONE;
    }
    if ((stem_len > 2 && pv_stem_has_prefix(stem, stem_len, "w_")) ||
        (stem_len > 3 && pv_stem_has_prefix(stem, stem_len, "vw_"))) {
        /* Skip vw_player itself (the weaponless body model in QW/FTE VWep packs) */
        if (pv_stem_equals(stem, stem_len, "vw_player"))
            return PICKUP_VISIBILITY_FAMILY_NONE;
        return PICKUP_VISIBILITY_FAMILY_WEAPON_OTHER;
    }
    return PICKUP_VISIBILITY_FAMILY_NONE;
}

pickup_visibility_family_t PickupVisibilityClassifyVwepForGame(
    pickup_visibility_game_t game,
    const char *vwep_name)
{
    const char *stem;
    size_t stem_len;

    stem_len = pv_extract_stem(vwep_name, &stem);
    if (stem_len == 0)
        return PICKUP_VISIBILITY_FAMILY_NONE;

    if (game == PICKUP_VISIBILITY_GAME_Q1)
        return pv_classify_q1_vwep(stem, stem_len);

    return pv_classify_q2_vwep(stem, stem_len);
}

pickup_visibility_family_t PickupVisibilityClassifyVwep(const char *vwep_name)
{
    return PickupVisibilityClassifyVwepForGame(PICKUP_VISIBILITY_GAME_Q2, vwep_name);
}

pickup_visibility_family_t PickupVisibilityClassifyQ1WeaponBits(uint32_t weapon_bits)
{
    /* Standard id1 bits (inc/q1/q1_defs.h) + Hipnotic + Rogue weapon bits */
    if (weapon_bits & 4096u)    /* IT_AXE */
        return PICKUP_VISIBILITY_FAMILY_WEAPON_BLASTER;
    if (weapon_bits & 1u)       /* IT_SHOTGUN */
        return PICKUP_VISIBILITY_FAMILY_WEAPON_SHOTGUN;
    if (weapon_bits & 2u)       /* IT_SUPER_SHOTGUN */
        return PICKUP_VISIBILITY_FAMILY_WEAPON_SUPER_SHOTGUN;
    if (weapon_bits & 4u)       /* IT_NAILGUN */
        return PICKUP_VISIBILITY_FAMILY_WEAPON_MACHINEGUN;
    if (weapon_bits & 8u)       /* IT_SUPER_NAILGUN */
        return PICKUP_VISIBILITY_FAMILY_WEAPON_CHAINGUN;
    if (weapon_bits & 16u)      /* IT_GRENADE_LAUNCHER */
        return PICKUP_VISIBILITY_FAMILY_WEAPON_GRENADE_LAUNCHER;
    if (weapon_bits & 32u)      /* IT_ROCKET_LAUNCHER */
        return PICKUP_VISIBILITY_FAMILY_WEAPON_ROCKET_LAUNCHER;
    if (weapon_bits & 64u)      /* IT_LIGHTNING */
        return PICKUP_VISIBILITY_FAMILY_WEAPON_PLASMA_BEAM;
    /* Hipnotic: HIT_MJOLNIR (128), HIT_PROXIMITY_GUN (65536), HIT_LASER_CANNON (8388608) */
    if (weapon_bits & 128u)     /* IT_EXTRA_WEAPON / HIT_MJOLNIR */
        return PICKUP_VISIBILITY_FAMILY_WEAPON_CHAINFIST;
    if (weapon_bits & 65536u)   /* HIT_PROXIMITY_GUN */
        return PICKUP_VISIBILITY_FAMILY_WEAPON_PROX_LAUNCHER;
    if (weapon_bits & 8388608u) /* HIT_LASER_CANNON */
        return PICKUP_VISIBILITY_FAMILY_WEAPON_IONRIPPER;
    /* Rogue: RIT_LAVA_NAILGUN (4096<<... -> 4096=axe, rogue uses 4096..65536+ in items2 / weapon) */
    if (weapon_bits & 8192u)    /* RIT_LAVA_NAILGUN / RIT_LAVA_SUPER_NAILGUN */
        return PICKUP_VISIBILITY_FAMILY_WEAPON_CHAINGUN;
    if (weapon_bits & 16384u)   /* RIT_MULTI_GRENADE */
        return PICKUP_VISIBILITY_FAMILY_WEAPON_GRENADE_LAUNCHER;
    if (weapon_bits & 32768u)   /* RIT_MULTI_ROCKET */
        return PICKUP_VISIBILITY_FAMILY_WEAPON_ROCKET_LAUNCHER;
    if (weapon_bits & 262144u)  /* RIT_PLASMA_GUN (1<<18) */
        return PICKUP_VISIBILITY_FAMILY_WEAPON_HYPERBLASTER;
    return PICKUP_VISIBILITY_FAMILY_NONE;
}

pickup_visibility_family_t PickupVisibilityClassifyQ1Sound(const char *sound_path)
{
    static const struct {
        const char *stem;
        pickup_visibility_family_t family;
    } rules[] = {
        { "ax1",      PICKUP_VISIBILITY_FAMILY_WEAPON_BLASTER },
        { "guncock",  PICKUP_VISIBILITY_FAMILY_WEAPON_SHOTGUN },
        { "shotgn2",  PICKUP_VISIBILITY_FAMILY_WEAPON_SUPER_SHOTGUN },
        { "rocket1i", PICKUP_VISIBILITY_FAMILY_WEAPON_MACHINEGUN },
        { "spike2",   PICKUP_VISIBILITY_FAMILY_WEAPON_CHAINGUN },
        { "grenade",  PICKUP_VISIBILITY_FAMILY_WEAPON_GRENADE_LAUNCHER },
        { "sgun1",    PICKUP_VISIBILITY_FAMILY_WEAPON_ROCKET_LAUNCHER },
        { "lstart",   PICKUP_VISIBILITY_FAMILY_WEAPON_PLASMA_BEAM },
        { "lhit",     PICKUP_VISIBILITY_FAMILY_WEAPON_PLASMA_BEAM },
        { "laserg",   PICKUP_VISIBILITY_FAMILY_WEAPON_IONRIPPER },
        { "proxbomb", PICKUP_VISIBILITY_FAMILY_WEAPON_PROX_LAUNCHER },
        { "mjolhit",  PICKUP_VISIBILITY_FAMILY_WEAPON_CHAINFIST },
        { "mjolslap", PICKUP_VISIBILITY_FAMILY_WEAPON_CHAINFIST },
        { "mjoltink", PICKUP_VISIBILITY_FAMILY_WEAPON_CHAINFIST },
        { "plasma",   PICKUP_VISIBILITY_FAMILY_WEAPON_HYPERBLASTER }
    };
    const char *stem;
    size_t stem_len;
    size_t i;

    if (!sound_path || !sound_path[0])
        return PICKUP_VISIBILITY_FAMILY_NONE;
    if (!pv_has_prefix(sound_path, "weapons/") &&
        !pv_has_prefix(sound_path, "hipweap/") &&
        !pv_has_prefix(sound_path, "plasma/") &&
        !pv_has_prefix(sound_path, "player/ax")) {
        return PICKUP_VISIBILITY_FAMILY_NONE;
    }

    stem_len = pv_extract_stem(sound_path, &stem);
    for (i = 0; i < sizeof(rules) / sizeof(rules[0]); ++i) {
        if (pv_stem_equals(stem, stem_len, rules[i].stem))
            return rules[i].family;
    }
    return PICKUP_VISIBILITY_FAMILY_NONE;
}

bool PickupVisibilityModeActive(int mode, bool is_multiplayer)
{
    if (mode <= PICKUP_VISIBILITY_MODE_OFF)
        return false;
    if (mode == PICKUP_VISIBILITY_MODE_COLORED_ALWAYS)
        return true;
    if (mode == PICKUP_VISIBILITY_MODE_COLORED_MULTIPLAYER)
        return is_multiplayer;
    return false;
}

pickup_visibility_effect_t PickupVisibilityResolvePickupEffect(int mode,
                                                               bool is_multiplayer)
{
    switch (mode) {
    case PICKUP_VISIBILITY_MODE_COLORED_ALWAYS:
        return PICKUP_VISIBILITY_EFFECT_COLORED;
    case PICKUP_VISIBILITY_MODE_COLORED_MULTIPLAYER:
        return is_multiplayer ? PICKUP_VISIBILITY_EFFECT_COLORED
                              : PICKUP_VISIBILITY_EFFECT_NONE;
    case PICKUP_VISIBILITY_MODE_SIMPLE_ALWAYS:
        return PICKUP_VISIBILITY_EFFECT_SIMPLE_ICON;
    case PICKUP_VISIBILITY_MODE_SIMPLE_MULTIPLAYER:
        return is_multiplayer ? PICKUP_VISIBILITY_EFFECT_SIMPLE_ICON
                              : PICKUP_VISIBILITY_EFFECT_NONE;
    default:
        return PICKUP_VISIBILITY_EFFECT_NONE;
    }
}

static pickup_simple_glyph_t pv_default_glyph_for_family(pickup_visibility_family_t family)
{
    switch (family) {
    case PICKUP_VISIBILITY_FAMILY_HEALTH_STIMPACK:
    case PICKUP_VISIBILITY_FAMILY_HEALTH_MEDIUM:
    case PICKUP_VISIBILITY_FAMILY_HEALTH_LARGE:
        return PICKUP_SIMPLE_GLYPH_HEALTH_CROSS;
    case PICKUP_VISIBILITY_FAMILY_HEALTH_MEGA:
        return PICKUP_SIMPLE_GLYPH_HEALTH_MEGA;
    case PICKUP_VISIBILITY_FAMILY_ARMOR_SHARD:
        return PICKUP_SIMPLE_GLYPH_ARMOR_SHARD;
    case PICKUP_VISIBILITY_FAMILY_ARMOR_JACKET:
    case PICKUP_VISIBILITY_FAMILY_ARMOR_COMBAT:
    case PICKUP_VISIBILITY_FAMILY_ARMOR_BODY:
        return PICKUP_SIMPLE_GLYPH_ARMOR_VEST;
    case PICKUP_VISIBILITY_FAMILY_ARMOR_SCREEN:
    case PICKUP_VISIBILITY_FAMILY_ARMOR_SHIELD:
        return PICKUP_SIMPLE_GLYPH_ARMOR_SHIELD;
    case PICKUP_VISIBILITY_FAMILY_AMMO_TESLA:
    case PICKUP_VISIBILITY_FAMILY_AMMO_TRAP:
    case PICKUP_VISIBILITY_FAMILY_AMMO_NUKE:
    case PICKUP_VISIBILITY_FAMILY_AMMO_OTHER:
        return PICKUP_SIMPLE_GLYPH_AMMO_CRATE;
    case PICKUP_VISIBILITY_FAMILY_KEY_RED:
    case PICKUP_VISIBILITY_FAMILY_KEY_GREEN:
    case PICKUP_VISIBILITY_FAMILY_KEY_BLUE:
    case PICKUP_VISIBILITY_FAMILY_KEY_YELLOW:
    case PICKUP_VISIBILITY_FAMILY_KEY_SILVER:
    case PICKUP_VISIBILITY_FAMILY_KEY_POWER_CORE:
    case PICKUP_VISIBILITY_FAMILY_KEY_EXPLOSIVE:
    case PICKUP_VISIBILITY_FAMILY_KEY_GOLD:
        return PICKUP_SIMPLE_GLYPH_KEY_CARD;
    default:
        if (family >= PICKUP_VISIBILITY_FAMILY_WEAPON_BLASTER &&
            family <= PICKUP_VISIBILITY_FAMILY_WEAPON_OTHER)
            return PICKUP_SIMPLE_GLYPH_WEAPON_BADGE;
        if (family >= PICKUP_VISIBILITY_FAMILY_POWERUP_QUAD &&
            family <= PICKUP_VISIBILITY_FAMILY_POWERUP_OTHER)
            return PICKUP_SIMPLE_GLYPH_POWERUP_STAR;
        return PICKUP_SIMPLE_GLYPH_NONE;
    }
}

static bool pv_simple_spec_q2(const char *model_path,
                              pickup_visibility_family_t family,
                              pickup_simple_icon_spec_t *spec)
{
    static const struct {
        const char *prefix;
        const char *primary_pic;
        const char *fallback_pic;
        bool prefer_procedural;
        pickup_simple_glyph_t glyph;
        float base_size;
        float oz;
    } rules[] = {
        /* Health tiers: procedural Q3A-style crosses distinguish +2/+10/+25/+100 clearly */
        { "models/items/healing/stimpack/",       NULL, "pics/i_health.pcx",     true,  PICKUP_SIMPLE_GLYPH_HEALTH_CROSS, 21.0f,  2.0f },
        { "models/objects/trapfx/",               NULL, "pics/i_health.pcx",     true,  PICKUP_SIMPLE_GLYPH_HEALTH_CROSS, 21.0f,  2.0f },
        { "models/vault/items/healing/stimpack/", NULL, "pics/i_health.pcx",     true,  PICKUP_SIMPLE_GLYPH_HEALTH_CROSS, 21.0f,  2.0f },
        { "models/items/healing/medium/",         NULL, "pics/i_health.pcx",     true,  PICKUP_SIMPLE_GLYPH_HEALTH_CROSS, 25.0f,  4.0f },
        { "models/items/healing/large/",          NULL, "pics/i_health.pcx",     true,  PICKUP_SIMPLE_GLYPH_HEALTH_CROSS, 28.0f,  5.5f },
        { "models/items/healing/",                NULL, "pics/i_health.pcx",     true,  PICKUP_SIMPLE_GLYPH_HEALTH_CROSS, 25.0f,  4.0f },
        { "models/vault/items/healing/",          NULL, "pics/i_health.pcx",     true,  PICKUP_SIMPLE_GLYPH_HEALTH_CROSS, 25.0f,  4.0f },
        { "models/items/mega_h/",                 NULL, "pics/p_megahealth.pcx", true,  PICKUP_SIMPLE_GLYPH_HEALTH_MEGA,  33.0f,  8.5f },

        /* Armor & energy shields */
        { "models/items/armor/shard/",  NULL,                           "pics/i_armor_shard.pcx", true,  PICKUP_SIMPLE_GLYPH_ARMOR_SHARD,  21.0f,  5.5f },
        { "models/items/armor/jacket/", NULL,                           "pics/i_jacketarmor.pcx", false, PICKUP_SIMPLE_GLYPH_ARMOR_VEST,   28.0f,  7.0f },
        { "models/items/armor/combat/", NULL,                           "pics/i_combatarmor.pcx", false, PICKUP_SIMPLE_GLYPH_ARMOR_VEST,   30.0f,  8.0f },
        { "models/items/armor/body/",   NULL,                           "pics/i_bodyarmor.pcx",   false, PICKUP_SIMPLE_GLYPH_ARMOR_VEST,   32.0f,  9.5f },
        { "models/items/armor/screen/", "pics/wheel/i_powerscreen.png", "pics/i_powerscreen.pcx", false, PICKUP_SIMPLE_GLYPH_ARMOR_SHIELD, 30.0f,  8.0f },
        { "models/items/armor/shield/", "pics/wheel/i_powershield.png", "pics/i_powershield.pcx", false, PICKUP_SIMPLE_GLYPH_ARMOR_SHIELD, 32.0f,  9.0f },
        { "models/items/armor/",        NULL,                           "pics/i_jacketarmor.pcx", false, PICKUP_SIMPLE_GLYPH_ARMOR_VEST,   28.0f,  7.0f },

        /* Weapons (Q2RE transparent wheel PNG cutouts -> classic retail PCX) */
        { "models/weapons/g_blast/",     "pics/wheel/w_blaster.png",       "pics/w_blaster.pcx",       false, PICKUP_SIMPLE_GLYPH_WEAPON_BADGE, 27.0f, 11.0f },
        { "models/weapons/g_chainf/",    "pics/wheel/w_chainfist.png",     "pics/w_chainfist.pcx",     false, PICKUP_SIMPLE_GLYPH_WEAPON_BADGE, 28.0f, 11.0f },
        { "models/weapons/g_flareg/",    "pics/wheel/w_grapple.png",       "pics/w_grapple.pcx",       false, PICKUP_SIMPLE_GLYPH_WEAPON_BADGE, 28.0f, 11.0f },
        { "models/weapons/g_shotg2/",    "pics/wheel/w_sshotgun.png",      "pics/w_sshotgun.pcx",      false, PICKUP_SIMPLE_GLYPH_WEAPON_BADGE, 30.0f, 12.0f },
        { "models/weapons/g_shotg/",     "pics/wheel/w_shotgun.png",       "pics/w_shotgun.pcx",       false, PICKUP_SIMPLE_GLYPH_WEAPON_BADGE, 29.0f, 12.0f },
        { "models/weapons/g_machn/",     "pics/wheel/w_machinegun.png",    "pics/w_machinegun.pcx",    false, PICKUP_SIMPLE_GLYPH_WEAPON_BADGE, 29.0f, 12.0f },
        { "models/weapons/g_chain/",     "pics/wheel/w_chaingun.png",      "pics/w_chaingun.pcx",      false, PICKUP_SIMPLE_GLYPH_WEAPON_BADGE, 30.0f, 12.0f },
        { "models/weapons/g_etf_rifle/", "pics/wheel/w_etf_rifle.png",     "pics/w_etf_rifle.pcx",     false, PICKUP_SIMPLE_GLYPH_WEAPON_BADGE, 30.0f, 12.0f },
        { "models/weapons/g_launch/",    "pics/wheel/w_glauncher.png",     "pics/w_glauncher.pcx",     false, PICKUP_SIMPLE_GLYPH_WEAPON_BADGE, 30.0f, 12.0f },
        { "models/weapons/g_plaunch/",   "pics/wheel/w_proxlaunch.png",    "pics/w_proxlaunch.pcx",    false, PICKUP_SIMPLE_GLYPH_WEAPON_BADGE, 30.0f, 12.0f },
        { "models/weapons/g_rocket/",    "pics/wheel/w_rlauncher.png",     "pics/w_rlauncher.pcx",     false, PICKUP_SIMPLE_GLYPH_WEAPON_BADGE, 31.0f, 12.5f },
        { "models/weapons/g_hyperb/",    "pics/wheel/w_hyperblaster.png",  "pics/w_hyperblaster.pcx",  false, PICKUP_SIMPLE_GLYPH_WEAPON_BADGE, 30.0f, 12.0f },
        { "models/weapons/g_boom/",      "pics/wheel/w_ripper.png",        "pics/w_ripper.pcx",        false, PICKUP_SIMPLE_GLYPH_WEAPON_BADGE, 30.0f, 12.0f },
        { "models/weapons/g_beamer/",    "pics/wheel/w_heatbeam.png",      "pics/w_heatbeam.pcx",      false, PICKUP_SIMPLE_GLYPH_WEAPON_BADGE, 30.0f, 12.0f },
        { "models/weapons/g_rail/",      "pics/wheel/w_railgun.png",       "pics/w_railgun.pcx",       false, PICKUP_SIMPLE_GLYPH_WEAPON_BADGE, 32.0f, 13.0f },
        { "models/weapons/g_shotx/",     "pics/wheel/w_phallanx.png",      "pics/w_phallanx.pcx",      false, PICKUP_SIMPLE_GLYPH_WEAPON_BADGE, 31.0f, 12.5f },
        { "models/weapons/g_bfg/",       "pics/wheel/w_bfg.png",           "pics/w_bfg.pcx",           false, PICKUP_SIMPLE_GLYPH_WEAPON_BADGE, 34.0f, 14.0f },
        { "models/weapons/g_disint/",    "pics/wheel/w_bfg.png",           "pics/w_bfg.pcx",           false, PICKUP_SIMPLE_GLYPH_WEAPON_BADGE, 34.0f, 14.0f },
        { "models/weapons/g_dist/",      "pics/wheel/w_disintegrator.png", "pics/w_disintegrator.pcx", false, PICKUP_SIMPLE_GLYPH_WEAPON_BADGE, 34.0f, 14.0f },
        { "models/weapons/g_trap/",      "pics/wheel/a_trap.png",          "pics/a_trap.pcx",          false, PICKUP_SIMPLE_GLYPH_AMMO_CRATE,   26.0f,  6.0f },
        { "models/weapons/g_nuke/",      "pics/wheel/p_nuke.png",          "pics/p_nuke.pcx",          false, PICKUP_SIMPLE_GLYPH_AMMO_CRATE,   28.0f,  8.0f },
        { "models/weapons/g_",           NULL,                             NULL,                       true,  PICKUP_SIMPLE_GLYPH_WEAPON_BADGE, 29.0f, 12.0f },

        /* Ammunition */
        { "models/items/ammo/shells/",        "pics/wheel/a_shells.png",     "pics/a_shells.pcx",     false, PICKUP_SIMPLE_GLYPH_AMMO_CRATE, 25.0f, 4.0f },
        { "models/items/ammo/bullets/",       "pics/wheel/a_bullets.png",    "pics/a_bullets.pcx",    false, PICKUP_SIMPLE_GLYPH_AMMO_CRATE, 25.0f, 4.0f },
        { "models/items/ammo/grenades/",      "pics/wheel/a_grenades.png",   "pics/a_grenades.pcx",   false, PICKUP_SIMPLE_GLYPH_AMMO_CRATE, 25.0f, 4.0f },
        { "models/items/ammo/rockets/",       "pics/wheel/a_rockets.png",    "pics/a_rockets.pcx",    false, PICKUP_SIMPLE_GLYPH_AMMO_CRATE, 26.0f, 4.5f },
        { "models/items/ammo/cells/",         "pics/wheel/a_cells.png",      "pics/a_cells.pcx",      false, PICKUP_SIMPLE_GLYPH_AMMO_CRATE, 26.0f, 4.5f },
        { "models/items/ammo/slugs/",         "pics/wheel/a_slugs.png",      "pics/a_slugs.pcx",      false, PICKUP_SIMPLE_GLYPH_AMMO_CRATE, 26.0f, 4.5f },
        { "models/items/ammo/nuke/",          "pics/wheel/p_nuke.png",       "pics/p_nuke.pcx",       false, PICKUP_SIMPLE_GLYPH_AMMO_CRATE, 28.0f, 6.0f },
        { "models/ammo/am_flechette/",        "pics/wheel/a_flechettes.png", "pics/a_flechettes.pcx", false, PICKUP_SIMPLE_GLYPH_AMMO_CRATE, 25.0f, 4.0f },
        { "models/ammo/am_prox/",             "pics/wheel/a_prox.png",       "pics/a_prox.pcx",       false, PICKUP_SIMPLE_GLYPH_AMMO_CRATE, 25.0f, 4.0f },
        { "models/ammo/am_disr/",             "pics/wheel/a_disruptor.png",  "pics/a_disruptor.pcx",  false, PICKUP_SIMPLE_GLYPH_AMMO_CRATE, 26.0f, 4.5f },
        { "models/ammo/am_tesl/",             "pics/wheel/a_tesla.png",      "pics/a_tesla.pcx",      false, PICKUP_SIMPLE_GLYPH_AMMO_CRATE, 26.0f, 4.5f },
        { "models/objects/ammo/",             "pics/wheel/a_mslugs.png",     "pics/a_mslugs.pcx",     false, PICKUP_SIMPLE_GLYPH_AMMO_CRATE, 26.0f, 4.5f },
        { "models/vault/items/ammo/shells/",  "pics/wheel/a_shells.png",     "pics/a_shells.pcx",     false, PICKUP_SIMPLE_GLYPH_AMMO_CRATE, 25.0f, 4.0f },
        { "models/vault/items/ammo/bullets/", "pics/wheel/a_bullets.png",    "pics/a_bullets.pcx",    false, PICKUP_SIMPLE_GLYPH_AMMO_CRATE, 25.0f, 4.0f },
        { "models/vault/items/ammo/cells/",   "pics/wheel/a_cells.png",      "pics/a_cells.pcx",      false, PICKUP_SIMPLE_GLYPH_AMMO_CRATE, 26.0f, 4.5f },
        { "models/vault/items/ammo/rockets/", "pics/wheel/a_rockets.png",    "pics/a_rockets.pcx",    false, PICKUP_SIMPLE_GLYPH_AMMO_CRATE, 26.0f, 4.5f },
        { "models/vault/items/ammo/slugs/",   "pics/wheel/a_slugs.png",      "pics/a_slugs.pcx",      false, PICKUP_SIMPLE_GLYPH_AMMO_CRATE, 26.0f, 4.5f },
        { "models/items/ammo/",               NULL,                          NULL,                    true,  PICKUP_SIMPLE_GLYPH_AMMO_CRATE, 25.0f, 4.0f },
        { "models/ammo/",                     NULL,                          NULL,                    true,  PICKUP_SIMPLE_GLYPH_AMMO_CRATE, 25.0f, 4.0f },
        { "models/vault/items/ammo/",         NULL,                          NULL,                    true,  PICKUP_SIMPLE_GLYPH_AMMO_CRATE, 25.0f, 4.0f },

        /* Keys and mission items */
        { "models/items/keys/red_key/",     NULL, "pics/k_redkey.pcx",        false, PICKUP_SIMPLE_GLYPH_KEY_CARD, 26.0f, 7.0f },
        { "models/items/keys/green_key/",   NULL, "pics/k_green.pcx",         false, PICKUP_SIMPLE_GLYPH_KEY_CARD, 26.0f, 7.0f },
        { "models/items/keys/key/",         NULL, "pics/k_bluekey.pcx",       false, PICKUP_SIMPLE_GLYPH_KEY_CARD, 26.0f, 7.0f },
        { "models/items/keys/pass/",        NULL, "pics/k_security.pcx",      false, PICKUP_SIMPLE_GLYPH_KEY_CARD, 26.0f, 7.0f },
        { "models/items/keys/pyramid/",     NULL, "pics/k_pyramid.pcx",       false, PICKUP_SIMPLE_GLYPH_KEY_CARD, 26.0f, 7.0f },
        { "models/items/keys/data_cd/",     NULL, "pics/k_datacd.pcx",        false, PICKUP_SIMPLE_GLYPH_KEY_CARD, 26.0f, 7.0f },
        { "models/items/keys/spinner/",     NULL, "pics/k_dataspin.pcx",      false, PICKUP_SIMPLE_GLYPH_KEY_CARD, 26.0f, 7.0f },
        { "models/items/keys/power/",       NULL, "pics/k_powercube.pcx",     false, PICKUP_SIMPLE_GLYPH_KEY_CARD, 26.0f, 7.0f },
        { "models/items/keys/target/",      NULL, "pics/i_airstrike.pcx",     false, PICKUP_SIMPLE_GLYPH_KEY_CARD, 26.0f, 7.0f },
        { "models/items/n64/yellow_key/",   NULL, "pics/n64/i_yellow_key.tga",false, PICKUP_SIMPLE_GLYPH_KEY_CARD, 26.0f, 7.0f },
        { "models/items/n64/charge/",       NULL, "pics/n64/i_charges.tga",   false, PICKUP_SIMPLE_GLYPH_KEY_CARD, 26.0f, 7.0f },
        { "models/items/n64/power_core/",   NULL, "pics/k_powercube.pcx",     false, PICKUP_SIMPLE_GLYPH_KEY_CARD, 26.0f, 7.0f },
        { "models/items/keys/",             NULL, NULL,                       true,  PICKUP_SIMPLE_GLYPH_KEY_CARD, 26.0f, 7.0f },

        /* Powerups, holdables & CTF techs */
        { "models/items/quaddama/",   "pics/wheel/p_quad.png",          "pics/p_quad.pcx",          false, PICKUP_SIMPLE_GLYPH_POWERUP_STAR, 33.0f, 12.0f },
        { "models/items/invulner/",   "pics/wheel/p_invulnerability.png","pics/p_invulnerability.pcx",false,PICKUP_SIMPLE_GLYPH_POWERUP_STAR, 33.0f, 12.0f },
        { "models/items/quadfire/",   "pics/wheel/p_quadfire.png",      "pics/p_quadfire.pcx",      false, PICKUP_SIMPLE_GLYPH_POWERUP_STAR, 32.0f, 12.0f },
        { "models/items/ddamage/",    "pics/wheel/p_double.png",        "pics/p_double.pcx",        false, PICKUP_SIMPLE_GLYPH_POWERUP_STAR, 32.0f, 12.0f },
        { "models/items/cloaker/",    "pics/wheel/p_cloaker.png",       "pics/p_cloaker.pcx",       false, PICKUP_SIMPLE_GLYPH_POWERUP_STAR, 31.0f, 11.0f },
        { "models/items/enviro/",     "pics/wheel/p_envirosuit.png",    "pics/p_envirosuit.pcx",    false, PICKUP_SIMPLE_GLYPH_POWERUP_STAR, 30.0f, 10.0f },
        { "models/items/breather/",   "pics/wheel/p_rebreather.png",    "pics/p_rebreather.pcx",    false, PICKUP_SIMPLE_GLYPH_POWERUP_STAR, 30.0f, 10.0f },
        { "models/items/adrenal/",    "pics/wheel/p_adrenaline.png",    "pics/p_adrenaline.pcx",    false, PICKUP_SIMPLE_GLYPH_POWERUP_STAR, 30.0f, 10.0f },
        { "models/items/c_head/",     NULL,                             "pics/k_comhead.pcx",       false, PICKUP_SIMPLE_GLYPH_POWERUP_STAR, 28.0f,  8.0f },
        { "models/items/legacyhead/", NULL,                             "pics/k_comhead.pcx",       false, PICKUP_SIMPLE_GLYPH_POWERUP_STAR, 28.0f,  8.0f },
        { "models/items/band/",       NULL,                             "pics/p_bandolier.pcx",     false, PICKUP_SIMPLE_GLYPH_AMMO_CRATE,   28.0f,  8.0f },
        { "models/items/pack/",       NULL,                             "pics/i_pack.pcx",          false, PICKUP_SIMPLE_GLYPH_AMMO_CRATE,   29.0f,  8.5f },
        { "models/items/goggles/",    "pics/wheel/p_ir.png",            "pics/p_ir.pcx",            false, PICKUP_SIMPLE_GLYPH_POWERUP_STAR, 28.0f,  8.0f },
        { "models/items/silencer/",   "pics/wheel/p_silencer.png",      "pics/p_silencer.pcx",      false, PICKUP_SIMPLE_GLYPH_POWERUP_STAR, 28.0f,  8.0f },
        { "models/items/flashlight/", "pics/wheel/p_torch.png",         "pics/p_torch.pcx",         false, PICKUP_SIMPLE_GLYPH_POWERUP_STAR, 28.0f,  8.0f },
        { "models/items/defender/",   "pics/wheel/p_defender.png",      "pics/p_defender.pcx",      false, PICKUP_SIMPLE_GLYPH_POWERUP_STAR, 30.0f, 10.0f },
        { "models/items/hunter/",     "pics/wheel/p_hunter.png",        "pics/p_hunter.pcx",        false, PICKUP_SIMPLE_GLYPH_POWERUP_STAR, 30.0f, 10.0f },
        { "models/items/vengnce/",    "pics/wheel/p_vengeance.png",     "pics/p_vengeance.pcx",     false, PICKUP_SIMPLE_GLYPH_POWERUP_STAR, 30.0f, 10.0f },
        { "models/items/dopple/",     "pics/wheel/p_doppleganger.png",  "pics/p_doppleganger.pcx",  false, PICKUP_SIMPLE_GLYPH_POWERUP_STAR, 30.0f, 10.0f },
        { "models/items/tagtoken/",   "pics/wheel/i_tagtoken.png",      "pics/i_tagtoken.pcx",      false, PICKUP_SIMPLE_GLYPH_POWERUP_STAR, 30.0f, 10.0f },
        { "models/ctf/resistance/",   NULL,                             "pics/tech1.pcx",           false, PICKUP_SIMPLE_GLYPH_POWERUP_STAR, 30.0f, 10.0f },
        { "models/ctf/strength/",     NULL,                             "pics/tech2.pcx",           false, PICKUP_SIMPLE_GLYPH_POWERUP_STAR, 30.0f, 10.0f },
        { "models/ctf/haste/",        NULL,                             "pics/tech3.pcx",           false, PICKUP_SIMPLE_GLYPH_POWERUP_STAR, 30.0f, 10.0f },
        { "models/ctf/regeneration/", NULL,                             "pics/tech4.pcx",           false, PICKUP_SIMPLE_GLYPH_POWERUP_STAR, 30.0f, 10.0f }
    };
    size_t i;

    for (i = 0; i < sizeof(rules) / sizeof(rules[0]); ++i) {
        if (pv_has_prefix(model_path, rules[i].prefix)) {
            spec->family = family;
            spec->primary_pic = rules[i].primary_pic;
            spec->fallback_pic = rules[i].fallback_pic;
            spec->fallback_is_q1_wad = false;
            spec->prefer_procedural = rules[i].prefer_procedural;
            spec->procedural_glyph = rules[i].glyph;
            spec->base_size = rules[i].base_size;
            spec->offset[0] = 0.0f;
            spec->offset[1] = 0.0f;
            spec->offset[2] = rules[i].oz + 3.5f;
            return true;
        }
    }

    spec->family = family;
    spec->primary_pic = NULL;
    spec->fallback_pic = NULL;
    spec->fallback_is_q1_wad = false;
    spec->prefer_procedural = true;
    spec->procedural_glyph = pv_default_glyph_for_family(family);
    spec->base_size = 28.0f;
    spec->offset[0] = 0.0f;
    spec->offset[1] = 0.0f;
    spec->offset[2] = 8.0f;
    return spec->procedural_glyph != PICKUP_SIMPLE_GLYPH_NONE;
}

static bool pv_simple_spec_q1(const char *model_path,
                              int skinnum,
                              pickup_visibility_family_t family,
                              pickup_simple_icon_spec_t *spec)
{
    static const struct {
        const char *stem;
        const char *wad_lump;
        bool prefer_procedural;
        pickup_simple_glyph_t glyph;
        float base_size;
        float ox, oy, oz;
    } bsp_rules[] = {
        /* Q1 external BSP pickup boxes have origin at their min corner (0,0,0). */
        { "b_bh10",   NULL,          true,  PICKUP_SIMPLE_GLYPH_HEALTH_CROSS, 22.0f, 16.0f, 16.0f, 16.0f },
        { "b_bh25",   NULL,          true,  PICKUP_SIMPLE_GLYPH_HEALTH_CROSS, 26.0f, 16.0f, 16.0f, 18.0f },
        { "b_bh100",  NULL,          true,  PICKUP_SIMPLE_GLYPH_HEALTH_MEGA,  32.0f, 16.0f, 16.0f, 21.0f },
        { "b_shell0", "sb_shells",   false, PICKUP_SIMPLE_GLYPH_AMMO_CRATE,   23.0f, 12.0f, 12.0f, 16.0f },
        { "b_shell1", "sb_shells",   false, PICKUP_SIMPLE_GLYPH_AMMO_CRATE,   28.0f, 16.0f, 16.0f, 18.0f },
        { "b_nail0",  "sb_nails",    false, PICKUP_SIMPLE_GLYPH_AMMO_CRATE,   23.0f, 12.0f, 12.0f, 16.0f },
        { "b_nail1",  "sb_nails",    false, PICKUP_SIMPLE_GLYPH_AMMO_CRATE,   28.0f, 16.0f, 16.0f, 18.0f },
        { "b_lnail0", "r_ammolava",  false, PICKUP_SIMPLE_GLYPH_AMMO_CRATE,   23.0f, 12.0f, 12.0f, 16.0f },
        { "b_lnail1", "r_ammolava",  false, PICKUP_SIMPLE_GLYPH_AMMO_CRATE,   28.0f, 16.0f, 16.0f, 18.0f },
        { "b_rock0",  "sb_rocket",   false, PICKUP_SIMPLE_GLYPH_AMMO_CRATE,   23.0f,  8.0f,  8.0f, 16.0f },
        { "b_rock1",  "sb_rocket",   false, PICKUP_SIMPLE_GLYPH_AMMO_CRATE,   28.0f, 16.0f,  8.0f, 18.0f },
        { "b_mrock0", "r_ammomulti", false, PICKUP_SIMPLE_GLYPH_AMMO_CRATE,   23.0f,  8.0f,  8.0f, 16.0f },
        { "b_mrock1", "r_ammomulti", false, PICKUP_SIMPLE_GLYPH_AMMO_CRATE,   28.0f, 16.0f,  8.0f, 18.0f },
        { "b_batt0",  "sb_cells",    false, PICKUP_SIMPLE_GLYPH_AMMO_CRATE,   23.0f, 12.0f, 12.0f, 16.0f },
        { "b_batt1",  "sb_cells",    false, PICKUP_SIMPLE_GLYPH_AMMO_CRATE,   28.0f, 16.0f, 16.0f, 18.0f },
        { "b_plas0",  "r_ammoplasma",false, PICKUP_SIMPLE_GLYPH_AMMO_CRATE,   23.0f, 12.0f, 12.0f, 16.0f },
        { "b_plas1",  "r_ammoplasma",false, PICKUP_SIMPLE_GLYPH_AMMO_CRATE,   28.0f, 16.0f, 16.0f, 18.0f }
    };
    static const struct {
        const char *stem;
        const char *wad_lump;
        bool prefer_procedural;
        pickup_simple_glyph_t glyph;
        float base_size;
        float oz;
    } progs_rules[] = {
        /* Q1RE standalone MD5 health & ammo models */
        { "health15",       NULL,            true,  PICKUP_SIMPLE_GLYPH_HEALTH_CROSS, 22.0f, 16.0f },
        { "health25",       NULL,            true,  PICKUP_SIMPLE_GLYPH_HEALTH_CROSS, 26.0f, 18.0f },
        { "health100",      NULL,            true,  PICKUP_SIMPLE_GLYPH_HEALTH_MEGA,  32.0f, 21.0f },
        { "shellssmall",    "sb_shells",     false, PICKUP_SIMPLE_GLYPH_AMMO_CRATE,   23.0f, 16.0f },
        { "shellslarge",    "sb_shells",     false, PICKUP_SIMPLE_GLYPH_AMMO_CRATE,   28.0f, 18.0f },
        { "nailssmall",     "sb_nails",      false, PICKUP_SIMPLE_GLYPH_AMMO_CRATE,   23.0f, 16.0f },
        { "nailslarge",     "sb_nails",      false, PICKUP_SIMPLE_GLYPH_AMMO_CRATE,   28.0f, 18.0f },
        { "rocketssmall",   "sb_rocket",     false, PICKUP_SIMPLE_GLYPH_AMMO_CRATE,   23.0f, 16.0f },
        { "rocketslarge",   "sb_rocket",     false, PICKUP_SIMPLE_GLYPH_AMMO_CRATE,   28.0f, 18.0f },
        { "cellssmall",     "sb_cells",      false, PICKUP_SIMPLE_GLYPH_AMMO_CRATE,   23.0f, 16.0f },
        { "cellslarge",     "sb_cells",      false, PICKUP_SIMPLE_GLYPH_AMMO_CRATE,   28.0f, 18.0f },

        /* Armor & shields */
        { "armorshard",     NULL,            true,  PICKUP_SIMPLE_GLYPH_ARMOR_SHARD,  21.0f, 14.0f },
        { "empathy",        "sb_eshld",      false, PICKUP_SIMPLE_GLYPH_ARMOR_SHIELD, 30.0f, 20.0f },
        { "shield",         "r_shield1",     false, PICKUP_SIMPLE_GLYPH_ARMOR_SHIELD, 30.0f, 20.0f },

        /* Weapons (inv2_* active gold HUD tiles, preserving aspect ratio) */
        { "g_shot",         "inv2_sshotgun", false, PICKUP_SIMPLE_GLYPH_WEAPON_BADGE, 24.0f, 20.0f },
        { "g_bloodshot",    "inv2_shotgun",  false, PICKUP_SIMPLE_GLYPH_WEAPON_BADGE, 24.0f, 20.0f },
        { "g_bloodshot2",   "inv2_sshotgun", false, PICKUP_SIMPLE_GLYPH_WEAPON_BADGE, 24.0f, 20.0f },
        { "g_nail",         "inv2_nailgun",  false, PICKUP_SIMPLE_GLYPH_WEAPON_BADGE, 24.0f, 20.0f },
        { "g_nail2",        "inv2_snailgun", false, PICKUP_SIMPLE_GLYPH_WEAPON_BADGE, 24.0f, 20.0f },
        { "g_rock",         "inv2_rlaunch",  false, PICKUP_SIMPLE_GLYPH_WEAPON_BADGE, 24.0f, 20.0f },
        { "g_rock2",        "inv2_srlaunch", false, PICKUP_SIMPLE_GLYPH_WEAPON_BADGE, 24.0f, 20.0f },
        { "g_light",        "inv2_lightng",  false, PICKUP_SIMPLE_GLYPH_WEAPON_BADGE, 22.0f, 20.0f },
        { "g_hammer",       "inv2_mjolnir",  false, PICKUP_SIMPLE_GLYPH_WEAPON_BADGE, 24.0f, 20.0f },
        { "g_laserg",       "inv2_laser",    false, PICKUP_SIMPLE_GLYPH_WEAPON_BADGE, 24.0f, 20.0f },
        { "g_prox",         "inv2_prox",     false, PICKUP_SIMPLE_GLYPH_WEAPON_BADGE, 24.0f, 20.0f },

        /* Backpacks & supplies */
        { "backpack",       NULL,            true,  PICKUP_SIMPLE_GLYPH_AMMO_CRATE,   24.0f, 14.0f },
        { "backpackshells", "sb_shells",     false, PICKUP_SIMPLE_GLYPH_AMMO_CRATE,   24.0f, 14.0f },
        { "backpacknails",  "sb_nails",      false, PICKUP_SIMPLE_GLYPH_AMMO_CRATE,   24.0f, 14.0f },
        { "backpackcells",  "sb_cells",      false, PICKUP_SIMPLE_GLYPH_AMMO_CRATE,   24.0f, 14.0f },
        { "backpacker",     NULL,            true,  PICKUP_SIMPLE_GLYPH_AMMO_CRATE,   25.0f, 14.0f },

        /* Powerups */
        { "quaddama",       "sb_quad",       false, PICKUP_SIMPLE_GLYPH_POWERUP_STAR, 31.0f, 21.0f },
        { "invulner",       "sb_invuln",     false, PICKUP_SIMPLE_GLYPH_POWERUP_STAR, 31.0f, 21.0f },
        { "invisibl",       "sb_invis",      false, PICKUP_SIMPLE_GLYPH_POWERUP_STAR, 30.0f, 20.0f },
        { "suit",           "sb_suit",       false, PICKUP_SIMPLE_GLYPH_POWERUP_STAR, 30.0f, 20.0f },
        { "lavasuit",       "sb_suit",       false, PICKUP_SIMPLE_GLYPH_POWERUP_STAR, 30.0f, 20.0f },
        { "wetsuit",        "sb_wsuit",      false, PICKUP_SIMPLE_GLYPH_POWERUP_STAR, 30.0f, 20.0f },
        { "beltup",         "r_agrav1",      false, PICKUP_SIMPLE_GLYPH_POWERUP_STAR, 30.0f, 20.0f },
        { "horn",           NULL,            true,  PICKUP_SIMPLE_GLYPH_POWERUP_STAR, 29.0f, 20.0f },
        { "g_bunny",        NULL,            true,  PICKUP_SIMPLE_GLYPH_POWERUP_STAR, 28.0f, 18.0f },
        { "item_h_player",  NULL,            true,  PICKUP_SIMPLE_GLYPH_POWERUP_STAR, 28.0f, 18.0f },

        /* Episode runes / sigils */
        { "end1",           "sb_sigil1",     false, PICKUP_SIMPLE_GLYPH_POWERUP_STAR, 28.0f, 20.0f },
        { "end2",           "sb_sigil2",     false, PICKUP_SIMPLE_GLYPH_POWERUP_STAR, 28.0f, 20.0f },
        { "end3",           "sb_sigil3",     false, PICKUP_SIMPLE_GLYPH_POWERUP_STAR, 28.0f, 20.0f },
        { "end4",           "sb_sigil4",     false, PICKUP_SIMPLE_GLYPH_POWERUP_STAR, 28.0f, 20.0f },

        /* Keys */
        { "w_s_key",        "sb_key1",       false, PICKUP_SIMPLE_GLYPH_KEY_CARD,     26.0f, 18.0f },
        { "m_s_key",        "sb_key1",       false, PICKUP_SIMPLE_GLYPH_KEY_CARD,     26.0f, 18.0f },
        { "b_s_key",        "sb_key1",       false, PICKUP_SIMPLE_GLYPH_KEY_CARD,     26.0f, 18.0f },
        { "w_g_key",        "sb_key2",       false, PICKUP_SIMPLE_GLYPH_KEY_CARD,     26.0f, 18.0f },
        { "m_g_key",        "sb_key2",       false, PICKUP_SIMPLE_GLYPH_KEY_CARD,     26.0f, 18.0f },
        { "b_g_key",        "sb_key2",       false, PICKUP_SIMPLE_GLYPH_KEY_CARD,     26.0f, 18.0f }
    };
    const char *stem;
    size_t stem_len;
    size_t i;

    stem_len = pv_extract_stem(model_path, &stem);
    if (stem_len == 0)
        return false;

    if (pv_has_prefix(model_path, "maps/")) {
        for (i = 0; i < sizeof(bsp_rules) / sizeof(bsp_rules[0]); ++i) {
            if (pv_stem_equals(stem, stem_len, bsp_rules[i].stem)) {
                spec->family = family;
                spec->primary_pic = NULL;
                spec->fallback_pic = bsp_rules[i].wad_lump;
                spec->fallback_is_q1_wad = (bsp_rules[i].wad_lump != NULL);
                spec->prefer_procedural = bsp_rules[i].prefer_procedural;
                spec->procedural_glyph = bsp_rules[i].glyph;
                spec->base_size = bsp_rules[i].base_size;
                spec->offset[0] = bsp_rules[i].ox;
                spec->offset[1] = bsp_rules[i].oy;
                spec->offset[2] = bsp_rules[i].oz;
                return true;
            }
        }
        return false;
    }

    if (pv_has_prefix(model_path, "progs/")) {
        if (pv_stem_equals(stem, stem_len, "armor")) {
            spec->family = family;
            spec->primary_pic = NULL;
            spec->fallback_pic = (skinnum >= 2) ? "sb_armor3"
                               : (skinnum == 1) ? "sb_armor2"
                                                : "sb_armor1";
            spec->fallback_is_q1_wad = true;
            spec->prefer_procedural = false;
            spec->procedural_glyph = PICKUP_SIMPLE_GLYPH_ARMOR_VEST;
            spec->base_size = (skinnum >= 2) ? 32.0f
                            : (skinnum == 1) ? 30.0f
                                             : 28.0f;
            spec->offset[0] = 0.0f;
            spec->offset[1] = 0.0f;
            spec->offset[2] = 19.0f;
            return true;
        }
        for (i = 0; i < sizeof(progs_rules) / sizeof(progs_rules[0]); ++i) {
            if (pv_stem_equals(stem, stem_len, progs_rules[i].stem)) {
                spec->family = family;
                spec->primary_pic = NULL;
                spec->fallback_pic = progs_rules[i].wad_lump;
                spec->fallback_is_q1_wad = (progs_rules[i].wad_lump != NULL);
                spec->prefer_procedural = progs_rules[i].prefer_procedural;
                spec->procedural_glyph = progs_rules[i].glyph;
                spec->base_size = progs_rules[i].base_size;
                spec->offset[0] = 0.0f;
                spec->offset[1] = 0.0f;
                spec->offset[2] = progs_rules[i].oz;
                return true;
            }
        }
        /* Custom Q1 mod world pickups (progs/g_*.mdl, mg1_rune*, etc.) */
        spec->family = family;
        spec->primary_pic = NULL;
        spec->fallback_pic = NULL;
        spec->fallback_is_q1_wad = false;
        spec->prefer_procedural = true;
        spec->procedural_glyph = pv_default_glyph_for_family(family);
        spec->base_size = 27.0f;
        spec->offset[0] = 0.0f;
        spec->offset[1] = 0.0f;
        spec->offset[2] = 18.0f;
        return spec->procedural_glyph != PICKUP_SIMPLE_GLYPH_NONE;
    }

    return false;
}

bool PickupVisibilityGetSimpleIconSpec(pickup_visibility_game_t game,
                                       const char *model_path,
                                       int skinnum,
                                       bool has_rotate,
                                       pickup_simple_icon_spec_t *out_spec)
{
    pickup_visibility_family_t family;
    pickup_simple_icon_spec_t tmp;

    if (out_spec)
        memset(out_spec, 0, sizeof(*out_spec));

    family = PickupVisibilityClassifyModelForGame(game, model_path, skinnum, has_rotate);
    if (family == PICKUP_VISIBILITY_FAMILY_NONE)
        return false;

    memset(&tmp, 0, sizeof(tmp));
    if (game == PICKUP_VISIBILITY_GAME_Q1) {
        if (!pv_simple_spec_q1(model_path, skinnum, family, &tmp))
            return false;
    } else {
        if (!pv_simple_spec_q2(model_path, family, &tmp))
            return false;
    }

    if (out_spec)
        *out_spec = tmp;
    return true;
}

void PickupVisibilityComputeSimpleQuadSize(float base_size,
                                           int tex_w,
                                           int tex_h,
                                           float user_scale,
                                           float out_size[2])
{
    float scale = user_scale;
    float h = (base_size > 4.0f) ? base_size : 28.0f;
    float w;
    float aspect = 1.0f;

    if (!out_size)
        return;

    if (scale < 0.5f)
        scale = 0.5f;
    else if (scale > 2.0f)
        scale = 2.0f;

    if (tex_w > 0 && tex_h > 0) {
        aspect = (float)tex_w / (float)tex_h;
        /* Keep very wide/tall icons (e.g. Q1 48x16 INV2_LIGHTNG or 8x16 sigils)
         * proportionate and readable without excessive width bloat. */
        if (aspect > 2.4f) {
            h *= (2.4f / aspect);
            if (h < 15.0f)
                h = 15.0f;
        } else if (aspect < 0.45f) {
            aspect = 0.45f;
        }
    }

    h *= scale;
    w = h * aspect;
    if (w > 48.0f * scale) {
        float shrink = (48.0f * scale) / w;
        w *= shrink;
        h *= shrink;
    }

    out_size[0] = w;
    out_size[1] = h;
}

static float pv_clampf(float v, float lo, float hi)
{
    return (v < lo) ? lo : (v > hi ? hi : v);
}

static float pv_sd_box(float px, float py, float bx, float by, float r)
{
    float qx = fabsf(px) - bx;
    float qy = fabsf(py) - by;
    float ox = (qx > 0.0f) ? qx : 0.0f;
    float oy = (qy > 0.0f) ? qy : 0.0f;
    float inside = (qx > qy) ? qx : qy;
    if (inside > 0.0f)
        inside = 0.0f;
    return sqrtf(ox * ox + oy * oy) + inside - r;
}

static float pv_sd_circle(float px, float py, float r)
{
    return sqrtf(px * px + py * py) - r;
}

static float pv_sd_segment(float px, float py, float ax, float ay, float bx, float by)
{
    float pax = px - ax, pay = py - ay;
    float bax = bx - ax, bay = by - ay;
    float denom = bax * bax + bay * bay;
    float h = (denom > 1e-6f) ? pv_clampf((pax * bax + pay * bay) / denom, 0.0f, 1.0f) : 0.0f;
    float dx = pax - bax * h;
    float dy = pay - bay * h;
    return sqrtf(dx * dx + dy * dy);
}

static uint8_t pv_to_u8(float v)
{
    int iv = (int)(pv_clampf(v, 0.0f, 1.0f) * 255.0f + 0.5f);
    return (uint8_t)iv;
}

bool PickupVisibilityGenerateProceduralIconRGBA(pickup_simple_glyph_t glyph,
                                                pickup_visibility_family_t family,
                                                uint8_t out_rgba[PICKUP_SIMPLE_ICON_PROC_SIZE *
                                                                 PICKUP_SIMPLE_ICON_PROC_SIZE * 4])
{
    const int N = PICKUP_SIMPLE_ICON_PROC_SIZE;
    float base[3];
    int x, y;

    if (!out_rgba || glyph <= PICKUP_SIMPLE_GLYPH_NONE ||
        !PickupVisibilityColor(family, base)) {
        return false;
    }

    for (y = 0; y < N; ++y) {
        /* Normalized coordinates in [-1, +1], y positive downward */
        float py = ((float)y + 0.5f) / (float)N * 2.0f - 1.0f;
        for (x = 0; x < N; ++x) {
            float px = ((float)x + 0.5f) / (float)N * 2.0f - 1.0f;
            float sd_outer = 1.0f;
            float sd_inner = 1.0f;
            float sd_accent = 1.0f;
            float r = 0.0f, g = 0.0f, b = 0.0f, a = 0.0f;
            float shade;

            switch (glyph) {
            case PICKUP_SIMPLE_GLYPH_HEALTH_CROSS: {
                /* Bold Q3A-style rounded medkit cross with bright white inner cross */
                float hbar = pv_sd_box(px, py, 0.72f, 0.25f, 0.10f);
                float vbar = pv_sd_box(px, py, 0.25f, 0.72f, 0.10f);
                sd_outer = (hbar < vbar) ? hbar : vbar;
                float ih = pv_sd_box(px, py, 0.54f, 0.11f, 0.05f);
                float iv = pv_sd_box(px, py, 0.11f, 0.54f, 0.05f);
                sd_accent = (ih < iv) ? ih : iv;
                break;
            }
            case PICKUP_SIMPLE_GLYPH_HEALTH_MEGA: {
                /* Iconic glowing blue Megahealth orb + bold white-cyan cross */
                sd_outer = pv_sd_circle(px, py, 0.84f);
                sd_inner = pv_sd_circle(px, py, 0.62f);
                float ih = pv_sd_box(px, py, 0.50f, 0.16f, 0.05f);
                float iv = pv_sd_box(px, py, 0.16f, 0.50f, 0.05f);
                sd_accent = (ih < iv) ? ih : iv;
                break;
            }
            case PICKUP_SIMPLE_GLYPH_ARMOR_SHARD: {
                /* Faceted crystalline upward armor shard */
                float ax = fabsf(px);
                float top_edge = (ax * 0.85f + (py + 0.82f) * -0.45f);
                float bot_edge = (ax * 0.90f + (py - 0.78f) * 0.55f);
                float side_lim = ax - 0.56f;
                float d = (top_edge > bot_edge) ? top_edge : bot_edge;
                if (side_lim > d)
                    d = side_lim;
                sd_outer = d;
                sd_accent = d + 0.18f;
                break;
            }
            case PICKUP_SIMPLE_GLYPH_ARMOR_VEST: {
                /* Armored shield crest */
                float ax = fabsf(px);
                float top_box = pv_sd_box(px, py + 0.12f, 0.68f, 0.62f, 0.12f);
                float taper = ax * 0.88f + py * 0.65f - 0.76f;
                sd_outer = (top_box > taper) ? top_box : taper;
                sd_accent = pv_sd_box(px, py + 0.18f, 0.40f, 0.14f, 0.05f);
                break;
            }
            case PICKUP_SIMPLE_GLYPH_ARMOR_SHIELD: {
                /* Hexagonal energy shield with glowing core */
                float ax = fabsf(px), ay = fabsf(py);
                float hex = ((ax * 0.866025f + ay * 0.5f) > ay)
                    ? (ax * 0.866025f + ay * 0.5f) : ay;
                sd_outer = hex - 0.80f;
                sd_inner = hex - 0.56f;
                sd_accent = pv_sd_circle(px, py, 0.28f);
                break;
            }
            case PICKUP_SIMPLE_GLYPH_WEAPON_BADGE: {
                /* Tactical diamond badge with crosshair accent */
                float dia = (fabsf(px) + fabsf(py)) * 0.7071f - 0.62f;
                sd_outer = dia;
                float ring = fabsf(pv_sd_circle(px, py, 0.34f)) - 0.055f;
                float ch = pv_sd_box(px, py, 0.44f, 0.045f, 0.01f);
                float cv = pv_sd_box(px, py, 0.045f, 0.44f, 0.01f);
                sd_accent = (ring < ch) ? ring : ch;
                if (cv < sd_accent)
                    sd_accent = cv;
                break;
            }
            case PICKUP_SIMPLE_GLYPH_AMMO_CRATE: {
                /* Three upright cartridges / shells silhouette */
                float c0 = pv_sd_box(px + 0.42f, py + 0.04f, 0.14f, 0.56f, 0.10f);
                float c1 = pv_sd_box(px,         py - 0.06f, 0.14f, 0.62f, 0.10f);
                float c2 = pv_sd_box(px - 0.42f, py + 0.04f, 0.14f, 0.56f, 0.10f);
                sd_outer = (c0 < c1) ? c0 : c1;
                if (c2 < sd_outer)
                    sd_outer = c2;
                float b0 = pv_sd_box(px + 0.42f, py + 0.38f, 0.12f, 0.12f, 0.02f);
                float b1 = pv_sd_box(px,         py + 0.36f, 0.12f, 0.12f, 0.02f);
                float b2 = pv_sd_box(px - 0.42f, py + 0.38f, 0.12f, 0.12f, 0.02f);
                sd_accent = (b0 < b1) ? b0 : b1;
                if (b2 < sd_accent)
                    sd_accent = b2;
                break;
            }
            case PICKUP_SIMPLE_GLYPH_POWERUP_STAR: {
                /* Radiant 4-point star emblem */
                float ax = fabsf(px), ay = fabsf(py);
                float s1 = (ax * 0.36f + ay * 0.93f) - 0.32f;
                float s2 = (ay * 0.36f + ax * 0.93f) - 0.32f;
                float star = (s1 < s2) ? s1 : s2;
                float lim = pv_sd_circle(px, py, 0.86f);
                sd_outer = (star > lim) ? star : lim;
                sd_accent = pv_sd_circle(px, py, 0.24f);
                break;
            }
            case PICKUP_SIMPLE_GLYPH_KEY_CARD: {
                /* Classic key silhouette (ring bow + shaft + teeth) */
                float bow_out = pv_sd_circle(px + 0.34f, py, 0.40f);
                float bow_in  = -pv_sd_circle(px + 0.34f, py, 0.16f);
                float bow = (bow_out > bow_in) ? bow_out : bow_in;
                float shaft = pv_sd_segment(px, py, -0.02f, 0.0f, 0.74f, 0.0f) - 0.11f;
                float t1 = pv_sd_box(px - 0.44f, py - 0.16f, 0.08f, 0.16f, 0.02f);
                float t2 = pv_sd_box(px - 0.66f, py - 0.18f, 0.08f, 0.18f, 0.02f);
                sd_outer = (bow < shaft) ? bow : shaft;
                if (t1 < sd_outer) sd_outer = t1;
                if (t2 < sd_outer) sd_outer = t2;
                sd_accent = pv_sd_segment(px, py, 0.02f, -0.03f, 0.70f, -0.03f) - 0.04f;
                break;
            }
            default:
                return false;
            }

            /* Crisp dark outline (0.095 normalized ~ 3px) for high contrast on any wall.
             * Cutout threshold is clean against alpha-test (>0.666) with zero fringe. */
            const float border_sd = sd_outer - 0.085f;
            if (border_sd <= 0.0f) {
                a = 1.0f;
                /* Top-left key bevel + subtle radial highlight */
                shade = pv_clampf(0.96f - px * 0.18f - py * 0.26f, 0.62f, 1.24f);
                if (glyph == PICKUP_SIMPLE_GLYPH_ARMOR_SHARD && px > 0.0f)
                    shade *= 0.76f; /* Crisp split crystal facet */

                if (sd_outer > 0.0f) {
                    /* Dark charcoal outer rim */
                    r = 0.05f;
                    g = 0.05f;
                    b = 0.07f;
                } else {
                    r = base[0] * shade;
                    g = base[1] * shade;
                    b = base[2] * shade;

                    if (glyph == PICKUP_SIMPLE_GLYPH_HEALTH_MEGA) {
                        if (sd_inner <= 0.0f) {
                            /* Deep rich cobalt interior disc behind white cross */
                            r = base[0] * 0.48f * shade;
                            g = base[1] * 0.55f * shade;
                            b = base[2] * 0.82f * shade;
                        } else {
                            /* Bright cyan-azure glowing outer halo ring */
                            r = pv_clampf(base[0] * 0.8f + 0.18f, 0.0f, 1.0f);
                            g = pv_clampf(base[1] * 1.4f + 0.35f, 0.0f, 1.0f);
                            b = 1.0f;
                        }
                    } else if (glyph == PICKUP_SIMPLE_GLYPH_ARMOR_SHIELD && sd_inner > 0.0f) {
                        /* Bright rim on energy shield */
                        r = pv_clampf(r + 0.28f, 0.0f, 1.0f);
                        g = pv_clampf(g + 0.28f, 0.0f, 1.0f);
                        b = pv_clampf(b + 0.28f, 0.0f, 1.0f);
                    }

                    if (sd_accent <= 0.0f) {
                        if (glyph == PICKUP_SIMPLE_GLYPH_AMMO_CRATE) {
                            /* Warm metallic brass shell bases */
                            r = pv_clampf(0.92f * shade, 0.0f, 1.0f);
                            g = pv_clampf(0.76f * shade, 0.0f, 1.0f);
                            b = pv_clampf(0.28f * shade, 0.0f, 1.0f);
                        } else if (glyph == PICKUP_SIMPLE_GLYPH_ARMOR_SHARD) {
                            /* Bright crystal core facet */
                            r = pv_clampf(r + 0.26f, 0.0f, 1.0f);
                            g = pv_clampf(g + 0.28f, 0.0f, 1.0f);
                            b = pv_clampf(b + 0.24f, 0.0f, 1.0f);
                        } else {
                            /* Crisp white/bright center cross or emblem */
                            r = pv_clampf(0.88f + base[0] * 0.12f, 0.0f, 1.0f);
                            g = pv_clampf(0.90f + base[1] * 0.10f, 0.0f, 1.0f);
                            b = pv_clampf(0.92f + base[2] * 0.08f, 0.0f, 1.0f);
                        }
                    }
                }
            }

            {
                size_t idx = ((size_t)y * (size_t)N + (size_t)x) * 4u;
                out_rgba[idx + 0] = pv_to_u8(r);
                out_rgba[idx + 1] = pv_to_u8(g);
                out_rgba[idx + 2] = pv_to_u8(b);
                out_rgba[idx + 3] = pv_to_u8(a);
            }
        }
    }

    return true;
}

int PickupVisibilityCompareSpriteDepth(float z_view_a, float dist2_a, int order_a,
                                       float z_view_b, float dist2_b, int order_b)
{
    /* Draw farthest camera-plane depth first (back-to-front painter order). */
    if (z_view_a > z_view_b)
        return -1;
    if (z_view_a < z_view_b)
        return 1;
    if (dist2_a > dist2_b)
        return -1;
    if (dist2_a < dist2_b)
        return 1;
    if (order_a < order_b)
        return -1;
    if (order_a > order_b)
        return 1;
    return 0;
}

bool PickupVisibilityColor(pickup_visibility_family_t family,
                           float out_rgb[3])
{
    if (family <= PICKUP_VISIBILITY_FAMILY_NONE ||
        family >= PICKUP_VISIBILITY_FAMILY_COUNT) {
        if (out_rgb) {
            out_rgb[0] = 0.0f;
            out_rgb[1] = 0.0f;
            out_rgb[2] = 0.0f;
        }
        return false;
    }
    if (out_rgb) {
        out_rgb[0] = pickup_visibility_entries[family].color[0];
        out_rgb[1] = pickup_visibility_entries[family].color[1];
        out_rgb[2] = pickup_visibility_entries[family].color[2];
    }
    return true;
}

bool PickupVisibilityColorRGBA8(pickup_visibility_family_t family,
                                float strength,
                                uint8_t out_rgba[4])
{
    float rgb[3];
    float clamped;
    int a;

    if (!PickupVisibilityColor(family, rgb))
        return false;

    clamped = strength;
    if (clamped < 0.0f)
        clamped = 0.0f;
    else if (clamped > 1.0f)
        clamped = 1.0f;

    a = (int)(clamped * 255.0f + 0.5f);
    if (a <= 0)
        return false;
    if (a > 255)
        a = 255;

    if (out_rgba) {
        out_rgba[0] = (uint8_t)(rgb[0] * 255.0f + 0.5f);
        out_rgba[1] = (uint8_t)(rgb[1] * 255.0f + 0.5f);
        out_rgba[2] = (uint8_t)(rgb[2] * 255.0f + 0.5f);
        out_rgba[3] = (uint8_t)a;
    }
    return true;
}

const char *PickupVisibilityFamilyName(pickup_visibility_family_t family)
{
    if (family < PICKUP_VISIBILITY_FAMILY_NONE ||
        family >= PICKUP_VISIBILITY_FAMILY_COUNT)
        return "unknown";
    return pickup_visibility_entries[family].name;
}
