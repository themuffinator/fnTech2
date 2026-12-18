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

#include "common/game_ui_spec.h"

#include <ctype.h>
#include <string.h>

static bool uispec_strieq(const char *a, const char *b)
{
    if (!a || !b)
        return false;
    while (*a && *b) {
        if (tolower((unsigned char)*a) != tolower((unsigned char)*b))
            return false;
        a++;
        b++;
    }
    return *a == '\0' && *b == '\0';
}

/* Shared capability bundles (archetype inheritance) */
#define CAPS_Q2_BASE \
    (FNTECH2_UICAP_CAMPAIGNS | FNTECH2_UICAP_MULTIPLAYER | FNTECH2_UICAP_BOTS | \
     FNTECH2_UICAP_SAVES | FNTECH2_UICAP_QUICKSAVE | FNTECH2_UICAP_MODS | \
     FNTECH2_UICAP_DEMOS | FNTECH2_UICAP_PLAYER_SETUP | FNTECH2_UICAP_PLAYER_MODEL_3D | \
     FNTECH2_UICAP_PLAYER_HAND | FNTECH2_UICAP_PLAYER_RAILCOLOR | FNTECH2_UICAP_Q2_FAMILY | \
     FNTECH2_UICAP_PICKUP_TINT | FNTECH2_UICAP_VWEP_SHADING | FNTECH2_UICAP_CLASSIC_Q2_DLIGHTS)

#define CAPS_Q1_BASE \
    (FNTECH2_UICAP_CAMPAIGNS | FNTECH2_UICAP_MULTIPLAYER | FNTECH2_UICAP_SAVES | \
     FNTECH2_UICAP_QUICKSAVE | FNTECH2_UICAP_MODS | FNTECH2_UICAP_DEMOS | \
     FNTECH2_UICAP_PLAYER_SETUP | FNTECH2_UICAP_PLAYER_COLORS_Q1 | FNTECH2_UICAP_Q1_FAMILY | \
     FNTECH2_UICAP_PICKUP_TINT | FNTECH2_UICAP_VWEP_SHADING)

#define CAPS_MP_ARENA_Q2 \
    (FNTECH2_UICAP_SKIRMISH_PRIMARY | FNTECH2_UICAP_MULTIPLAYER | FNTECH2_UICAP_MODS | \
     FNTECH2_UICAP_DEMOS | FNTECH2_UICAP_PLAYER_SETUP | FNTECH2_UICAP_PLAYER_MODEL_3D | \
     FNTECH2_UICAP_PLAYER_HAND | FNTECH2_UICAP_Q2_FAMILY | FNTECH2_UICAP_CLASSIC_Q2_DLIGHTS)

#define CAPS_STORY_SP_Q2 \
    (FNTECH2_UICAP_CAMPAIGNS | FNTECH2_UICAP_SAVES | FNTECH2_UICAP_QUICKSAVE | \
     FNTECH2_UICAP_DEMOS | FNTECH2_UICAP_Q2_FAMILY | FNTECH2_UICAP_CLASSIC_Q2_DLIGHTS)

#define CAPS_LICENSEE_SPMP \
    (FNTECH2_UICAP_CAMPAIGNS | FNTECH2_UICAP_MULTIPLAYER | FNTECH2_UICAP_SAVES | \
     FNTECH2_UICAP_QUICKSAVE | FNTECH2_UICAP_MODS | FNTECH2_UICAP_DEMOS | \
     FNTECH2_UICAP_PLAYER_SETUP | FNTECH2_UICAP_PLAYER_HAND | FNTECH2_UICAP_DIALOGUE_DUCKING)

#define SKILLS_Q2        4, { "Easy", "Medium", "Hard", "Hard+" }
#define SKILLS_Q1        4, { "Easy", "Normal", "Hard", "Nightmare" }
#define SKILLS_STD       4, { "Easy", "Medium", "Hard", "Nightmare" }
#define SKILLS_NONE      0, { NULL, NULL, NULL, NULL }

#define GT_Q2_STD        4, { "dm", "tdm", "ctf", "coop" }, { "Deathmatch", "Team Deathmatch", "Capture The Flag", "Cooperative" }
#define GT_Q1_STD        3, { "dm", "tdm", "coop" }, { "Deathmatch", "Teamplay", "Cooperative" }
#define GT_QW_STD        3, { "dm", "tdm", "ctf" }, { "Free For All", "Team Deathmatch", "Capture The Flag" }
#define GT_HW_STD        2, { "dm", "siege" }, { "Deathmatch", "Siege" }
#define GT_AQTION        3, { "tdm", "dm", "ctf" }, { "Teamplay", "Deathmatch", "Capture The Flag" }
#define GT_DDAY          2, { "tdm", "dm" }, { "Normandy Assault", "Deathmatch" }
#define GT_PB2           3, { "ctf", "tdm", "dm" }, { "Capture The Flag", "Elimination", "Deathmatch" }
#define GT_NONE          0, { NULL, NULL, NULL, NULL }, { NULL, NULL, NULL, NULL }

#define HUD_FPS_STD      3, { "HEALTH", "ARMOR", "AMMO", NULL, NULL }
#define HUD_HEXEN2       5, { "HEALTH", "ARMOR", "BLUE MANA", "GREEN MANA", "ARTIFACT" }
#define HUD_HERETIC2     3, { "HEALTH", "OFF. MANA", "DEF. MANA", NULL, NULL }
#define HUD_KINGPIN      4, { "HEALTH", "ARMOR", "AMMO", "CASH", NULL }
#define HUD_ANACHRONOX   3, { "HEALTH", "NRG", "PARTY", NULL, NULL }
#define HUD_MINIMAL      1, { "HEALTH", NULL, NULL, NULL, NULL }

#define SND_Q2           "misc/menu1.wav", "misc/menu2.wav", "misc/menu1.wav", "misc/menu3.wav"
#define SND_Q1           "misc/menu1.wav", "misc/menu2.wav", "misc/menu1.wav", "misc/menu3.wav"
#define SND_HEXEN2       "raven/menu1.wav", "raven/menu2.wav", "raven/menu1.wav", "raven/menu3.wav"
#define SND_NONE         "", "", "", ""

static const fntech2_game_ui_spec_t k_specs[FNTECH2_PROFILE_COUNT] = {
    [FNTECH2_PROFILE_INVALID] = {
        FNTECH2_PROFILE_INVALID, "engine", FNTECH2_UI_FAMILY_ENGINE,
        CAPS_Q2_BASE, FNTECH2_HUD_SCHEMA_FPS_STANDARD,
        "Unified id Tech 2 Engine", "newgame", "q2dm1", 27910, true,
        SKILLS_Q2, GT_Q2_STD, ".dm2;.mvd2", SND_Q2,
        "Continue / Quick Play", "Campaigns & Maps",
        "Install official expansions or community mods inside your game basedir.",
        "Record a demo with `record <name>` or place demo files under `demos/`.",
        HUD_FPS_STD
    },
    [FNTECH2_PROFILE_Q2] = {
        FNTECH2_PROFILE_Q2, "q2", FNTECH2_UI_FAMILY_INDUSTRIAL,
        CAPS_Q2_BASE, FNTECH2_HUD_SCHEMA_FPS_STANDARD,
        "Stroggos Industrial", "newgame", "q2dm1", 27910, true,
        SKILLS_Q2, GT_Q2_STD, ".dm2;.mvd2", SND_Q2,
        "Continue / New Game", "Campaigns & Maps",
        "Install official mission packs (xatrix, rogue, ctf), commercial expansions (zaero, jugfull), or community mods in your Quake II basedir.",
        "Record a demo with `record <name>` or place `.dm2`/`.mvd2` files under `demos/`.",
        HUD_FPS_STD
    },
    [FNTECH2_PROFILE_Q2_DEMO] = {
        FNTECH2_PROFILE_Q2_DEMO, "q2-demo", FNTECH2_UI_FAMILY_INDUSTRIAL,
        (CAPS_Q2_BASE & ~FNTECH2_UICAP_MODS), FNTECH2_HUD_SCHEMA_FPS_STANDARD,
        "Shareware Demo Edition", "newgame", "q2dm1", 27910, true,
        SKILLS_Q2, GT_Q2_STD, ".dm2", SND_Q2,
        "Continue / Play Demo", "Demo Campaign & Maps",
        "Official Quake II Demo runs without external mod switching.",
        "Place classic protocol 26-34 `.dm2` demo files under `demos/`.",
        HUD_FPS_STD
    },
    [FNTECH2_PROFILE_Q2_TEST] = {
        FNTECH2_PROFILE_Q2_TEST, "q2-test", FNTECH2_UI_FAMILY_INDUSTRIAL,
        (CAPS_STORY_SP_Q2 | FNTECH2_UICAP_PLAYER_HAND), FNTECH2_HUD_SCHEMA_FPS_STANDARD,
        "October 1997 Tech Test", "map demo1", "demo1", 27910, true,
        SKILLS_Q2, GT_NONE, ".dm2", SND_Q2,
        "Launch Q2Test (demo1)", "Test Levels",
        "Pre-release Q2Test supports baseq2 test levels only.",
        "Place October 1997 protocol 25 `.dm2` demos under `demos/`.",
        HUD_FPS_STD
    },
    [FNTECH2_PROFILE_Q2RE] = {
        FNTECH2_PROFILE_Q2RE, "q2re", FNTECH2_UI_FAMILY_INDUSTRIAL,
        (CAPS_Q2_BASE | FNTECH2_UICAP_MD5_OVERRIDES | FNTECH2_UICAP_WEAPON_WHEEL | FNTECH2_UICAP_ONLINE_SERVICES),
        FNTECH2_HUD_SCHEMA_FPS_STANDARD,
        "2023 Remastered Edition", "newgame", "q2dm1", 27910, true,
        SKILLS_Q2, GT_Q2_STD, ".dm2;.mvd2", SND_Q2,
        "Continue / Campaign", "Campaigns & Maps",
        "Switch between official campaigns (baseq2, xatrix, rogue, q264, cotm) or custom remaster mods.",
        "Record a demo with `record <name>` or place `.dm2`/`.mvd2` demos under `demos/`.",
        HUD_FPS_STD
    },
    [FNTECH2_PROFILE_GRAVITYBONE] = {
        FNTECH2_PROFILE_GRAVITYBONE, "gravitybone", FNTECH2_UI_FAMILY_ARCADE_INDIE,
        (CAPS_STORY_SP_Q2 & ~FNTECH2_UICAP_DEMOS) | FNTECH2_UICAP_CAREER, FNTECH2_HUD_SCHEMA_MINIMAL_SP,
        "Citizen Abel", "newgame\n", "parlo1", 27910, false,
        SKILLS_NONE, GT_NONE, ".dm2", SND_Q2,
        "Start New Game", "Career",
        "Gravity Bone is a standalone single-player story.",
        "Place `.dm2` demo captures under `demos/`.",
        HUD_MINIMAL
    },
    [FNTECH2_PROFILE_TFOL] = {
        FNTECH2_PROFILE_TFOL, "tfol", FNTECH2_UI_FAMILY_ARCADE_INDIE,
        (CAPS_STORY_SP_Q2 & ~FNTECH2_UICAP_DEMOS) | FNTECH2_UICAP_CAREER, FNTECH2_HUD_SCHEMA_MINIMAL_SP,
        "Citizen Abel", "set commentary 0; set skill 1; newgame\n", "bar1", 27910, false,
        SKILLS_NONE, GT_NONE, ".dm2", SND_Q2,
        "1. Thirty Flights of Loving", "Career",
        "Thirty Flights of Loving is a standalone single-player story.",
        "Place `.dm2` demo captures under `demos/`.",
        HUD_MINIMAL
    },
    [FNTECH2_PROFILE_AQTION] = {
        FNTECH2_PROFILE_AQTION, "aqtion", FNTECH2_UI_FAMILY_TACTICAL,
        (CAPS_MP_ARENA_Q2 | FNTECH2_UICAP_BOTS), FNTECH2_HUD_SCHEMA_FPS_STANDARD,
        "Action Quake 2 Tactical", "map urban", "urban", 27910, false,
        SKILLS_NONE, GT_AQTION, ".dm2;.mvd2", SND_Q2,
        "Play AQtion", "Skirmish & Arena Maps",
        "Install additional Action Quake 2 mod folders inside your AQtion basedir.",
        "Record match replays with `record <name>` or place `.dm2`/`.mvd2` files under `demos/`.",
        HUD_FPS_STD
    },
    [FNTECH2_PROFILE_DDAY] = {
        FNTECH2_PROFILE_DDAY, "dday", FNTECH2_UI_FAMILY_TACTICAL,
        CAPS_MP_ARENA_Q2, FNTECH2_HUD_SCHEMA_FPS_STANDARD,
        "WWII Tactical Theater", "map dday1", "dday1", 27910, false,
        SKILLS_NONE, GT_DDAY, ".dm2;.mvd2", SND_Q2,
        "Deploy to Normandy", "Theater Maps",
        "Install additional D-Day theater packs inside your D-Day: Normandy basedir.",
        "Place `.dm2`/`.mvd2` match replays under `demos/`.",
        HUD_FPS_STD
    },
    [FNTECH2_PROFILE_PAINTBALL2] = {
        FNTECH2_PROFILE_PAINTBALL2, "paintball2", FNTECH2_UI_FAMILY_ARCADE_INDIE,
        CAPS_MP_ARENA_Q2, FNTECH2_HUD_SCHEMA_FPS_STANDARD,
        "Competitive Speedball", "map midnight", "midnight", 27910, false,
        SKILLS_NONE, GT_PB2, ".dm2", SND_Q2,
        "Jump Into Match", "Arena & Speedball Maps",
        "Place custom Paintball 2 packs inside `pball/` or mod directories.",
        "Record match replays with `record <name>` or place `.dm2` files under `demos/`.",
        HUD_FPS_STD
    },
    [FNTECH2_PROFILE_KINGPIN] = {
        FNTECH2_PROFILE_KINGPIN, "kingpin", FNTECH2_UI_FAMILY_NOIR_CYBER,
        (CAPS_LICENSEE_SPMP | FNTECH2_UICAP_PLAYER_MODEL_3D), FNTECH2_HUD_SCHEMA_KINGPIN,
        "Gritty Crime Noir", "newgame", "sr1", 31510, true,
        SKILLS_STD, GT_Q2_STD, ".dm2", SND_Q2,
        "Continue / New Crime", "Episodes & Maps",
        "Install Kingpin mods (e.g. bagman, monkeymod, custom maps) in your Kingpin basedir.",
        "Record or place Kingpin protocol 31/32 `.dm2` demos under `demos/`.",
        HUD_KINGPIN
    },
    [FNTECH2_PROFILE_Q1] = {
        FNTECH2_PROFILE_Q1, "q1", FNTECH2_UI_FAMILY_GOTHIC,
        CAPS_Q1_BASE, FNTECH2_HUD_SCHEMA_FPS_STANDARD,
        "Slipgate Dark Fantasy", "map start", "dm4", 26000, true,
        SKILLS_Q1, GT_Q1_STD, ".dem", SND_Q1,
        "Enter the Slipgate", "Episodes & Maps",
        "Install official mission packs (hipnotic, rogue) or community mega-mods (ad, copper, alkaline, dwell, honey) in your Quake basedir.",
        "Record a demo with `record <name>` or place NetQuake `.dem` files under `demos/`.",
        HUD_FPS_STD
    },
    [FNTECH2_PROFILE_Q1RE] = {
        FNTECH2_PROFILE_Q1RE, "q1re", FNTECH2_UI_FAMILY_GOTHIC,
        (CAPS_Q1_BASE | FNTECH2_UICAP_MD5_OVERRIDES | FNTECH2_UICAP_ONLINE_SERVICES), FNTECH2_HUD_SCHEMA_FPS_STANDARD,
        "2021 Remastered Slipgate", "map start", "dm4", 26000, true,
        SKILLS_Q1, GT_Q1_STD, ".dem", SND_Q1,
        "Enter the Slipgate", "Episodes & Dimensions",
        "Switch between id1, hipnotic, rogue, dopa (Dimension of the Past), mg1 (Dimension of the Machine), or community mods.",
        "Record a demo with `record <name>` or place `.dem` files under `demos/`.",
        HUD_FPS_STD
    },
    [FNTECH2_PROFILE_SIN] = {
        FNTECH2_PROFILE_SIN, "sin", FNTECH2_UI_FAMILY_NOIR_CYBER,
        CAPS_LICENSEE_SPMP, FNTECH2_HUD_SCHEMA_FPS_STANDARD,
        "Freeport Cyberpunk Thriller", "newgame", "sin_dm1", 22450, true,
        SKILLS_STD, GT_Q2_STD, ".dm2", SND_Q2,
        "Continue / New Mission", "Missions & Maps",
        "Switch between SiN base (`base`), Wages of Sin (`2015`), or community `.sin` packs.",
        "Place SiN `.dm2` demos under `demos/`.",
        HUD_FPS_STD
    },
    [FNTECH2_PROFILE_HERETIC2] = {
        FNTECH2_PROFILE_HERETIC2, "heretic2", FNTECH2_UI_FAMILY_GOTHIC,
        (CAPS_LICENSEE_SPMP | FNTECH2_UICAP_THIRD_PERSON), FNTECH2_HUD_SCHEMA_HERETIC2,
        "Parthoris Dark Fantasy", "newgame", "dmandoria", 28910, true,
        SKILLS_STD, GT_Q2_STD, ".dm2", SND_Q2,
        "Continue / New Quest", "Realms & Maps",
        "Install Heretic II enhancement packs or custom maps inside your Heretic II basedir.",
        "Record or place Heretic II protocol 51 `.dm2` demos under `demos/`.",
        HUD_HERETIC2
    },
    [FNTECH2_PROFILE_DAIKATANA] = {
        FNTECH2_PROFILE_DAIKATANA, "daikatana", FNTECH2_UI_FAMILY_NOIR_CYBER,
        CAPS_LICENSEE_SPMP, FNTECH2_HUD_SCHEMA_FPS_STANDARD,
        "Four-Era Time Odyssey", "newgame", "e1m1a", 27992, true,
        SKILLS_STD, GT_Q2_STD, ".dm2", SND_Q2,
        "Continue / New Episode", "Eras & Maps",
        "Install Daikatana community patches or map packs inside your Daikatana basedir.",
        "Place `.dm2` demo captures under `demos/`.",
        HUD_FPS_STD
    },
    [FNTECH2_PROFILE_ANACHRONOX] = {
        FNTECH2_PROFILE_ANACHRONOX, "anachronox", FNTECH2_UI_FAMILY_NOIR_CYBER,
        (FNTECH2_UICAP_CAMPAIGNS | FNTECH2_UICAP_SAVES | FNTECH2_UICAP_QUICKSAVE |
         FNTECH2_UICAP_MODS | FNTECH2_UICAP_DEMOS | FNTECH2_UICAP_DIALOGUE_DUCKING),
        FNTECH2_HUD_SCHEMA_ANACHRONOX,
        "Cyberpunk Sci-Fi RPG", "newgame", "bricks", 27910, true,
        SKILLS_NONE, GT_NONE, ".dm2", SND_NONE,
        "Continue / New Journey", "Locations & Maps",
        "Install Anachronox community mods inside your `anoxdata/` basedir.",
        "Place `.dm2` captures under `demos/`.",
        HUD_ANACHRONOX
    },
    [FNTECH2_PROFILE_UFOAI] = {
        FNTECH2_PROFILE_UFOAI, "ufoai", FNTECH2_UI_FAMILY_TACTICAL,
        (FNTECH2_UICAP_OWN_FULLSCREEN_UI | FNTECH2_UICAP_MULTIPLAYER | FNTECH2_UICAP_MODS),
        FNTECH2_HUD_SCHEMA_MINIMAL_SP,
        "Global Tactical Defense", "newgame", "farm", 27910, false,
        SKILLS_NONE, GT_NONE, "", SND_NONE,
        "Launch Geoscape", "Tactical Maps",
        "Manage UFO:AI `.pk3` campaign packs inside `base/`.",
        "UFO:AI uses its native Geoscape/Battlescape UI.",
        HUD_MINIMAL
    },
    [FNTECH2_PROFILE_SOF] = {
        FNTECH2_PROFILE_SOF, "sof", FNTECH2_UI_FAMILY_TACTICAL,
        CAPS_LICENSEE_SPMP, FNTECH2_HUD_SCHEMA_FPS_STANDARD,
        "Global Mercenary Ops", "newgame", "trn1", 28910, true,
        SKILLS_STD, GT_Q2_STD, ".dm2", SND_Q2,
        "Continue / New Mission", "Missions & Maps",
        "Install Soldier of Fortune mission packs or multiplayer mods inside your basedir.",
        "Place `.dm2` demos under `demos/`.",
        HUD_FPS_STD
    },
    [FNTECH2_PROFILE_HEXEN2] = {
        FNTECH2_PROFILE_HEXEN2, "hexen2", FNTECH2_UI_FAMILY_GOTHIC,
        (FNTECH2_UICAP_CAMPAIGNS | FNTECH2_UICAP_MULTIPLAYER | FNTECH2_UICAP_SAVES |
         FNTECH2_UICAP_QUICKSAVE | FNTECH2_UICAP_MODS | FNTECH2_UICAP_DEMOS |
         FNTECH2_UICAP_PLAYER_SETUP | FNTECH2_UICAP_PLAYER_CLASS_H2 |
         FNTECH2_UICAP_PLAYER_COLORS_Q1 | FNTECH2_UICAP_Q1_FAMILY | FNTECH2_UICAP_H2_CLASS_SKILLS),
        FNTECH2_HUD_SCHEMA_HEXEN2,
        "Four Horsemen Dark RPG", "map demo1", "ravdm1", 26900, true,
        4, { "Apprentice", "Squire", "Adept", "Lord" },
        GT_Q1_STD, ".dem", SND_HEXEN2,
        "Begin Quest", "Hubs & Realms",
        "Install Portal of Praevus (`portals`) or HexenC community mods inside your Hexen II basedir.",
        "Record a demo with `record <name>` or place Hexen II `.dem` files under `demos/`.",
        HUD_HEXEN2
    },
    [FNTECH2_PROFILE_KMQ2] = {
        FNTECH2_PROFILE_KMQ2, "kmq2", FNTECH2_UI_FAMILY_INDUSTRIAL,
        CAPS_Q2_BASE, FNTECH2_HUD_SCHEMA_FPS_STANDARD,
        "KMQuake2 / Lazarus Engine", "newgame", "q2dm1", 27910, true,
        SKILLS_Q2, GT_Q2_STD, ".dm2;.mvd2", SND_Q2,
        "Continue / New Campaign", "Campaigns & Arenas",
        "Install KMQuake2 / Lazarus campaigns and `.pk3` mods (basegame..basegame3) in your basedir.",
        "Record a demo with `record <name>` or place `.dm2`/`.mvd2` demos under `demos/`.",
        HUD_FPS_STD
    },
    [FNTECH2_PROFILE_QW] = {
        FNTECH2_PROFILE_QW, "qw", FNTECH2_UI_FAMILY_ARCADE_INDIE,
        (FNTECH2_UICAP_SKIRMISH_PRIMARY | FNTECH2_UICAP_MULTIPLAYER | FNTECH2_UICAP_MODS |
         FNTECH2_UICAP_DEMOS | FNTECH2_UICAP_PLAYER_SETUP | FNTECH2_UICAP_PLAYER_COLORS_Q1 |
         FNTECH2_UICAP_Q1_FAMILY | FNTECH2_UICAP_PICKUP_TINT | FNTECH2_UICAP_VWEP_SHADING),
        FNTECH2_HUD_SCHEMA_FPS_STANDARD,
        "Competitive Arena (Proto 28)", "map dm4", "dm4", 27500, false,
        SKILLS_NONE, GT_QW_STD, ".qwd;.mvd", SND_Q1,
        "Play QuakeWorld", "Arena & Duel Maps",
        "Switch between `qw`, `fortress`, `ktpro`, `ktx`, or custom QuakeWorld mods in your Quake basedir.",
        "Record matches with `record <name>` or place `.qwd`/`.mvd` demos under `demos/`.",
        HUD_FPS_STD
    },
    [FNTECH2_PROFILE_HEXENWORLD] = {
        FNTECH2_PROFILE_HEXENWORLD, "hw", FNTECH2_UI_FAMILY_GOTHIC,
        (FNTECH2_UICAP_SKIRMISH_PRIMARY | FNTECH2_UICAP_MULTIPLAYER | FNTECH2_UICAP_MODS |
         FNTECH2_UICAP_DEMOS | FNTECH2_UICAP_PLAYER_SETUP | FNTECH2_UICAP_PLAYER_CLASS_H2 |
         FNTECH2_UICAP_PLAYER_COLORS_Q1 | FNTECH2_UICAP_Q1_FAMILY |
         FNTECH2_UICAP_H2_CLASS_SKILLS | FNTECH2_UICAP_H2_SIXTH_CLASS),
        FNTECH2_HUD_SCHEMA_HEXEN2,
        "Siege & Class Arena", "map hw1", "hw1", 26950, false,
        SKILLS_NONE, GT_HW_STD, ".qwd;.dem", SND_HEXEN2,
        "Enter HexenWorld", "Arena & Siege Maps",
        "Switch between `hw`, `siege`, `portals`, or custom HexenWorld mods in your Hexen II basedir.",
        "Place HexenWorld `.qwd` replays under `demos/`.",
        HUD_HEXEN2
    },
};

typedef char fntech2_uispec_count_check[
    (sizeof(k_specs) / sizeof(k_specs[0]) == FNTECH2_PROFILE_COUNT) ? 1 : -1];

const fntech2_game_ui_spec_t *Com_GameUI_SpecById(fntech2_profile_id_t id)
{
    if (id < 0 || id >= FNTECH2_PROFILE_COUNT)
        return &k_specs[FNTECH2_PROFILE_INVALID];
    return &k_specs[id];
}

const fntech2_game_ui_spec_t *Com_GameUI_SpecByKey(const char *key)
{
    if (!key || !key[0])
        return &k_specs[FNTECH2_PROFILE_INVALID];
    /* Reuse Com_GameTheme_PaletteByKey so alias resolution stays in one place. */
    const fntech2_theme_palette_t *pal = Com_GameTheme_PaletteByKey(key);
    if (pal && pal->id > FNTECH2_PROFILE_INVALID && pal->id < FNTECH2_PROFILE_COUNT)
        return &k_specs[pal->id];
    for (size_t i = 0; i < FNTECH2_PROFILE_COUNT; ++i) {
        if (k_specs[i].key && uispec_strieq(k_specs[i].key, key))
            return &k_specs[i];
    }
    return &k_specs[FNTECH2_PROFILE_INVALID];
}

const char *Com_GameUI_HexenClassName(int class_id)
{
    switch (class_id) {
    case 1:  return "Paladin";
    case 2:  return "Crusader";
    case 3:  return "Necromancer";
    case 4:  return "Assassin";
    case 5:  return "Demoness";
    case 6:  return "Dwarf";
    default: return "Paladin";
    }
}

const char *Com_GameUI_SkillLabel(const fntech2_game_ui_spec_t *spec, int player_class, int skill)
{
    if (!spec || spec->skill_count <= 0)
        return "";
    if (skill < 0) skill = 0;
    if (skill >= spec->skill_count) skill = spec->skill_count - 1;

    if (spec->caps & FNTECH2_UICAP_H2_CLASS_SKILLS) {
        static const char *const k_h2_skills[5][4] = {
            { "Apprentice", "Squire",       "Adept",       "Lord"        }, /* Paladin */
            { "Gallant",    "Holy Avenger", "Divine Hero", "Legend"      }, /* Crusader */
            { "Sorcerer",   "Dark Servant", "Warlock",     "Lich King"   }, /* Necromancer */
            { "Rogue",      "Cutthroat",    "Executioner", "Widow Maker" }, /* Assassin */
            { "Larva",      "Spawn",        "Fiend",       "Hellion"     }, /* Demoness */
        };
        int c = player_class - 1;
        if (c < 0) c = 0;
        if (c > 4) c = 0;
        return k_h2_skills[c][skill];
    }
    return spec->skill_labels[skill] ? spec->skill_labels[skill] : "";
}

size_t Com_GameUI_SpecCount(void)
{
    return FNTECH2_PROFILE_COUNT;
}
