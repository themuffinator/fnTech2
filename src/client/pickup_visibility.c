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

#include <stddef.h>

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
    if (mode == PICKUP_VISIBILITY_MODE_ALWAYS)
        return true;
    return is_multiplayer;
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
