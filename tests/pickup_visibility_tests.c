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

int main(void)
{
    test_modes();
    test_q2_pickups();
    test_q2_vweps();
    test_q1_pickups_and_weapons();
    test_palette_and_packing();

    if (g_failures > 0) {
        fprintf(stderr, "pickup_visibility_tests: %d failure(s)\n", g_failures);
        return 1;
    }
    printf("pickup_visibility_tests: all checks passed\n");
    return 0;
}
