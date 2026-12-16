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

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum fntech2_ui_theme_family_e {
    FNTECH2_UI_FAMILY_ENGINE = 0,       /* Neutral fnTech2 default */
    FNTECH2_UI_FAMILY_INDUSTRIAL,       /* q2, q2-demo, q2-test, q2re, kmq2 */
    FNTECH2_UI_FAMILY_GOTHIC,           /* q1, q1re, hexen2, hw, heretic2 */
    FNTECH2_UI_FAMILY_NOIR_CYBER,       /* sin, kingpin, daikatana, anachronox */
    FNTECH2_UI_FAMILY_TACTICAL,         /* sof, dday, aqtion, ufoai */
    FNTECH2_UI_FAMILY_ARCADE_INDIE,     /* qw, paintball2, gravitybone, tfol */
    FNTECH2_UI_FAMILY_COUNT
} fntech2_ui_theme_family_t;

typedef struct fntech2_theme_palette_s {
    fntech2_profile_id_t        id;
    const char                  *key;       /* "engine" for INVALID, else canonical profile key */
    fntech2_ui_theme_family_t   family;
    float                       bg_top[4];
    float                       bg_bot[4];
    float                       accent[4];
    float                       accent2[4];
    float                       rim[4];
} fntech2_theme_palette_t;

/* Look up the curated palette for a profile ID (FNTECH2_PROFILE_INVALID returns the neutral engine palette). */
const fntech2_theme_palette_t *Com_GameTheme_PaletteById(fntech2_profile_id_t id);

/* Look up the curated palette by profile key or common alias ("engine" returns the neutral engine palette). */
const fntech2_theme_palette_t *Com_GameTheme_PaletteByKey(const char *key);

/* Return canonical lowercase family key ("industrial", "gothic", "noir_cyber", "tactical", "arcade_indie", "engine"). */
const char *Com_GameTheme_FamilyKey(fntech2_ui_theme_family_t family);

/* Parse a family key (case-insensitive); returns false if unrecognized. */
bool Com_GameTheme_FindFamilyByKey(const char *key, fntech2_ui_theme_family_t *out_family);

/* Total palette entries (FNTECH2_PROFILE_COUNT: index 0 = engine + 22 profiles). */
size_t Com_GameTheme_PaletteCount(void);

#ifdef __cplusplus
}
#endif
