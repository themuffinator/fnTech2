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

#pragma once

#include "shared/shared.h"
#include "shared/game.h"

#ifdef __cplusplus
extern "C" {
#endif

/* =========================================================================
 * Anachronox Clean-Room Built-In Runtime <-> Client HUD Contract
 * ========================================================================= */

typedef enum {
    ANOX_CHAR_BOOTS = 0,
    ANOX_CHAR_PAL,
    ANOX_CHAR_STILETTO,
    ANOX_CHAR_GRUMPOS,
    ANOX_CHAR_RHO,
    ANOX_CHAR_DEMOCRATUS,
    ANOX_CHAR_PACO,
    ANOX_CHAR_COUNT
} anox_char_id_t;

typedef enum {
    ANOX_INTERACT_NONE = 0,
    ANOX_INTERACT_TALK,
    ANOX_INTERACT_OPEN,
    ANOX_INTERACT_PICKUP,
    ANOX_INTERACT_BATTLE
} anox_interact_kind_t;

/* player_state_t::stats[] layout (32 slots, fits classic + extended Q2PRO) */
enum {
    ANOX_STAT_LEADER_ID       = 0,
    ANOX_STAT_PARTY_COUNT     = 1,
    ANOX_STAT_P0_ID           = 2,
    ANOX_STAT_P0_HP           = 3,
    ANOX_STAT_P0_MAXHP        = 4,
    ANOX_STAT_P0_NRG          = 5,
    ANOX_STAT_P0_MAXNRG       = 6,
    ANOX_STAT_P0_LVL          = 7,
    ANOX_STAT_P1_ID           = 8,
    ANOX_STAT_P1_HP           = 9,
    ANOX_STAT_P1_MAXHP        = 10,
    ANOX_STAT_P1_NRG          = 11,
    ANOX_STAT_P1_MAXNRG       = 12,
    ANOX_STAT_P1_LVL          = 13,
    ANOX_STAT_P2_ID           = 14,
    ANOX_STAT_P2_HP           = 15,
    ANOX_STAT_P2_MAXHP        = 16,
    ANOX_STAT_P2_NRG          = 17,
    ANOX_STAT_P2_MAXNRG       = 18,
    ANOX_STAT_P2_LVL          = 19,
    ANOX_STAT_MONEY           = 20,
    ANOX_STAT_XP              = 21,
    ANOX_STAT_MYSTECH         = 22,
    ANOX_STAT_IN_COMBAT       = 23,
    ANOX_STAT_ENEMY_HP        = 24,
    ANOX_STAT_ENEMY_MAXHP     = 25,
    ANOX_STAT_DIALOGUE_ACTIVE = 26,
    ANOX_STAT_FATSTAT_OPEN    = 27,
    ANOX_STAT_POTIONS         = 28,
    ANOX_STAT_SHIELD          = 29,
    ANOX_STAT_CAMERA_MODE     = 30,
    ANOX_STAT_INTERACT_KIND   = 31
};

/* Offsets added to CS_GENERAL_EX (server) / csr->general (client) */
enum {
    ANOX_CS_LOCATION    = 0,
    ANOX_CS_PROMPT      = 1,
    ANOX_CS_DLG_SPEAKER = 2,
    ANOX_CS_DLG_LINE1   = 3,
    ANOX_CS_DLG_LINE2   = 4,
    ANOX_CS_ENEMY_NAME  = 5,
    ANOX_CS_FOG         = 6,
    ANOX_CS_OBJECTIVE   = 7
};

/* Server-side built-in game API entry point (architecture-independent). */
const game_export_t *Anox_GetGameAPI(const game_import_t *import);

/* Engine-internal TE_SPLASH magic color for Anachronox cyberpunk MysTech & RPG FX (zero gore) */
#define ANOX_TE_SPLASH_MAGIC    0xFD
#define ANOX_TE_SPLASH_HEAL     1
#define ANOX_TE_SPLASH_FIREBOLT 2
#define ANOX_TE_SPLASH_CRYO     3
#define ANOX_TE_SPLASH_ION      4
#define ANOX_TE_SPLASH_CHIME    5

#if USE_CLIENT
/* Client-side native Anachronox HUD & configstring hooks. */
void Anox_TouchHudPics(void);
void Anox_DrawHud(vrect_t hud_vrect, const player_state_t *ps, const cs_remap_t *csr,
                  const char *(*get_cs)(int));
void Anox_HandleConfigString(int index, const char *val);
#endif

#ifdef __cplusplus
}
#endif
