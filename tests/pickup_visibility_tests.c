/*
Copyright (C) 2026 fnTech2 contributors

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.
*/

#include "client/pickup_visibility.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_failures = 0;

static void check_family(const char *label,
                         pickup_visibility_family_t got,
                         pickup_visibility_family_t want)
{
    if (got != want) {
        fprintf(stderr, "FAIL [%s]: got %d (%s), want %d (%s)\n",
                label,
                (int)got, PickupVisibilityFamilyName(got),
                (int)want, PickupVisibilityFamilyName(want));
        g_failures++;
    }
}

static void check_bool(const char *label, bool got, bool want)
{
    if (got != want) {
        fprintf(stderr, "FAIL [%s]: got %d, want %d\n", label, (int)got, (int)want);
        g_failures++;
    }
}

static void test_modes(void)
{
    check_bool("mode off sp", PickupVisibilityModeActive(0, false), false);
    check_bool("mode off mp", PickupVisibilityModeActive(0, true), false);
    check_bool("mode always sp", PickupVisibilityModeActive(1, false), true);
    check_bool("mode always mp", PickupVisibilityModeActive(1, true), true);
    check_bool("mode mp_only sp", PickupVisibilityModeActive(2, false), false);
    check_bool("mode mp_only mp", PickupVisibilityModeActive(2, true), true);
    check_bool("mode negative", PickupVisibilityModeActive(-1, true), false);
}

static void test_q2_pickups(void)
{
    /* Health tiers (including Q2RE vault paths) */
    check_family("q2 stimpack",
                 PickupVisibilityClassifyModel("models/items/healing/stimpack/tris.md2"),
                 PICKUP_VISIBILITY_FAMILY_HEALTH_STIMPACK);
    check_family("q2 vault stimpack",
                 PickupVisibilityClassifyModel("models/vault/items/healing/stimpack/tris.md2"),
                 PICKUP_VISIBILITY_FAMILY_HEALTH_STIMPACK);
    check_family("q2 medium health",
                 PickupVisibilityClassifyModel("models/items/healing/medium/tris.md2"),
                 PICKUP_VISIBILITY_FAMILY_HEALTH_MEDIUM);
    check_family("q2 vault medium health",
                 PickupVisibilityClassifyModel("models/vault/items/healing/tris.md2"),
                 PICKUP_VISIBILITY_FAMILY_HEALTH_MEDIUM);
    check_family("q2 large health",
                 PickupVisibilityClassifyModel("models/items/healing/large/tris.md2"),
                 PICKUP_VISIBILITY_FAMILY_HEALTH_LARGE);
    check_family("q2 megahealth",
                 PickupVisibilityClassifyModel("models/items/mega_h/tris.md2"),
                 PICKUP_VISIBILITY_FAMILY_HEALTH_MEGA);

    /* Armor tiers & normalization */
    check_family("q2 shard",
                 PickupVisibilityClassifyModel("\\MODELS\\ITEMS\\ARMOR\\SHARD\\TRIS.MD2"),
                 PICKUP_VISIBILITY_FAMILY_ARMOR_SHARD);
    check_family("q2 jacket",
                 PickupVisibilityClassifyModel("models/items/armor/jacket/tris.md2"),
                 PICKUP_VISIBILITY_FAMILY_ARMOR_JACKET);
    check_family("q2 combat",
                 PickupVisibilityClassifyModel("models/items/armor/combat/tris.md2"),
                 PICKUP_VISIBILITY_FAMILY_ARMOR_COMBAT);
    check_family("q2 body",
                 PickupVisibilityClassifyModel("models/items/armor/body/tris.md2"),
                 PICKUP_VISIBILITY_FAMILY_ARMOR_BODY);
    check_family("q2 screen",
                 PickupVisibilityClassifyModel("models/items/armor/screen/tris.md2"),
                 PICKUP_VISIBILITY_FAMILY_ARMOR_SCREEN);
    check_family("q2 shield",
                 PickupVisibilityClassifyModel("models/items/armor/shield/tris.md2"),
                 PICKUP_VISIBILITY_FAMILY_ARMOR_SHIELD);

    /* Weapons & paired ammo */
    check_family("q2 g_rail",
                 PickupVisibilityClassifyModel("models/weapons/g_rail/tris.md2"),
                 PICKUP_VISIBILITY_FAMILY_WEAPON_RAILGUN);
    check_family("q2 slugs",
                 PickupVisibilityClassifyModel("models/items/ammo/slugs/medium/tris.md2"),
                 PICKUP_VISIBILITY_FAMILY_WEAPON_RAILGUN);
    check_family("q2 g_rocket",
                 PickupVisibilityClassifyModel("models/weapons/g_rocket/tris.md2"),
                 PICKUP_VISIBILITY_FAMILY_WEAPON_ROCKET_LAUNCHER);
    check_family("q2 rockets",
                 PickupVisibilityClassifyModel("models/items/ammo/rockets/medium/tris.md2"),
                 PICKUP_VISIBILITY_FAMILY_WEAPON_ROCKET_LAUNCHER);
    check_family("q2 g_bfg",
                 PickupVisibilityClassifyModel("models/weapons/g_bfg/tris.md2"),
                 PICKUP_VISIBILITY_FAMILY_WEAPON_BFG);
    check_family("q2 g_chainf",
                 PickupVisibilityClassifyModel("models/weapons/g_chainf/tris.md2"),
                 PICKUP_VISIBILITY_FAMILY_WEAPON_CHAINFIST);
    check_family("q2 g_etf_rifle",
                 PickupVisibilityClassifyModel("models/weapons/g_etf_rifle/tris.md2"),
                 PICKUP_VISIBILITY_FAMILY_WEAPON_ETF_RIFLE);
    check_family("q2 flechettes",
                 PickupVisibilityClassifyModel("models/ammo/am_flechette/tris.md2"),
                 PICKUP_VISIBILITY_FAMILY_WEAPON_ETF_RIFLE);
    check_family("q2 g_boom (ionripper)",
                 PickupVisibilityClassifyModel("models/weapons/g_boom/tris.md2"),
                 PICKUP_VISIBILITY_FAMILY_WEAPON_IONRIPPER);
    check_family("q2 g_shotx (phalanx)",
                 PickupVisibilityClassifyModel("models/weapons/g_shotx/tris.md2"),
                 PICKUP_VISIBILITY_FAMILY_WEAPON_PHALANX);
    check_family("q2 magslug",
                 PickupVisibilityClassifyModel("models/objects/ammo/tris.md2"),
                 PICKUP_VISIBILITY_FAMILY_WEAPON_PHALANX);
    check_family("q2 g_disint",
                 PickupVisibilityClassifyModel("models/weapons/g_disint/tris.md2"),
                 PICKUP_VISIBILITY_FAMILY_WEAPON_BFG);
    check_family("q2 g_dist (disruptor)",
                 PickupVisibilityClassifyModel("models/weapons/g_dist/tris.md2"),
                 PICKUP_VISIBILITY_FAMILY_WEAPON_DISRUPTOR);
    check_family("q2 ammo nuke",
                 PickupVisibilityClassifyModel("models/items/ammo/nuke/tris.md2"),
                 PICKUP_VISIBILITY_FAMILY_AMMO_NUKE);

    /* Dual-use EF_ROTATE gating (fix over Q2REX: live deployed traps & ticking nukes stay uncolored) */
    check_bool("q2 g_trap requires rotate",
               PickupVisibilityRequiresRotate(PICKUP_VISIBILITY_GAME_Q2, "models/weapons/g_trap/tris.md2"),
               true);
    check_bool("q2 g_nuke requires rotate",
               PickupVisibilityRequiresRotate(PICKUP_VISIBILITY_GAME_Q2, "models/weapons/g_nuke/tris.md2"),
               true);
    check_bool("q2 g_rail does not require rotate",
               PickupVisibilityRequiresRotate(PICKUP_VISIBILITY_GAME_Q2, "models/weapons/g_rail/tris.md2"),
               false);
    check_family("q2 g_trap pickup (rotating)",
                 PickupVisibilityClassifyModelForGame(PICKUP_VISIBILITY_GAME_Q2, "models/weapons/g_trap/tris.md2", 0, true),
                 PICKUP_VISIBILITY_FAMILY_AMMO_TRAP);
    check_family("q2 g_trap deployed (stationary)",
                 PickupVisibilityClassifyModelForGame(PICKUP_VISIBILITY_GAME_Q2, "models/weapons/g_trap/tris.md2", 0, false),
                 PICKUP_VISIBILITY_FAMILY_NONE);
    check_family("q2 g_nuke pickup (rotating)",
                 PickupVisibilityClassifyModelForGame(PICKUP_VISIBILITY_GAME_Q2, "models/weapons/g_nuke/tris.md2", 0, true),
                 PICKUP_VISIBILITY_FAMILY_AMMO_NUKE);
    check_family("q2 g_nuke deployed (stationary)",
                 PickupVisibilityClassifyModelForGame(PICKUP_VISIBILITY_GAME_Q2, "models/weapons/g_nuke/tris.md2", 0, false),
                 PICKUP_VISIBILITY_FAMILY_NONE);

    /* Powerups, CTF techs & keys */
    check_family("q2 quad",
                 PickupVisibilityClassifyModel("models/items/quaddama/tris.md2"),
                 PICKUP_VISIBILITY_FAMILY_POWERUP_QUAD);
    check_family("q2 invuln",
                 PickupVisibilityClassifyModel("models/items/invulner/tris.md2"),
                 PICKUP_VISIBILITY_FAMILY_POWERUP_INVULNERABILITY);
    check_family("q2 ctf tech1",
                 PickupVisibilityClassifyModel("models/ctf/resistance/tris.md2"),
                 PICKUP_VISIBILITY_FAMILY_TECH_RESISTANCE);
    check_family("q2 red key",
                 PickupVisibilityClassifyModel("models/items/keys/red_key/tris.md2"),
                 PICKUP_VISIBILITY_FAMILY_KEY_RED);

    /* Non-pickup exclusions */
    check_family("q2 viewmodel excluded",
                 PickupVisibilityClassifyModel("models/weapons/v_rail/tris.md2"),
                 PICKUP_VISIBILITY_FAMILY_NONE);
    check_family("q2 deployed prox excluded",
                 PickupVisibilityClassifyModel("models/weapons/g_prox/tris.md2"),
                 PICKUP_VISIBILITY_FAMILY_NONE);
    check_family("q2 deployed tesla excluded",
                 PickupVisibilityClassifyModel("models/weapons/g_tesla/tris.md2"),
                 PICKUP_VISIBILITY_FAMILY_NONE);
    check_family("q2 defender shell excluded",
                 PickupVisibilityClassifyModel("models/items/shell/tris.md2"),
                 PICKUP_VISIBILITY_FAMILY_NONE);
    check_family("q2 armor effect excluded",
                 PickupVisibilityClassifyModel("models/items/armor/effect/tris.md2"),
                 PICKUP_VISIBILITY_FAMILY_NONE);
    check_family("q2 spawngro excluded",
                 PickupVisibilityClassifyModel("models/items/spawngro2/tris.md2"),
                 PICKUP_VISIBILITY_FAMILY_NONE);
    check_family("q2 ctf flag excluded",
                 PickupVisibilityClassifyModel("players/male/flag1.md2"),
                 PICKUP_VISIBILITY_FAMILY_NONE);
    check_family("q2 monster excluded",
                 PickupVisibilityClassifyModel("models/monsters/soldier/tris.md2"),
                 PICKUP_VISIBILITY_FAMILY_NONE);
    check_family("q2 bmodel excluded",
                 PickupVisibilityClassifyModel("*12"),
                 PICKUP_VISIBILITY_FAMILY_NONE);
}

static void test_q2_vweps(void)
{
    check_family("q2 vwep railgun #prefix",
                 PickupVisibilityClassifyVwep("#w_railgun.md2"),
                 PICKUP_VISIBILITY_FAMILY_WEAPON_RAILGUN);
    check_family("q2 vwep rocket md5",
                 PickupVisibilityClassifyVwep("players/male/md5/w_rlauncher.md5mesh"),
                 PICKUP_VISIBILITY_FAMILY_WEAPON_ROCKET_LAUNCHER);
    check_family("q2 vwep grenades",
                 PickupVisibilityClassifyVwep("a_grenades.md2"),
                 PICKUP_VISIBILITY_FAMILY_WEAPON_GRENADE_LAUNCHER);
    check_family("q2 vwep tesla",
                 PickupVisibilityClassifyVwep("#a_tesla.md2"),
                 PICKUP_VISIBILITY_FAMILY_AMMO_TESLA);
    check_family("q2 vwep trap",
                 PickupVisibilityClassifyVwep("#a_trap.md2"),
                 PICKUP_VISIBILITY_FAMILY_AMMO_TRAP);
    check_family("q2 vwep custom mod w_",
                 PickupVisibilityClassifyVwep("#w_customgun.md2"),
                 PICKUP_VISIBILITY_FAMILY_WEAPON_OTHER);
    check_family("q2 vwep generic weapon.md2 excluded",
                 PickupVisibilityClassifyVwep("weapon.md2"),
                 PICKUP_VISIBILITY_FAMILY_NONE);
    check_family("q2 vwep g_rail excluded",
                 PickupVisibilityClassifyVwep("models/weapons/g_rail/tris.md2"),
                 PICKUP_VISIBILITY_FAMILY_NONE);
}

static void test_q1_pickups_and_weapons(void)
{
    /* BSP health & ammo boxes + exploding box exclusion */
    check_family("q1 b_bh10",
                 PickupVisibilityClassifyModelForGame(PICKUP_VISIBILITY_GAME_Q1, "maps/b_bh10.bsp", 0, true),
                 PICKUP_VISIBILITY_FAMILY_HEALTH_STIMPACK);
    check_family("q1 b_bh25",
                 PickupVisibilityClassifyModelForGame(PICKUP_VISIBILITY_GAME_Q1, "maps/b_bh25.bsp", 0, true),
                 PICKUP_VISIBILITY_FAMILY_HEALTH_MEDIUM);
    check_family("q1 b_bh100",
                 PickupVisibilityClassifyModelForGame(PICKUP_VISIBILITY_GAME_Q1, "maps/b_bh100.bsp", 0, true),
                 PICKUP_VISIBILITY_FAMILY_HEALTH_MEGA);
    check_family("q1 b_shell1",
                 PickupVisibilityClassifyModelForGame(PICKUP_VISIBILITY_GAME_Q1, "maps/b_shell1.bsp", 0, true),
                 PICKUP_VISIBILITY_FAMILY_WEAPON_SHOTGUN);
    check_family("q1 b_rock0",
                 PickupVisibilityClassifyModelForGame(PICKUP_VISIBILITY_GAME_Q1, "maps/b_rock0.bsp", 0, true),
                 PICKUP_VISIBILITY_FAMILY_WEAPON_ROCKET_LAUNCHER);
    check_family("q1 b_batt1",
                 PickupVisibilityClassifyModelForGame(PICKUP_VISIBILITY_GAME_Q1, "maps/b_batt1.bsp", 0, true),
                 PICKUP_VISIBILITY_FAMILY_WEAPON_PLASMA_BEAM);
    check_family("q1 b_explob excluded",
                 PickupVisibilityClassifyModelForGame(PICKUP_VISIBILITY_GAME_Q1, "maps/b_explob.bsp", 0, true),
                 PICKUP_VISIBILITY_FAMILY_NONE);
    check_family("q1 b_exbox2 excluded",
                 PickupVisibilityClassifyModelForGame(PICKUP_VISIBILITY_GAME_Q1, "maps/b_exbox2.bsp", 0, true),
                 PICKUP_VISIBILITY_FAMILY_NONE);

    /* Q1 shared armor.mdl skinnum 0=green, 1=yellow, 2=red */
    check_family("q1 armor green",
                 PickupVisibilityClassifyModelForGame(PICKUP_VISIBILITY_GAME_Q1, "progs/armor.mdl", 0, true),
                 PICKUP_VISIBILITY_FAMILY_ARMOR_JACKET);
    check_family("q1 armor yellow",
                 PickupVisibilityClassifyModelForGame(PICKUP_VISIBILITY_GAME_Q1, "progs/armor.mdl", 1, true),
                 PICKUP_VISIBILITY_FAMILY_ARMOR_COMBAT);
    check_family("q1 armor red",
                 PickupVisibilityClassifyModelForGame(PICKUP_VISIBILITY_GAME_Q1, "progs/armor.mdl", 2, true),
                 PICKUP_VISIBILITY_FAMILY_ARMOR_BODY);
    check_family("q1re armor md5 red",
                 PickupVisibilityClassifyModelForGame(PICKUP_VISIBILITY_GAME_Q1, "progs/armor.md5mesh", 2, true),
                 PICKUP_VISIBILITY_FAMILY_ARMOR_BODY);

    /* Q1 weapons, powerups, keys, Q1RE MD5 items, and active-effect exclusions */
    check_family("q1 g_rock2",
                 PickupVisibilityClassifyModelForGame(PICKUP_VISIBILITY_GAME_Q1, "progs/g_rock2.mdl", 0, true),
                 PICKUP_VISIBILITY_FAMILY_WEAPON_ROCKET_LAUNCHER);
    check_family("q1 g_light",
                 PickupVisibilityClassifyModelForGame(PICKUP_VISIBILITY_GAME_Q1, "progs/g_light.mdl", 0, true),
                 PICKUP_VISIBILITY_FAMILY_WEAPON_PLASMA_BEAM);
    check_family("q1 quaddama",
                 PickupVisibilityClassifyModelForGame(PICKUP_VISIBILITY_GAME_Q1, "progs/quaddama.mdl", 0, true),
                 PICKUP_VISIBILITY_FAMILY_POWERUP_QUAD);
    check_family("q1 invulner",
                 PickupVisibilityClassifyModelForGame(PICKUP_VISIBILITY_GAME_Q1, "progs/invulner.mdl", 0, true),
                 PICKUP_VISIBILITY_FAMILY_POWERUP_INVULNERABILITY);
    check_family("q1 shield pickup",
                 PickupVisibilityClassifyModelForGame(PICKUP_VISIBILITY_GAME_Q1, "progs/shield.mdl", 0, true),
                 PICKUP_VISIBILITY_FAMILY_ARMOR_SHIELD);
    check_family("q1 p_shield active effect excluded",
                 PickupVisibilityClassifyModelForGame(PICKUP_VISIBILITY_GAME_Q1, "progs/p_shield.mdl", 0, true),
                 PICKUP_VISIBILITY_FAMILY_NONE);
    check_family("q1 g_prox pickup",
                 PickupVisibilityClassifyModelForGame(PICKUP_VISIBILITY_GAME_Q1, "progs/g_prox.mdl", 0, true),
                 PICKUP_VISIBILITY_FAMILY_WEAPON_PROX_LAUNCHER);
    check_family("q1 proxbomb deployed excluded",
                 PickupVisibilityClassifyModelForGame(PICKUP_VISIBILITY_GAME_Q1, "progs/proxbomb.mdl", 0, true),
                 PICKUP_VISIBILITY_FAMILY_NONE);
    check_family("q1 silver key",
                 PickupVisibilityClassifyModelForGame(PICKUP_VISIBILITY_GAME_Q1, "progs/w_s_key.mdl", 0, true),
                 PICKUP_VISIBILITY_FAMILY_KEY_SILVER);
    check_family("q1 gold key",
                 PickupVisibilityClassifyModelForGame(PICKUP_VISIBILITY_GAME_Q1, "progs/m_g_key.mdl", 0, true),
                 PICKUP_VISIBILITY_FAMILY_KEY_GOLD);
    check_family("q1re health100",
                 PickupVisibilityClassifyModelForGame(PICKUP_VISIBILITY_GAME_Q1, "progs/health100.md5mesh", 0, true),
                 PICKUP_VISIBILITY_FAMILY_HEALTH_MEGA);

    /* Q1 weapon models, external vweps, bitmasks, and firing sounds */
    check_family("q1 v_rock2",
                 PickupVisibilityClassifyVwepForGame(PICKUP_VISIBILITY_GAME_Q1, "progs/v_rock2.mdl"),
                 PICKUP_VISIBILITY_FAMILY_WEAPON_ROCKET_LAUNCHER);
    check_family("q1 v_light",
                 PickupVisibilityClassifyVwepForGame(PICKUP_VISIBILITY_GAME_Q1, "progs/v_light.mdl"),
                 PICKUP_VISIBILITY_FAMILY_WEAPON_PLASMA_BEAM);
    check_family("q1 v_axe",
                 PickupVisibilityClassifyVwepForGame(PICKUP_VISIBILITY_GAME_Q1, "progs/v_axe.mdl"),
                 PICKUP_VISIBILITY_FAMILY_WEAPON_BLASTER);
    check_family("q1 v_hammer",
                 PickupVisibilityClassifyVwepForGame(PICKUP_VISIBILITY_GAME_Q1, "progs/v_hammer.mdl"),
                 PICKUP_VISIBILITY_FAMILY_WEAPON_CHAINFIST);
    check_family("q1 w_spike excluded",
                 PickupVisibilityClassifyVwepForGame(PICKUP_VISIBILITY_GAME_Q1, "progs/w_spike.mdl"),
                 PICKUP_VISIBILITY_FAMILY_NONE);
    check_family("q1 vw_player excluded",
                 PickupVisibilityClassifyVwepForGame(PICKUP_VISIBILITY_GAME_Q1, "progs/vw_player.mdl"),
                 PICKUP_VISIBILITY_FAMILY_NONE);
    check_family("q1 external vw_rock2",
                 PickupVisibilityClassifyVwepForGame(PICKUP_VISIBILITY_GAME_Q1, "progs/vw_rock2.mdl"),
                 PICKUP_VISIBILITY_FAMILY_WEAPON_ROCKET_LAUNCHER);

    check_family("q1 bits IT_AXE",
                 PickupVisibilityClassifyQ1WeaponBits(4096u),
                 PICKUP_VISIBILITY_FAMILY_WEAPON_BLASTER);
    check_family("q1 bits IT_ROCKET_LAUNCHER",
                 PickupVisibilityClassifyQ1WeaponBits(32u),
                 PICKUP_VISIBILITY_FAMILY_WEAPON_ROCKET_LAUNCHER);
    check_family("q1 bits IT_LIGHTNING",
                 PickupVisibilityClassifyQ1WeaponBits(64u),
                 PICKUP_VISIBILITY_FAMILY_WEAPON_PLASMA_BEAM);

    check_family("q1 sound sgun1 (RL)",
                 PickupVisibilityClassifyQ1Sound("weapons/sgun1.wav"),
                 PICKUP_VISIBILITY_FAMILY_WEAPON_ROCKET_LAUNCHER);
    check_family("q1 sound guncock (SG)",
                 PickupVisibilityClassifyQ1Sound("weapons/guncock.wav"),
                 PICKUP_VISIBILITY_FAMILY_WEAPON_SHOTGUN);
    check_family("q1 sound lstart (LG)",
                 PickupVisibilityClassifyQ1Sound("weapons/lstart.wav"),
                 PICKUP_VISIBILITY_FAMILY_WEAPON_PLASMA_BEAM);
    check_family("q1 sound non-weapon",
                 PickupVisibilityClassifyQ1Sound("player/pain1.wav"),
                 PICKUP_VISIBILITY_FAMILY_NONE);
}

static void test_palette_and_packing(void)
{
    float rgb[3] = { 1.0f, 1.0f, 1.0f };
    uint8_t rgba[4] = { 1, 2, 3, 4 };

    check_bool("color NONE returns false",
               PickupVisibilityColor(PICKUP_VISIBILITY_FAMILY_NONE, rgb), false);
    check_bool("color OOB returns false",
               PickupVisibilityColor(PICKUP_VISIBILITY_FAMILY_COUNT, rgb), false);
    check_bool("rgba zero strength returns false",
               PickupVisibilityColorRGBA8(PICKUP_VISIBILITY_FAMILY_WEAPON_RAILGUN, 0.0f, rgba), false);

    for (int f = PICKUP_VISIBILITY_FAMILY_NONE + 1; f < PICKUP_VISIBILITY_FAMILY_COUNT; f++) {
        pickup_visibility_family_t fam = (pickup_visibility_family_t)f;
        float c[3] = { -1.0f, -1.0f, -1.0f };
        uint8_t p_full[4] = { 0, 0, 0, 0 };
        uint8_t p_half[4] = { 0, 0, 0, 0 };

        if (!PickupVisibilityColor(fam, c)) {
            fprintf(stderr, "FAIL [palette missing]: family %d (%s)\n",
                    f, PickupVisibilityFamilyName(fam));
            g_failures++;
            continue;
        }
        for (int k = 0; k < 3; k++) {
            if (!isfinite(c[k]) || c[k] < 0.0f || c[k] > 1.0f) {
                fprintf(stderr, "FAIL [palette range]: family %d ch %d = %f\n", f, k, c[k]);
                g_failures++;
            }
        }
        if (!PickupVisibilityColorRGBA8(fam, 1.0f, p_full) || p_full[3] != 255) {
            fprintf(stderr, "FAIL [rgba full]: family %d alpha=%u\n", f, p_full[3]);
            g_failures++;
        }
        if (!PickupVisibilityColorRGBA8(fam, 0.5f, p_half) || p_half[3] < 126 || p_half[3] > 129) {
            fprintf(stderr, "FAIL [rgba half]: family %d alpha=%u\n", f, p_half[3]);
            g_failures++;
        }
    }

    /* Armor tiers must stay visually distinct (green vs yellow vs red) */
    float green[3], yellow[3], red[3];
    PickupVisibilityColor(PICKUP_VISIBILITY_FAMILY_ARMOR_JACKET, green);
    PickupVisibilityColor(PICKUP_VISIBILITY_FAMILY_ARMOR_COMBAT, yellow);
    PickupVisibilityColor(PICKUP_VISIBILITY_FAMILY_ARMOR_BODY, red);
    check_bool("green armor G > R", green[1] > green[0], true);
    check_bool("yellow armor R & G > B", yellow[0] > yellow[2] && yellow[1] > yellow[2], true);
    check_bool("red armor R > G", red[0] > red[1], true);
}

static void check_effect(const char *label,
                         pickup_visibility_effect_t got,
                         pickup_visibility_effect_t expected)
{
    if (got != expected) {
        fprintf(stderr, "FAIL [%s]: got effect %d, expected %d\n",
                label, (int)got, (int)expected);
        g_failures++;
    }
}

static void test_simple_item_modes_specs_and_sorting(void)
{
    /* Single cvar gate modes 0..4 */
    check_effect("pickup style 0 SP",
                 PickupVisibilityResolvePickupEffect(0, false),
                 PICKUP_VISIBILITY_EFFECT_NONE);
    check_effect("pickup style 1 SP",
                 PickupVisibilityResolvePickupEffect(1, false),
                 PICKUP_VISIBILITY_EFFECT_COLORED);
    check_effect("pickup style 2 SP",
                 PickupVisibilityResolvePickupEffect(2, false),
                 PICKUP_VISIBILITY_EFFECT_NONE);
    check_effect("pickup style 2 MP",
                 PickupVisibilityResolvePickupEffect(2, true),
                 PICKUP_VISIBILITY_EFFECT_COLORED);
    check_effect("pickup style 3 SP",
                 PickupVisibilityResolvePickupEffect(3, false),
                 PICKUP_VISIBILITY_EFFECT_SIMPLE_ICON);
    check_effect("pickup style 3 MP",
                 PickupVisibilityResolvePickupEffect(3, true),
                 PICKUP_VISIBILITY_EFFECT_SIMPLE_ICON);
    check_effect("pickup style 4 SP",
                 PickupVisibilityResolvePickupEffect(4, false),
                 PICKUP_VISIBILITY_EFFECT_NONE);
    check_effect("pickup style 4 MP",
                 PickupVisibilityResolvePickupEffect(4, true),
                 PICKUP_VISIBILITY_EFFECT_SIMPLE_ICON);
    check_effect("pickup style out-of-range",
                 PickupVisibilityResolvePickupEffect(9, true),
                 PICKUP_VISIBILITY_EFFECT_NONE);
    check_bool("vwep mode ignores simple-only value 3",
               PickupVisibilityModeActive(3, true), false);

    /* Q2/Q2RE simple item specs */
    pickup_simple_icon_spec_t spec;
    check_bool("q2 railgun weapon spec",
               PickupVisibilityGetSimpleIconSpec(PICKUP_VISIBILITY_GAME_Q2,
                                                 "models/weapons/g_rail/tris.md2",
                                                 0, true, &spec), true);
    check_bool("q2 railgun primary wheel png",
               spec.primary_pic && strcmp(spec.primary_pic, "pics/wheel/w_railgun.png") == 0, true);
    check_bool("q2 railgun fallback pcx",
               spec.fallback_pic && strcmp(spec.fallback_pic, "pics/w_railgun.pcx") == 0, true);
    check_bool("q2 railgun not wad", spec.fallback_is_q1_wad, false);

    /* Rocket launcher weapon vs rocket ammo must resolve to distinct icons */
    pickup_simple_icon_spec_t rl_spec, rkt_spec;
    check_bool("q2 rl spec",
               PickupVisibilityGetSimpleIconSpec(PICKUP_VISIBILITY_GAME_Q2,
                                                 "models/weapons/g_rocket/tris.md2",
                                                 0, true, &rl_spec), true);
    check_bool("q2 rockets ammo spec",
               PickupVisibilityGetSimpleIconSpec(PICKUP_VISIBILITY_GAME_Q2,
                                                 "models/items/ammo/rockets/medium/tris.md2",
                                                 0, true, &rkt_spec), true);
    check_bool("q2 rl vs rockets ammo distinct icon",
               rl_spec.fallback_pic && rkt_spec.fallback_pic &&
               strcmp(rl_spec.fallback_pic, rkt_spec.fallback_pic) != 0, true);

    /* Dual-use trap/nuke stationary hazard must NOT become a simple icon */
    check_bool("q2 deployed trap excluded",
               PickupVisibilityGetSimpleIconSpec(PICKUP_VISIBILITY_GAME_Q2,
                                                 "models/weapons/g_trap/tris.md2",
                                                 0, false, &spec), false);
    check_bool("q2 rotating trap pickup allowed",
               PickupVisibilityGetSimpleIconSpec(PICKUP_VISIBILITY_GAME_Q2,
                                                 "models/weapons/g_trap/tris.md2",
                                                 0, true, &spec), true);

    /* Health tiers prefer procedural distinct icons with ascending size */
    pickup_simple_icon_spec_t h_stim, h_mega;
    check_bool("q2 stimpack spec",
               PickupVisibilityGetSimpleIconSpec(PICKUP_VISIBILITY_GAME_Q2,
                                                 "models/items/healing/stimpack/tris.md2",
                                                 0, true, &h_stim), true);
    check_bool("q2 mega spec",
               PickupVisibilityGetSimpleIconSpec(PICKUP_VISIBILITY_GAME_Q2,
                                                 "models/items/mega_h/tris.md2",
                                                 0, true, &h_mega), true);
    check_bool("q2 health prefers procedural", h_stim.prefer_procedural && h_mega.prefer_procedural, true);
    check_bool("q2 mega larger than stimpack", h_mega.base_size > h_stim.base_size, true);

    /* Q1/Q1RE simple item specs: BSP box centering & skinnum-aware armor */
    pickup_simple_icon_spec_t q1_bh25, q1_rock0, q1_arm0, q1_arm2, q1_lg;
    check_bool("q1 b_bh25 spec",
               PickupVisibilityGetSimpleIconSpec(PICKUP_VISIBILITY_GAME_Q1,
                                                 "maps/b_bh25.bsp", 0, true, &q1_bh25), true);
    check_bool("q1 b_bh25 centered XY (+16,+16)",
               q1_bh25.offset[0] == 16.0f && q1_bh25.offset[1] == 16.0f && q1_bh25.offset[2] > 10.0f, true);
    check_bool("q1 b_rock0 spec",
               PickupVisibilityGetSimpleIconSpec(PICKUP_VISIBILITY_GAME_Q1,
                                                 "maps/b_rock0.bsp", 0, true, &q1_rock0), true);
    check_bool("q1 b_rock0 wad lump sb_rocket",
               q1_rock0.fallback_is_q1_wad && q1_rock0.fallback_pic &&
               strcmp(q1_rock0.fallback_pic, "sb_rocket") == 0, true);
    check_bool("q1 armor skin 0",
               PickupVisibilityGetSimpleIconSpec(PICKUP_VISIBILITY_GAME_Q1,
                                                 "progs/armor.mdl", 0, true, &q1_arm0), true);
    check_bool("q1 armor skin 2",
               PickupVisibilityGetSimpleIconSpec(PICKUP_VISIBILITY_GAME_Q1,
                                                 "progs/armor.mdl", 2, true, &q1_arm2), true);
    check_bool("q1 armor skin 0 vs 2 distinct wad lumps",
               q1_arm0.fallback_pic && q1_arm2.fallback_pic &&
               strcmp(q1_arm0.fallback_pic, "sb_armor1") == 0 &&
               strcmp(q1_arm2.fallback_pic, "sb_armor3") == 0, true);
    check_bool("q1 g_light spec",
               PickupVisibilityGetSimpleIconSpec(PICKUP_VISIBILITY_GAME_Q1,
                                                 "progs/g_light.mdl", 0, true, &q1_lg), true);
    check_bool("q1 g_light wad lump inv2_lightng",
               q1_lg.fallback_is_q1_wad && q1_lg.fallback_pic &&
               strcmp(q1_lg.fallback_pic, "inv2_lightng") == 0, true);
    check_bool("q1 exploding barrel excluded",
               PickupVisibilityGetSimpleIconSpec(PICKUP_VISIBILITY_GAME_Q1,
                                                 "maps/b_explob.bsp", 0, true, &spec), false);

    /* Quad sizing preserves aspect ratio & clamps wide/narrow/scale extremes */
    float sz[2];
    PickupVisibilityComputeSimpleQuadSize(28.0f, 24, 24, 1.0f, sz);
    check_bool("square icon 28x28", fabsf(sz[0] - 28.0f) < 0.01f && fabsf(sz[1] - 28.0f) < 0.01f, true);
    PickupVisibilityComputeSimpleQuadSize(22.0f, 48, 16, 1.0f, sz);
    check_bool("wide 48x16 icon capped <= 48 wide and wider than tall",
               sz[0] <= 48.01f && sz[0] > sz[1] * 2.0f && sz[1] >= 14.0f, true);
    PickupVisibilityComputeSimpleQuadSize(28.0f, 24, 24, 5.0f, sz);
    check_bool("user_scale clamped to 2.0", sz[0] <= 96.01f && sz[1] <= 56.01f, true);

    /* Procedural 128x128 RGBA icons: every glyph has transparent corners and solid silhouette */
    uint8_t rgba[PICKUP_SIMPLE_ICON_PROC_SIZE * PICKUP_SIMPLE_ICON_PROC_SIZE * 4];
    const int total_px = PICKUP_SIMPLE_ICON_PROC_SIZE * PICKUP_SIMPLE_ICON_PROC_SIZE;
    for (int g = PICKUP_SIMPLE_GLYPH_HEALTH_CROSS; g <= PICKUP_SIMPLE_GLYPH_KEY_CARD; g++) {
        check_bool("procedural icon generates",
                   PickupVisibilityGenerateProceduralIconRGBA(
                       (pickup_simple_glyph_t)g,
                       PICKUP_VISIBILITY_FAMILY_HEALTH_MEGA, rgba), true);
        int opaque_px = 0;
        for (int p = 0; p < total_px; p++) {
            if (rgba[p * 4 + 3] >= 200)
                opaque_px++;
        }
        check_bool("procedural icon corner transparent", rgba[3] == 0, true);
        check_bool("procedural icon has substantial silhouette",
                   opaque_px > total_px / 10 && opaque_px < (total_px * 95) / 100, true);
    }

    /* Back-to-front view-depth comparator */
    check_bool("farther z_view sorts before nearer",
               PickupVisibilityCompareSpriteDepth(500.0f, 250000.0f, 1,
                                                  120.0f, 14400.0f, 0) < 0, true);
    check_bool("nearer z_view sorts after farther",
               PickupVisibilityCompareSpriteDepth(120.0f, 14400.0f, 0,
                                                  500.0f, 250000.0f, 1) > 0, true);
    check_bool("same z_view breaks tie by dist2 desc",
               PickupVisibilityCompareSpriteDepth(200.0f, 60000.0f, 0,
                                                  200.0f, 40000.0f, 1) < 0, true);
    check_bool("exact depth tie breaks deterministically by order",
               PickupVisibilityCompareSpriteDepth(200.0f, 40000.0f, 2,
                                                  200.0f, 40000.0f, 5) < 0, true);
}

int main(void)
{
    test_modes();
    test_q2_pickups();
    test_q2_vweps();
    test_q1_pickups_and_weapons();
    test_palette_and_packing();
    test_simple_item_modes_specs_and_sorting();

    if (g_failures > 0) {
        fprintf(stderr, "pickup_visibility_tests: %d failure(s)\n", g_failures);
        return 1;
    }
    printf("pickup_visibility_tests: all checks passed\n");
    return 0;
}
