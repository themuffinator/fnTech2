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

#include "common/game_profile.h"
#include "common/game_theme_palette.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Capability flags driving retained-UI navigation, screens, settings filtering,
 * and game-specific widgets with zero per-profile branching in RML documents.
 */
typedef uint64_t fntech2_ui_caps_t;

enum {
    FNTECH2_UICAP_NONE               = 0ULL,
    FNTECH2_UICAP_CAMPAIGNS          = 1ULL << 0,  /* Single-player campaign / episodes / hubs */
    FNTECH2_UICAP_SKIRMISH_PRIMARY   = 1ULL << 1,  /* MP-first arena/skirmish flow */
    FNTECH2_UICAP_MULTIPLAYER        = 1ULL << 2,  /* Server browser & hosting */
    FNTECH2_UICAP_BOTS               = 1ULL << 3,  /* Recast/Detour bots supported */
    FNTECH2_UICAP_SAVES              = 1ULL << 4,  /* Save / Load screen */
    FNTECH2_UICAP_QUICKSAVE          = 1ULL << 5,  /* Quicksave / Quickload buttons */
    FNTECH2_UICAP_MODS               = 1ULL << 6,  /* Mods & Content switcher */
    FNTECH2_UICAP_DEMOS              = 1ULL << 7,  /* Demos & Replays browser */
    FNTECH2_UICAP_PLAYER_SETUP       = 1ULL << 8,  /* Player Setup screen */
    FNTECH2_UICAP_PLAYER_MODEL_3D    = 1ULL << 9,  /* Q2-style 3D model/skin preview */
    FNTECH2_UICAP_PLAYER_COLORS_Q1   = 1ULL << 10, /* Q1/QW shirt & pants palette colors */
    FNTECH2_UICAP_PLAYER_CLASS_H2    = 1ULL << 11, /* Hexen II / HexenWorld hero class + portraits */
    FNTECH2_UICAP_PLAYER_HAND        = 1ULL << 12, /* Viewmodel handedness (hand cvar) */
    FNTECH2_UICAP_PLAYER_RAILCOLOR   = 1ULL << 13, /* Railgun beam color (cl_railcore_color) */
    FNTECH2_UICAP_Q1_FAMILY          = 1ULL << 14, /* Quake / Hexen II lineage */
    FNTECH2_UICAP_Q2_FAMILY          = 1ULL << 15, /* Quake II lineage */
    FNTECH2_UICAP_OWN_FULLSCREEN_UI  = 1ULL << 16, /* Native game UI owns menus (UFO:AI) */
    FNTECH2_UICAP_DIALOGUE_DUCKING   = 1ULL << 17, /* Spoken dialogue ducking setting */
    FNTECH2_UICAP_THIRD_PERSON       = 1ULL << 18, /* Third-person camera game (Heretic II) */
    FNTECH2_UICAP_MD5_OVERRIDES      = 1ULL << 19, /* Remaster toggleable MD5 models (q1re, q2re) */
    FNTECH2_UICAP_WEAPON_WHEEL       = 1ULL << 20, /* Modern weapon wheel (q2re) */
    FNTECH2_UICAP_PICKUP_TINT        = 1ULL << 21, /* World pickup coloring / simple item icons */
    FNTECH2_UICAP_VWEP_SHADING       = 1ULL << 22, /* Third-person carried weapon tinting */
    FNTECH2_UICAP_CLASSIC_Q2_DLIGHTS = 1ULL << 23, /* Classic Q2 dynamic light shadowmaps */
    FNTECH2_UICAP_H2_CLASS_SKILLS    = 1ULL << 24, /* Class-dependent Hexen II difficulty names */
    FNTECH2_UICAP_H2_SIXTH_CLASS     = 1ULL << 25, /* HexenWorld 6th class (Dwarf) */
    FNTECH2_UICAP_ONLINE_SERVICES    = 1ULL << 26, /* Optional rerelease online services (q1re, q2re) */
    FNTECH2_UICAP_CAREER             = 1ULL << 27, /* Blendo Career menu and item controls */
};

typedef enum fntech2_ui_hud_schema_e {
    FNTECH2_HUD_SCHEMA_FPS_STANDARD = 0, /* HEALTH, ARMOR, AMMO */
    FNTECH2_HUD_SCHEMA_HEXEN2,           /* HEALTH, ARMOR, BLUE MANA, GREEN MANA, ARTIFACT */
    FNTECH2_HUD_SCHEMA_HERETIC2,         /* HEALTH, OFF. MANA, DEF. MANA */
    FNTECH2_HUD_SCHEMA_KINGPIN,          /* HEALTH, ARMOR, AMMO, CASH */
    FNTECH2_HUD_SCHEMA_ANACHRONOX,       /* HEALTH, NRG, PARTY */
    FNTECH2_HUD_SCHEMA_MINIMAL_SP,       /* HEALTH (minimal / narrative SP) */
} fntech2_ui_hud_schema_t;

#define FNTECH2_UI_MAX_SKILLS     4
#define FNTECH2_UI_MAX_GAMETYPES  4
#define FNTECH2_UI_MAX_HUD_SLOTS  5

typedef struct fntech2_game_ui_spec_s {
    fntech2_profile_id_t        id;
    const char                  *key;
    fntech2_ui_theme_family_t   family;
    fntech2_ui_caps_t           caps;
    fntech2_ui_hud_schema_t     hud_schema;

    const char                  *brand_subtitle;
    const char                  *quick_start_cmd;
    const char                  *default_mp_map;
    int                         default_port;
    bool                        prefer_latest_save_on_continue;

    int                         skill_count;
    const char                  *skill_labels[FNTECH2_UI_MAX_SKILLS];

    int                         gametype_count;
    const char                  *gametype_keys[FNTECH2_UI_MAX_GAMETYPES];
    const char                  *gametype_labels[FNTECH2_UI_MAX_GAMETYPES];

    const char                  *demo_exts;         /* Semicolon-delimited, e.g. ".dm2;.mvd2" */
    const char                  *menu_sound_open;
    const char                  *menu_sound_move;
    const char                  *menu_sound_select;
    const char                  *menu_sound_back;

    const char                  *play_cta_label;
    const char                  *campaigns_title;
    const char                  *mods_empty_hint;
    const char                  *demos_empty_hint;

    int                         hud_slot_count;
    const char                  *hud_slot_labels[FNTECH2_UI_MAX_HUD_SLOTS];
} fntech2_game_ui_spec_t;

/* Look up the authoritative UI spec by profile ID or profile key/alias. */
const fntech2_game_ui_spec_t *Com_GameUI_SpecById(fntech2_profile_id_t id);
const fntech2_game_ui_spec_t *Com_GameUI_SpecByKey(const char *key);

/* Resolve a skill label, honoring Hexen II's class-dependent difficulty names. */
const char *Com_GameUI_SkillLabel(const fntech2_game_ui_spec_t *spec, int player_class, int skill);

/* Resolve Hexen II / HexenWorld class name (1..6) and portrait path ("gfx/menu/netpN.lmp"). */
const char *Com_GameUI_HexenClassName(int class_id);

/* Return total number of spec rows (FNTECH2_PROFILE_COUNT). */
size_t Com_GameUI_SpecCount(void);

#ifdef __cplusplus
}
#endif
