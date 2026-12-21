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

#include "shared/shared.h"
#if USE_CLIENT || USE_SERVER
#include "common/cvar.h"
#else
/* Extended engine cvar flags matching inc/common/cvar.h for standalone builds. */
#define CVAR_CHEAT          BIT(5)
#define CVAR_PRIVATE        BIT(6)
#define CVAR_ROM            BIT(7)
#define CVAR_MODIFIED       BIT(8)
#define CVAR_CUSTOM         BIT(9)
#define CVAR_WEAK           BIT(10)
#define CVAR_GAME           BIT(11)
#define CVAR_NOARCHIVE      BIT(12)
#define CVAR_NOARCHIVEMASK  (CVAR_NOSET | CVAR_CHEAT | CVAR_PRIVATE | CVAR_ROM | CVAR_NOARCHIVE)
#endif
#include "common/game_cvar_profile.h"

#include <ctype.h>
#include <string.h>

/* Ensure all registered profile IDs fit cleanly in the 64-bit profile mask. */
typedef char fntech2_cvar_profile_mask_check[
    (FNTECH2_PROFILE_COUNT <= 64) ? 1 : -1];

/* Convenience profile bit shorthands */
#define PBIT(x)  FNTECH2_PROFILE_BIT(FNTECH2_PROFILE_##x)

#define PMASK_ALL \
    (PBIT(Q2) | PBIT(Q2_DEMO) | PBIT(Q2_TEST) | PBIT(Q2RE) | \
     PBIT(GRAVITYBONE) | PBIT(TFOL) | PBIT(AQTION) | PBIT(DDAY) | \
     PBIT(PAINTBALL2) | PBIT(KINGPIN) | PBIT(Q1) | PBIT(Q1RE) | \
     PBIT(SIN) | PBIT(HERETIC2) | PBIT(DAIKATANA) | PBIT(ANACHRONOX) | \
     PBIT(UFOAI) | PBIT(SOF) | PBIT(HEXEN2) | PBIT(KMQ2) | \
     PBIT(QW) | PBIT(HEXENWORLD))

#define PMASK_Q1_ONLY          (PBIT(Q1) | PBIT(Q1RE))
#define PMASK_Q1_NETQUAKE      (PBIT(Q1) | PBIT(Q1RE) | PBIT(HEXEN2))
#define PMASK_QW_FAMILY        (PBIT(QW) | PBIT(HEXENWORLD))
#define PMASK_HEXEN2_FAMILY    (PBIT(HEXEN2) | PBIT(HEXENWORLD))
#define PMASK_Q1_RUNTIME       (PMASK_Q1_NETQUAKE | PMASK_QW_FAMILY)
#define PMASK_BLENDO           (PBIT(GRAVITYBONE) | PBIT(TFOL))
#define PMASK_KMQ2_FAMILY      (PMASK_BLENDO | PBIT(KMQ2))
#define PMASK_SP_ONLY          (PBIT(Q2_TEST) | PBIT(GRAVITYBONE) | PBIT(TFOL) | PBIT(ANACHRONOX))
#define PMASK_DIALOGUE_DUCKING (PBIT(KINGPIN) | PBIT(SIN) | PBIT(HERETIC2) | \
                                PBIT(DAIKATANA) | PBIT(ANACHRONOX) | PBIT(SOF))
#define PMASK_NON_Q2RE         (PMASK_ALL & ~PBIT(Q2RE))

/*
 * Authoritative default network port per profile (must stay in lockstep with
 * Com_GameUI_SpecById()->default_port, enforced by game_cvar_profile_tests).
 */
static const int k_default_ports[FNTECH2_PROFILE_COUNT] = {
    [FNTECH2_PROFILE_INVALID]     = 27910,
    [FNTECH2_PROFILE_Q2]          = 27910,
    [FNTECH2_PROFILE_Q2_DEMO]     = 27910,
    [FNTECH2_PROFILE_Q2_TEST]     = 27910,
    [FNTECH2_PROFILE_Q2RE]        = 27910,
    [FNTECH2_PROFILE_GRAVITYBONE] = 27910,
    [FNTECH2_PROFILE_TFOL]        = 27910,
    [FNTECH2_PROFILE_AQTION]      = 27910,
    [FNTECH2_PROFILE_DDAY]        = 27910,
    [FNTECH2_PROFILE_PAINTBALL2]  = 27910,
    [FNTECH2_PROFILE_KINGPIN]     = 31510,
    [FNTECH2_PROFILE_Q1]          = 26000,
    [FNTECH2_PROFILE_Q1RE]        = 26000,
    [FNTECH2_PROFILE_SIN]         = 22450,
    [FNTECH2_PROFILE_HERETIC2]    = 28910,
    [FNTECH2_PROFILE_DAIKATANA]   = 27992,
    [FNTECH2_PROFILE_ANACHRONOX]  = 27910,
    [FNTECH2_PROFILE_UFOAI]       = 27910,
    [FNTECH2_PROFILE_SOF]         = 28910,
    [FNTECH2_PROFILE_HEXEN2]      = 26900,
    [FNTECH2_PROFILE_KMQ2]        = 27910,
    [FNTECH2_PROFILE_QW]          = 27500,
    [FNTECH2_PROFILE_HEXENWORLD]  = 26950,
};

typedef char fntech2_cvar_port_count_check[
    (sizeof(k_default_ports) / sizeof(k_default_ports[0]) == FNTECH2_PROFILE_COUNT) ? 1 : -1];

/*
 * Pure C key/alias lookup table so standalone C tests (such as presets_tests)
 * can resolve profile keys without linking C++ game_profile.cpp.
 */
typedef struct {
    const char          *key;
    fntech2_profile_id_t id;
} cvar_profile_key_map_t;

static const cvar_profile_key_map_t k_profile_keys[] = {
    { "q2",                      FNTECH2_PROFILE_Q2 },
    { "quake2",                  FNTECH2_PROFILE_Q2 },
    { "q2-retail",               FNTECH2_PROFILE_Q2 },
    { "q2-demo",                 FNTECH2_PROFILE_Q2_DEMO },
    { "q2demo",                  FNTECH2_PROFILE_Q2_DEMO },
    { "quake2-demo",             FNTECH2_PROFILE_Q2_DEMO },
    { "q2-test",                 FNTECH2_PROFILE_Q2_TEST },
    { "q2test",                  FNTECH2_PROFILE_Q2_TEST },
    { "quake2-test",             FNTECH2_PROFILE_Q2_TEST },
    { "q2re",                    FNTECH2_PROFILE_Q2RE },
    { "quake2re",                FNTECH2_PROFILE_Q2RE },
    { "q2-rerelease",            FNTECH2_PROFILE_Q2RE },
    { "rerelease",               FNTECH2_PROFILE_Q2RE },
    { "gravitybone",             FNTECH2_PROFILE_GRAVITYBONE },
    { "gb",                      FNTECH2_PROFILE_GRAVITYBONE },
    { "gravity-bone",            FNTECH2_PROFILE_GRAVITYBONE },
    { "gravity_bone",            FNTECH2_PROFILE_GRAVITYBONE },
    { "tfol",                    FNTECH2_PROFILE_TFOL },
    { "thirtyflightsofloving",   FNTECH2_PROFILE_TFOL },
    { "thirty-flights-of-loving",FNTECH2_PROFILE_TFOL },
    { "thirtyflights",           FNTECH2_PROFILE_TFOL },
    { "aqtion",                  FNTECH2_PROFILE_AQTION },
    { "aq2",                     FNTECH2_PROFILE_AQTION },
    { "action",                  FNTECH2_PROFILE_AQTION },
    { "actionquake2",            FNTECH2_PROFILE_AQTION },
    { "dday",                    FNTECH2_PROFILE_DDAY },
    { "dday-normandy",           FNTECH2_PROFILE_DDAY },
    { "ddaynormandy",            FNTECH2_PROFILE_DDAY },
    { "normandy",                FNTECH2_PROFILE_DDAY },
    { "paintball2",              FNTECH2_PROFILE_PAINTBALL2 },
    { "pb2",                     FNTECH2_PROFILE_PAINTBALL2 },
    { "pball",                   FNTECH2_PROFILE_PAINTBALL2 },
    { "dpball",                  FNTECH2_PROFILE_PAINTBALL2 },
    { "kingpin",                 FNTECH2_PROFILE_KINGPIN },
    { "kp",                      FNTECH2_PROFILE_KINGPIN },
    { "kpin",                    FNTECH2_PROFILE_KINGPIN },
    { "kingpin-life-of-crime",   FNTECH2_PROFILE_KINGPIN },
    { "q1",                      FNTECH2_PROFILE_Q1 },
    { "quake",                   FNTECH2_PROFILE_Q1 },
    { "quake1",                  FNTECH2_PROFILE_Q1 },
    { "id1",                     FNTECH2_PROFILE_Q1 },
    { "q1re",                    FNTECH2_PROFILE_Q1RE },
    { "quake1re",                FNTECH2_PROFILE_Q1RE },
    { "q1-rerelease",            FNTECH2_PROFILE_Q1RE },
    { "quake-rerelease",         FNTECH2_PROFILE_Q1RE },
    { "sin",                     FNTECH2_PROFILE_SIN },
    { "sin1",                    FNTECH2_PROFILE_SIN },
    { "singold",                 FNTECH2_PROFILE_SIN },
    { "sin-gold",                FNTECH2_PROFILE_SIN },
    { "sin_gold",                FNTECH2_PROFILE_SIN },
    { "heretic2",                FNTECH2_PROFILE_HERETIC2 },
    { "htic2",                   FNTECH2_PROFILE_HERETIC2 },
    { "heretic-ii",              FNTECH2_PROFILE_HERETIC2 },
    { "heretic-2",               FNTECH2_PROFILE_HERETIC2 },
    { "hereticii",               FNTECH2_PROFILE_HERETIC2 },
    { "daikatana",               FNTECH2_PROFILE_DAIKATANA },
    { "dk",                      FNTECH2_PROFILE_DAIKATANA },
    { "dk1",                     FNTECH2_PROFILE_DAIKATANA },
    { "john-romeros-daikatana",  FNTECH2_PROFILE_DAIKATANA },
    { "anachronox",              FNTECH2_PROFILE_ANACHRONOX },
    { "anox",                    FNTECH2_PROFILE_ANACHRONOX },
    { "anoxdata",                FNTECH2_PROFILE_ANACHRONOX },
    { "ufoai",                   FNTECH2_PROFILE_UFOAI },
    { "ufo",                     FNTECH2_PROFILE_UFOAI },
    { "ufo-ai",                  FNTECH2_PROFILE_UFOAI },
    { "ufoalieninvasion",        FNTECH2_PROFILE_UFOAI },
    { "sof",                     FNTECH2_PROFILE_SOF },
    { "soldieroffortune",        FNTECH2_PROFILE_SOF },
    { "sof1",                    FNTECH2_PROFILE_SOF },
    { "sof-platinum",            FNTECH2_PROFILE_SOF },
    { "sof-gold",                FNTECH2_PROFILE_SOF },
    { "hexen2",                  FNTECH2_PROFILE_HEXEN2 },
    { "hx2",                     FNTECH2_PROFILE_HEXEN2 },
    { "h2",                      FNTECH2_PROFILE_HEXEN2 },
    { "hexen-2",                 FNTECH2_PROFILE_HEXEN2 },
    { "hexenii",                 FNTECH2_PROFILE_HEXEN2 },
    { "hexen-ii",                FNTECH2_PROFILE_HEXEN2 },
    { "kmq2",                    FNTECH2_PROFILE_KMQ2 },
    { "kmquake2",                FNTECH2_PROFILE_KMQ2 },
    { "lazarus",                 FNTECH2_PROFILE_KMQ2 },
    { "kmq2-lazarus",            FNTECH2_PROFILE_KMQ2 },
    { "qw",                      FNTECH2_PROFILE_QW },
    { "quakeworld",              FNTECH2_PROFILE_QW },
    { "qworld",                  FNTECH2_PROFILE_QW },
    { "qwcl",                    FNTECH2_PROFILE_QW },
    { "qwsv",                    FNTECH2_PROFILE_QW },
    { "hw",                      FNTECH2_PROFILE_HEXENWORLD },
    { "hexenworld",              FNTECH2_PROFILE_HEXENWORLD },
    { "h2w",                     FNTECH2_PROFILE_HEXENWORLD },
    { "hwcl",                    FNTECH2_PROFILE_HEXENWORLD },
    { "hwsv",                    FNTECH2_PROFILE_HEXENWORLD },
};

/*
 * Table 1: Per-profile default-value overrides and flag normalization rules.
 *
 * Rules are evaluated in order; every matching rule applies its flag deltas
 * and (when non-NULL) updates the resolved default string, allowing general
 * cross-renderer flag parity rules to compose cleanly with narrower profile
 * overrides.
 */
static const fntech2_cvar_policy_rule_t k_policy_rules[] = {
    /* --- Console & UI fonts / backgrounds --- */
    {
        "con_font", PBIT(HERETIC2), FNTECH2_CVAR_MODE_ANY,
        "misc/conchars", 0, 0,
        "Heretic II stores console font under pics/misc/conchars.m8"
    },
    {
        "con_font", PBIT(DAIKATANA), FNTECH2_CVAR_MODE_ANY,
        "dkchars", 0, 0,
        "Daikatana stores console font under pics/dkchars"
    },
    {
        "con_background", PBIT(HERETIC2), FNTECH2_CVAR_MODE_ANY,
        "misc/conback", 0, 0,
        "Heretic II stores console backdrop under pics/misc/conback.m8"
    },
    {
        "con_background", PBIT(DAIKATANA), FNTECH2_CVAR_MODE_ANY,
        "dkqcon", 0, 0,
        "Daikatana stores console backdrop under pics/dkqcon"
    },
    {
        "scr_font", PBIT(HERETIC2), FNTECH2_CVAR_MODE_ANY,
        "misc/conchars", 0, 0,
        "Heretic II HUD/screen charset path"
    },
    {
        "scr_font", PBIT(DAIKATANA), FNTECH2_CVAR_MODE_ANY,
        "dkchars", 0, 0,
        "Daikatana HUD/screen charset path"
    },

    /* --- Network ports (single source of truth matching k_default_ports) --- */
    {
        "net_port", PMASK_Q1_ONLY, FNTECH2_CVAR_MODE_ANY,
        "26000", 0, 0,
        "NetQuake retail default UDP port"
    },
    {
        "net_port", PBIT(HEXEN2), FNTECH2_CVAR_MODE_ANY,
        "26900", 0, 0,
        "Hexen II retail default UDP port"
    },
    {
        "net_port", PBIT(HEXENWORLD), FNTECH2_CVAR_MODE_ANY,
        "26950", 0, 0,
        "HexenWorld retail default UDP port"
    },
    {
        "net_port", PBIT(QW), FNTECH2_CVAR_MODE_ANY,
        "27500", 0, 0,
        "QuakeWorld retail default UDP port"
    },
    {
        "net_port", PBIT(KINGPIN), FNTECH2_CVAR_MODE_ANY,
        "31510", 0, 0,
        "Kingpin retail default UDP port"
    },
    {
        "net_port", PBIT(SIN), FNTECH2_CVAR_MODE_ANY,
        "22450", 0, 0,
        "SiN retail default UDP port"
    },
    {
        "net_port", PBIT(HERETIC2) | PBIT(SOF), FNTECH2_CVAR_MODE_ANY,
        "28910", 0, 0,
        "Raven Software (Heretic II / Soldier of Fortune) retail default UDP port"
    },
    {
        "net_port", PBIT(DAIKATANA), FNTECH2_CVAR_MODE_ANY,
        "27992", 0, 0,
        "Daikatana retail default UDP port"
    },
    {
        "port", PMASK_Q1_ONLY, FNTECH2_CVAR_MODE_ANY,
        "26000", 0, 0,
        "NetQuake runtime server port"
    },
    {
        "port", PBIT(HEXEN2), FNTECH2_CVAR_MODE_ANY,
        "26900", 0, 0,
        "Hexen II runtime server port"
    },
    {
        "port", PBIT(HEXENWORLD), FNTECH2_CVAR_MODE_ANY,
        "26950", 0, 0,
        "HexenWorld runtime server port"
    },
    {
        "port", PBIT(QW), FNTECH2_CVAR_MODE_ANY,
        "27500", 0, 0,
        "QuakeWorld runtime server port"
    },

    /* --- Server tickrate, game mode, capacity & physics --- */
    {
        "sv_fps", PMASK_ALL, FNTECH2_CVAR_MODE_ANY,
        "10", 0, 0,
        "Classic id Tech 2 / KMQuake2 / licensee server tickrate (10 Hz)"
    },
    {
        "sv_fps", PBIT(Q2RE), FNTECH2_CVAR_MODE_ANY,
        "40", 0, 0,
        "Quake II Rerelease server tickrate (40 Hz)"
    },
    {
        "sv_fps", PBIT(SOF), FNTECH2_CVAR_MODE_ANY,
        "20", 0, 0,
        "Soldier of Fortune server tickrate (20 Hz)"
    },
    {
        "deathmatch", PMASK_ALL & ~(PMASK_SP_ONLY | PMASK_Q1_NETQUAKE), FNTECH2_CVAR_MODE_DEDICATED_ONLY,
        "1", 0, 0,
        "Dedicated multiplayer servers default to deathmatch"
    },
    {
        "deathmatch", PMASK_QW_FAMILY, FNTECH2_CVAR_MODE_ANY,
        "1", 0, 0,
        "QuakeWorld and HexenWorld are multiplayer-only (retail deathmatch 1)"
    },
    {
        "deathmatch", PMASK_SP_ONLY, FNTECH2_CVAR_MODE_ANY,
        "0", 0, 0,
        "Single-player-only profiles never default to deathmatch"
    },
    {
        "deathmatch", PMASK_Q1_NETQUAKE, FNTECH2_CVAR_MODE_ANY,
        "0", 0, 0,
        "Retail NetQuake and Hexen II default deathmatch to 0 even on dedicated"
    },
    {
        "maxclients", PMASK_SP_ONLY, FNTECH2_CVAR_MODE_ANY,
        "1", 0, 0,
        "Single-player-only profiles default to 1 client slot"
    },
    {
        "maxclients", PBIT(DAIKATANA), FNTECH2_CVAR_MODE_ANY,
        "4", 0, 0,
        "Daikatana clean-room runtime default client slots"
    },
    {
        "maxclients", PBIT(HEXENWORLD), FNTECH2_CVAR_MODE_ANY,
        "16", 0, 0,
        "HexenWorld retail default maxclients"
    },
    {
        "hostname", PMASK_Q1_ONLY, FNTECH2_CVAR_MODE_ANY,
        "fnTech2 Quake", 0, 0,
        "Quake default server hostname"
    },
    {
        "hostname", PBIT(HEXEN2), FNTECH2_CVAR_MODE_ANY,
        "fnTech2 Hexen II", 0, 0,
        "Hexen II default server hostname"
    },
    {
        "hostname", PBIT(QW), FNTECH2_CVAR_MODE_ANY,
        "fnTech2 QuakeWorld", 0, 0,
        "QuakeWorld default server hostname"
    },
    {
        "hostname", PBIT(HEXENWORLD), FNTECH2_CVAR_MODE_ANY,
        "fnTech2 HexenWorld", 0, 0,
        "HexenWorld default server hostname"
    },
    {
        "allow_download", PMASK_QW_FAMILY, FNTECH2_CVAR_MODE_DEDICATED_ONLY,
        "1", 0, 0,
        "Retail qwsv/hwsv allow client downloads by default"
    },
    {
        "sv_friction", PMASK_Q1_NETQUAKE, FNTECH2_CVAR_MODE_ANY,
        "4", 0, 0,
        "NetQuake / Hexen II ground friction"
    },
    {
        "sv_friction", PMASK_QW_FAMILY, FNTECH2_CVAR_MODE_ANY,
        "6", 0, 0,
        "QuakeWorld / HexenWorld ground friction"
    },
    {
        "sv_aim", PMASK_Q1_NETQUAKE, FNTECH2_CVAR_MODE_ANY,
        "0.93", 0, 0,
        "NetQuake / Hexen II vertical auto-aim cone"
    },
    {
        "sv_aim", PMASK_QW_FAMILY, FNTECH2_CVAR_MODE_ANY,
        "2", 0, 0,
        "QuakeWorld / HexenWorld disables vertical auto-aim by default"
    },
    {
        "sv_airaccelerate", PMASK_QW_FAMILY, FNTECH2_CVAR_MODE_ANY,
        "0.7", 0, 0,
        "QuakeWorld / HexenWorld air acceleration"
    },
    {
        "timeout", PMASK_QW_FAMILY, FNTECH2_CVAR_MODE_ANY,
        "65", 0, 0,
        "QuakeWorld / HexenWorld retail client timeout (65 seconds)"
    },
    {
        "sv_protocol", PBIT(QW), FNTECH2_CVAR_MODE_ANY,
        "28", 0, 0,
        "QuakeWorld Protocol 28"
    },

    /* --- Player identity, userinfo & movement --- */
    {
        "name", PMASK_QW_FAMILY, FNTECH2_CVAR_MODE_ANY,
        "player", 0, 0,
        "Retail QuakeWorld / HexenWorld default player name"
    },
    {
        "skin", PBIT(KINGPIN), FNTECH2_CVAR_MODE_ANY,
        "male_thug/001 001 001", 0, 0,
        "Kingpin three-part actor skin default"
    },
    {
        "skin", PBIT(PAINTBALL2), FNTECH2_CVAR_MODE_ANY,
        "male/pb2b", 0, 0,
        "Paintball 2 default player skin"
    },
    {
        "skin", PBIT(QW), FNTECH2_CVAR_MODE_ANY,
        "base", 0, 0,
        "QuakeWorld retail .pcx skin default"
    },
    {
        "skin", PBIT(HEXENWORLD), FNTECH2_CVAR_MODE_ANY,
        "", 0, 0,
        "HexenWorld uses class models rather than Quake II skin paths"
    },
    {
        "skin", PMASK_Q1_NETQUAKE, FNTECH2_CVAR_MODE_ANY,
        "", 0, CVAR_USERINFO | CVAR_ARCHIVE,
        "NetQuake / Hexen II do not use Quake II skin userinfo or archive it"
    },
    {
        "rate", PMASK_QW_FAMILY, FNTECH2_CVAR_MODE_ANY,
        "10000", 0, 0,
        "QuakeWorld / HexenWorld default network rate"
    },
    {
        "hand", PMASK_Q1_RUNTIME, FNTECH2_CVAR_MODE_ANY,
        "2", 0, 0,
        "Q1 runtime centers viewmodels rather than using Q2 handedness offset"
    },
    {
        "fov", PBIT(GRAVITYBONE), FNTECH2_CVAR_MODE_ANY,
        "80", 0, 0,
        "Retail Gravity Bone kmq2config.cfg default FOV"
    },
    {
        "dogtag", PMASK_NON_Q2RE, FNTECH2_CVAR_MODE_ANY,
        NULL, 0, CVAR_USERINFO | CVAR_ARCHIVE,
        "Dogtags are Q2RE-only; omit from wire userinfo and config on other profiles"
    },
    {
        "cl_gunfov", PMASK_BLENDO, FNTECH2_CVAR_MODE_ANY,
        "0", 0, 0,
        "Blendo titles match viewmodel FOV to scene FOV (retail KMQuake2 behavior)"
    },
    {
        "r_gunfov", PMASK_BLENDO, FNTECH2_CVAR_MODE_ANY,
        "0", 0, 0,
        "Synced alias of cl_gunfov for Blendo titles"
    },
    {
        "cl_maxfps", PBIT(QW), FNTECH2_CVAR_MODE_ANY,
        "77", 0, 0,
        "QuakeWorld retail 77 Hz client packet/physics cadence"
    },
    {
        "cl_maxfps", PBIT(HEXENWORLD), FNTECH2_CVAR_MODE_ANY,
        "72", 0, 0,
        "HexenWorld retail 72 Hz client packet/physics cadence"
    },
    {
        "cl_forwardspeed", PBIT(TFOL), FNTECH2_CVAR_MODE_ANY,
        "150", 0, 0,
        "Thirty Flights of Loving retail walking speed"
    },
    {
        "cl_sidespeed", PBIT(TFOL), FNTECH2_CVAR_MODE_ANY,
        "150", 0, 0,
        "Thirty Flights of Loving retail strafe speed"
    },
    {
        "cl_sidespeed", PMASK_Q1_RUNTIME, FNTECH2_CVAR_MODE_ANY,
        "350", 0, 0,
        "WinQuake retail strafe speed (350)"
    },

    /* --- HUD, crosshair, menus & fonts --- */
    {
        "crosshair", PBIT(Q2RE), FNTECH2_CVAR_MODE_ANY,
        "3", 0, 0,
        "Quake II Rerelease default crosshair glyph (ch3)"
    },
    {
        "crosshair", PBIT(Q2_TEST) | PBIT(ANACHRONOX) | PBIT(UFOAI), FNTECH2_CVAR_MODE_ANY,
        "0", 0, 0,
        "Disable FPS crosshair by default on Q2Test, Anachronox RPG, and UFO:AI"
    },
    {
        "cl_menuBlur", PMASK_BLENDO, FNTECH2_CVAR_MODE_ANY,
        "0", 0, 0,
        "Blendo titles dim a crisp sharp view of the level under the pause menu"
    },
    {
        "cl_hudstyle", PBIT(PAINTBALL2) | PBIT(SIN), FNTECH2_CVAR_MODE_ANY,
        "1", 0, 0,
        "Paintball 2 and SiN enable their native HUD layout by default"
    },
    {
        "scr_centertime", PMASK_Q1_RUNTIME, FNTECH2_CVAR_MODE_ANY,
        "2", 0, 0,
        "WinQuake retail 2.0-second centerprint duration"
    },
    {
        "scr_usekfont", PBIT(Q1RE), FNTECH2_CVAR_MODE_ANY,
        "1", 0, 0,
        "Quake Rerelease enables KFont UI text rendering by default"
    },

    /* --- Filesystem --- */
    {
        "game", PMASK_Q1_RUNTIME, FNTECH2_CVAR_MODE_ANY,
        NULL, 0, CVAR_LATCH,
        "Q1 runtime supports live `game <mod>` switching without server latch"
    },

    /* --- Renderer defaults & OpenGL/Vulkan archive flag parity --- */
    {
        "gl_texturemode", PMASK_Q1_RUNTIME, FNTECH2_CVAR_MODE_ANY,
        "GL_NEAREST_MIPMAP_LINEAR", 0, 0,
        "Preserve crisp pixel-art WAD/BSP textures across Q1/QW/Hexen II/HW"
    },
    {
        "r_texture_filter", PMASK_Q1_RUNTIME, FNTECH2_CVAR_MODE_ANY,
        "GL_NEAREST_MIPMAP_LINEAR", 0, 0,
        "Synced alias of gl_texturemode for Q1/QW/Hexen II/HW"
    },
    {
        "gl_dotshading", PMASK_ALL, FNTECH2_CVAR_MODE_ANY,
        NULL, CVAR_ARCHIVE, 0,
        "Maintain archive parity between OpenGL and Vulkan backends"
    },
    {
        "gl_dotshading", PMASK_BLENDO, FNTECH2_CVAR_MODE_ANY,
        "1", CVAR_ARCHIVE, 0,
        "Blendo titles enable KMQuake2 directional dot-product model shading"
    },
    {
        "gl_modulate_world", PMASK_ALL, FNTECH2_CVAR_MODE_ANY,
        NULL, CVAR_ARCHIVE, 0,
        "Maintain archive parity between OpenGL and Vulkan backends"
    },
    {
        "r_fastsky", PMASK_ALL, FNTECH2_CVAR_MODE_ANY,
        NULL, CVAR_ARCHIVE, 0,
        "Maintain archive parity between OpenGL and Vulkan backends"
    },
    {
        "gl_damageblend_frac", PMASK_ALL, FNTECH2_CVAR_MODE_ANY,
        NULL, CVAR_ARCHIVE, 0,
        "Maintain archive parity between OpenGL and Vulkan backends"
    },

    /* --- Audio --- */
    {
        "s_dialogueDucking", PMASK_ALL, FNTECH2_CVAR_MODE_ANY,
        "0.0", 0, 0,
        "Disabled on titles without spoken dialogue bus"
    },
    {
        "s_dialogueDucking", PMASK_DIALOGUE_DUCKING, FNTECH2_CVAR_MODE_ANY,
        "0.35", 0, 0,
        "Enable subtle SFX/music ducking on dialogue-driven titles"
    },
};

/*
 * Table 2: Authoritative catalog of profile-scoped and pre-config engine cvars.
 * Entries with a non-zero early_register_mask matching the active profile are
 * registered by Cvar_RegisterProfileEarlyCvars() immediately before
 * FS_AddConfigFiles(true) so retail default.cfg files set engine-owned archived
 * cvars rather than untracked custom variables.
 */
static const fntech2_cvar_scope_spec_t k_scope_specs[] = {
    /* Pre-config early registrations (Q1 / Hexen II retail default.cfg) */
    {
        "viewsize", PMASK_ALL, PMASK_Q1_RUNTIME, "100", CVAR_ARCHIVE,
        "Retail id1/default.cfg & data1/default.cfg set viewsize before CL_Init"
    },
    {
        "gamma", PMASK_Q1_RUNTIME, PMASK_Q1_RUNTIME, "1", CVAR_ARCHIVE,
        "Retail id1/default.cfg & data1/default.cfg set gamma before CL_Init"
    },
    {
        "volume", PMASK_Q1_RUNTIME, PMASK_Q1_RUNTIME, "0.7", CVAR_ARCHIVE,
        "Retail id1/default.cfg & data1/default.cfg set volume before CL_Init"
    },
    {
        "sensitivity", PMASK_ALL, PMASK_Q1_RUNTIME, "3", CVAR_ARCHIVE,
        "Retail id1/default.cfg & data1/default.cfg set sensitivity before CL_Init"
    },
    {
        "cl_playerclass", PMASK_HEXEN2_FAMILY, PMASK_HEXEN2_FAMILY, "1", CVAR_ARCHIVE | CVAR_USERINFO,
        "Retail Hexen II / HexenWorld configs persist hero class before CL_Init"
    },
    {
        "bgmtype", PMASK_HEXEN2_FAMILY, PMASK_HEXEN2_FAMILY, "cd", CVAR_ARCHIVE,
        "Retail Hexen II / HexenWorld music transport preference (cd vs midi)"
    },

    /* Profile-scoped subsystem cvars (registered on demand by their owning subsystems) */
    {
        "r_blendo_bloom", PMASK_BLENDO, 0, "1", CVAR_ARCHIVE,
        "Blendo Games KMQuake2 SDR bloom effect toggle"
    },
    {
        "build", PBIT(PAINTBALL2), 0, "48", CVAR_USERINFO | CVAR_SERVERINFO | CVAR_ROM,
        "Paintball 2 protocol build handshake identifier"
    },
    {
        "basegame", PMASK_KMQ2_FAMILY, 0, "", CVAR_LATCH | CVAR_NOARCHIVE,
        "KMQuake2 primary fallback base game layer"
    },
    {
        "basegame2", PMASK_KMQ2_FAMILY, 0, "", CVAR_LATCH | CVAR_NOARCHIVE,
        "KMQuake2 secondary fallback base game layer"
    },
    {
        "basegame3", PMASK_KMQ2_FAMILY, 0, "", CVAR_LATCH | CVAR_NOARCHIVE,
        "KMQuake2 tertiary fallback base game layer"
    },
    {
        "cl_ogg_music", PMASK_KMQ2_FAMILY, 0, "1", 0,
        "KMQuake2 legacy music enable bridge"
    },
    {
        "cl_ogg_volume", PMASK_KMQ2_FAMILY, 0, "1.00", 0,
        "KMQuake2 legacy music volume bridge"
    },
    {
        "s_musicvolume", PBIT(SOF), 0, "1.00", CVAR_ARCHIVE,
        "Soldier of Fortune legacy music volume bridge"
    },
    {
        "s_musicenabled", PBIT(SOF), 0, "1", CVAR_ARCHIVE,
        "Soldier of Fortune legacy music enable bridge"
    },
    {
        "cl_camera_dampfactor", PBIT(HERETIC2), 0, "0.2", CVAR_ARCHIVE,
        "Heretic II third-person camera damping factor"
    },
    {
        "cl_camera_viewmax", PBIT(HERETIC2), 0, "96", CVAR_ARCHIVE,
        "Heretic II third-person camera max chase distance"
    },
    {
        "cl_camera_viewheight", PBIT(HERETIC2), 0, "20", CVAR_ARCHIVE,
        "Heretic II third-person camera vertical offset"
    },
    {
        "cl_camera_fpmode", PBIT(HERETIC2), 0, "0", CVAR_ARCHIVE,
        "Heretic II optional first-person camera toggle"
    },
    {
        "cl_camera_fpoffset", PBIT(HERETIC2), 0, "-8", CVAR_ARCHIVE,
        "Heretic II first-person camera forward offset"
    },
    {
        "cl_camera_freeze", PBIT(HERETIC2), 0, "0", 0,
        "Heretic II debug camera freeze toggle"
    },
    {
        "cl_playertrans", PBIT(HERETIC2), 0, "1.0", CVAR_ARCHIVE,
        "Heretic II third-person player translucency"
    },
    {
        "s_q1_remastered_audio", PBIT(Q1RE), 0, "1", CVAR_ARCHIVE,
        "Quake Rerelease toggle between remastered and classic 11 kHz WAV audio"
    },
    {
        "q1_hipnotic", PMASK_Q1_ONLY, 0, "0", 0,
        "Quake Scourge of Armagon mission-pack flag"
    },
    {
        "q1_rogue", PMASK_Q1_ONLY, 0, "0", 0,
        "Quake Dissolution of Eternity mission-pack flag"
    },
    {
        "r_q1_md5", PMASK_Q1_RUNTIME, 0, "1", CVAR_ARCHIVE,
        "Q1 runtime remastered MD5 model override toggle"
    },
    {
        "scr_usekfont", PMASK_Q1_RUNTIME, 0, "0", CVAR_ARCHIVE,
        "Q1 runtime KFont UI rendering toggle (default 1 on q1re)"
    },
    {
        "dogtag", PBIT(Q2RE), 0, "default", CVAR_USERINFO | CVAR_ARCHIVE,
        "Quake II Rerelease player dogtag userinfo"
    },
};

/*
 * Table 3: Post-default.cfg sanitization rules.
 * Executed strictly AFTER retail default.cfg and strictly BEFORE user
 * fntech2_<profile>.cfg so legacy year-2000 retail defaults never clobber
 * modern windowed/gamma defaults AND never overwrite saved user preferences.
 */
static const fntech2_cvar_sanitize_rule_t k_sanitize_rules[] = {
    {
        "vid_gamma", PBIT(SOF), FNTECH2_SANITIZE_FLOAT_LE, 0.05f, "1.0",
        "Retail SoF default_video.cfg sets vid_gamma 0.0 (legacy 2000 ramp)"
    },
    {
        "vid_fullscreen", PBIT(SOF), FNTECH2_SANITIZE_INT_NE, 0.0f, "0",
        "Retail SoF default_video.cfg sets vid_fullscreen 1 before user config"
    },
};

static bool cvar_policy_strieq(const char *a, const char *b)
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

static bool cvar_policy_mode_matches(fntech2_cvar_exec_mode_t mode, bool dedicated)
{
    switch (mode) {
    case FNTECH2_CVAR_MODE_CLIENT_ONLY:    return !dedicated;
    case FNTECH2_CVAR_MODE_DEDICATED_ONLY: return dedicated;
    case FNTECH2_CVAR_MODE_ANY:
    default:                               return true;
    }
}

fntech2_cvar_resolved_t Com_GameCvar_Resolve(fntech2_profile_id_t profile_id,
                                             bool dedicated,
                                             const char *name,
                                             const char *fallback_default,
                                             int fallback_flags)
{
    fntech2_cvar_resolved_t out;
    out.default_value = fallback_default;
    out.flags = fallback_flags;
    out.flags_add = 0;
    out.flags_remove = 0;
    out.matched = false;

    if (!name || !name[0] ||
        profile_id <= FNTECH2_PROFILE_INVALID ||
        profile_id >= FNTECH2_PROFILE_COUNT) {
        return out;
    }

    const fntech2_profile_mask_t bit = FNTECH2_PROFILE_BIT(profile_id);
    const char first = name[0];

    for (size_t i = 0; i < q_countof(k_policy_rules); i++) {
        const fntech2_cvar_policy_rule_t *r = &k_policy_rules[i];
        if (r->name[0] != first || strcmp(r->name, name) != 0)
            continue;
        if ((r->profile_mask & bit) == 0)
            continue;
        if (!cvar_policy_mode_matches(r->exec_mode, dedicated))
            continue;

        out.matched = true;
        if (r->default_value != NULL)
            out.default_value = r->default_value;
        if (r->flags_add) {
            out.flags |= r->flags_add;
            out.flags_add |= r->flags_add;
            out.flags_remove &= ~r->flags_add;
        }
        if (r->flags_remove) {
            out.flags &= ~r->flags_remove;
            out.flags_remove |= r->flags_remove;
            out.flags_add &= ~r->flags_remove;
        }
    }

    if (out.matched && (out.flags & CVAR_NOARCHIVEMASK))
        out.flags &= ~CVAR_ARCHIVE;

    return out;
}

const char *Com_GameCvar_DefaultForProfile(fntech2_profile_id_t profile_id,
                                           bool dedicated,
                                           const char *name,
                                           const char *fallback_default)
{
    fntech2_cvar_resolved_t r = Com_GameCvar_Resolve(
        profile_id, dedicated, name, fallback_default, 0);
    return r.default_value;
}

fntech2_profile_id_t Com_GameCvar_ProfileIdForKey(const char *key)
{
    if (!key || !key[0])
        return FNTECH2_PROFILE_INVALID;

    for (size_t i = 0; i < q_countof(k_profile_keys); i++) {
        if (cvar_policy_strieq(k_profile_keys[i].key, key))
            return k_profile_keys[i].id;
    }
    return FNTECH2_PROFILE_INVALID;
}

int Com_GameCvar_DefaultPort(fntech2_profile_id_t profile_id)
{
    if (profile_id < 0 || profile_id >= FNTECH2_PROFILE_COUNT)
        return k_default_ports[FNTECH2_PROFILE_INVALID];
    return k_default_ports[profile_id];
}

bool Com_GameCvar_IsAllowedForProfile(fntech2_profile_id_t profile_id,
                                      const char *name)
{
    if (!name || !name[0])
        return false;

    const char first = name[0];
    for (size_t i = 0; i < q_countof(k_scope_specs); i++) {
        const fntech2_cvar_scope_spec_t *s = &k_scope_specs[i];
        if (s->name[0] != first || strcmp(s->name, name) != 0)
            continue;
        if (profile_id <= FNTECH2_PROFILE_INVALID || profile_id >= FNTECH2_PROFILE_COUNT)
            return false;
        return (s->profile_mask & FNTECH2_PROFILE_BIT(profile_id)) != 0;
    }

    /* Cvars not listed in k_scope_specs are engine-shared across all profiles. */
    return true;
}

bool Com_GameCvar_ShouldSanitize(const fntech2_cvar_sanitize_rule_t *rule,
                                 float float_val,
                                 int int_val)
{
    if (!rule)
        return false;
    switch (rule->op) {
    case FNTECH2_SANITIZE_FLOAT_LE:
        return float_val <= rule->threshold;
    case FNTECH2_SANITIZE_INT_NE:
        return int_val != (int)rule->threshold;
    case FNTECH2_SANITIZE_ALWAYS:
        return true;
    default:
        return false;
    }
}

size_t Com_GameCvar_PolicyRuleCount(void)
{
    return q_countof(k_policy_rules);
}

const fntech2_cvar_policy_rule_t *Com_GameCvar_PolicyRuleAt(size_t index)
{
    if (index >= q_countof(k_policy_rules))
        return NULL;
    return &k_policy_rules[index];
}

size_t Com_GameCvar_ScopeSpecCount(void)
{
    return q_countof(k_scope_specs);
}

const fntech2_cvar_scope_spec_t *Com_GameCvar_ScopeSpecAt(size_t index)
{
    if (index >= q_countof(k_scope_specs))
        return NULL;
    return &k_scope_specs[index];
}

size_t Com_GameCvar_SanitizeRuleCount(void)
{
    return q_countof(k_sanitize_rules);
}

const fntech2_cvar_sanitize_rule_t *Com_GameCvar_SanitizeRuleAt(size_t index)
{
    if (index >= q_countof(k_sanitize_rules))
        return NULL;
    return &k_sanitize_rules[index];
}
