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

#include "common/game_theme_palette.h"

#include <ctype.h>
#include <string.h>

static bool theme_strieq(const char *a, const char *b)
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

/*
 * Single source of truth for per-game visual identity palettes across
 * window/taskbar emblems (game_icon.cpp), OS console styling, launcher cards,
 * and the retained RmlUi theme token synthesizer.
 *
 * Indexed 1:1 by fntech2_profile_id_t (index 0 = neutral fnTech2 engine).
 */
static const fntech2_theme_palette_t k_palettes[FNTECH2_PROFILE_COUNT] = {
    [FNTECH2_PROFILE_INVALID] = {
        FNTECH2_PROFILE_INVALID, "engine", FNTECH2_UI_FAMILY_ENGINE,
        { 0.14f, 0.16f, 0.21f, 1.0f },
        { 0.08f, 0.09f, 0.13f, 1.0f },
        { 0.94f, 0.56f, 0.13f, 1.0f },
        { 1.00f, 0.78f, 0.36f, 1.0f },
        { 0.94f, 0.56f, 0.13f, 0.45f },
    },
    [FNTECH2_PROFILE_Q2] = {
        FNTECH2_PROFILE_Q2, "q2", FNTECH2_UI_FAMILY_INDUSTRIAL,
        { 0.24f, 0.16f, 0.09f, 1.0f },
        { 0.10f, 0.07f, 0.05f, 1.0f },
        { 0.93f, 0.58f, 0.16f, 1.0f },
        { 0.98f, 0.79f, 0.40f, 1.0f },
        { 0.93f, 0.58f, 0.16f, 0.50f },
    },
    [FNTECH2_PROFILE_Q2_DEMO] = {
        FNTECH2_PROFILE_Q2_DEMO, "q2-demo", FNTECH2_UI_FAMILY_INDUSTRIAL,
        { 0.20f, 0.17f, 0.12f, 1.0f },
        { 0.09f, 0.08f, 0.06f, 1.0f },
        { 0.85f, 0.65f, 0.28f, 1.0f },
        { 0.95f, 0.83f, 0.52f, 1.0f },
        { 0.85f, 0.65f, 0.28f, 0.45f },
    },
    [FNTECH2_PROFILE_Q2_TEST] = {
        FNTECH2_PROFILE_Q2_TEST, "q2-test", FNTECH2_UI_FAMILY_INDUSTRIAL,
        { 0.14f, 0.19f, 0.16f, 1.0f },
        { 0.07f, 0.10f, 0.09f, 1.0f },
        { 0.46f, 0.84f, 0.56f, 1.0f },
        { 0.76f, 0.95f, 0.80f, 1.0f },
        { 0.46f, 0.84f, 0.56f, 0.45f },
    },
    [FNTECH2_PROFILE_Q2RE] = {
        FNTECH2_PROFILE_Q2RE, "q2re", FNTECH2_UI_FAMILY_INDUSTRIAL,
        { 0.12f, 0.17f, 0.24f, 1.0f },
        { 0.06f, 0.08f, 0.12f, 1.0f },
        { 0.96f, 0.66f, 0.18f, 1.0f },
        { 0.36f, 0.78f, 0.98f, 1.0f },
        { 0.36f, 0.78f, 0.98f, 0.55f },
    },
    [FNTECH2_PROFILE_GRAVITYBONE] = {
        FNTECH2_PROFILE_GRAVITYBONE, "gravitybone", FNTECH2_UI_FAMILY_ARCADE_INDIE,
        { 0.06f, 0.055f, 0.045f, 1.0f },
        { 0.00f, 0.00f, 0.00f, 1.0f },
        { 0.84f, 0.65f, 0.28f, 1.0f },
        { 0.95f, 0.87f, 0.69f, 1.0f },
        { 0.84f, 0.65f, 0.28f, 0.55f },
    },
    [FNTECH2_PROFILE_TFOL] = {
        FNTECH2_PROFILE_TFOL, "tfol", FNTECH2_UI_FAMILY_ARCADE_INDIE,
        { 0.10f, 0.09f, 0.02f, 1.0f },
        { 0.00f, 0.00f, 0.00f, 1.0f },
        { 1.00f, 0.56f, 0.08f, 1.0f },
        { 1.00f, 0.87f, 0.64f, 1.0f },
        { 1.00f, 0.56f, 0.08f, 0.55f },
    },
    [FNTECH2_PROFILE_AQTION] = {
        FNTECH2_PROFILE_AQTION, "aqtion", FNTECH2_UI_FAMILY_TACTICAL,
        { 0.16f, 0.14f, 0.16f, 1.0f },
        { 0.06f, 0.06f, 0.08f, 1.0f },
        { 0.90f, 0.20f, 0.18f, 1.0f },
        { 0.86f, 0.90f, 0.94f, 1.0f },
        { 0.90f, 0.20f, 0.18f, 0.58f },
    },
    [FNTECH2_PROFILE_DDAY] = {
        FNTECH2_PROFILE_DDAY, "dday", FNTECH2_UI_FAMILY_TACTICAL,
        { 0.18f, 0.22f, 0.13f, 1.0f },
        { 0.08f, 0.10f, 0.06f, 1.0f },
        { 0.84f, 0.70f, 0.34f, 1.0f },
        { 0.93f, 0.91f, 0.82f, 1.0f },
        { 0.84f, 0.70f, 0.34f, 0.55f },
    },
    [FNTECH2_PROFILE_PAINTBALL2] = {
        FNTECH2_PROFILE_PAINTBALL2, "paintball2", FNTECH2_UI_FAMILY_ARCADE_INDIE,
        { 0.10f, 0.16f, 0.26f, 1.0f },
        { 0.05f, 0.07f, 0.13f, 1.0f },
        { 0.18f, 0.82f, 0.98f, 1.0f },
        { 0.98f, 0.78f, 0.16f, 1.0f },
        { 0.18f, 0.82f, 0.98f, 0.58f },
    },
    [FNTECH2_PROFILE_KINGPIN] = {
        FNTECH2_PROFILE_KINGPIN, "kingpin", FNTECH2_UI_FAMILY_NOIR_CYBER,
        { 0.22f, 0.08f, 0.09f, 1.0f },
        { 0.07f, 0.04f, 0.05f, 1.0f },
        { 0.92f, 0.20f, 0.18f, 1.0f },
        { 0.96f, 0.76f, 0.28f, 1.0f },
        { 0.96f, 0.76f, 0.28f, 0.62f },
    },
    [FNTECH2_PROFILE_Q1] = {
        FNTECH2_PROFILE_Q1, "q1", FNTECH2_UI_FAMILY_GOTHIC,
        { 0.26f, 0.16f, 0.10f, 1.0f },
        { 0.09f, 0.05f, 0.03f, 1.0f },
        { 0.82f, 0.54f, 0.24f, 1.0f },
        { 0.95f, 0.77f, 0.46f, 1.0f },
        { 0.82f, 0.52f, 0.24f, 0.56f },
    },
    [FNTECH2_PROFILE_Q1RE] = {
        FNTECH2_PROFILE_Q1RE, "q1re", FNTECH2_UI_FAMILY_GOTHIC,
        { 0.16f, 0.18f, 0.24f, 1.0f },
        { 0.07f, 0.08f, 0.11f, 1.0f },
        { 0.86f, 0.55f, 0.22f, 1.0f },
        { 0.96f, 0.82f, 0.48f, 1.0f },
        { 0.52f, 0.78f, 0.96f, 0.58f },
    },
    [FNTECH2_PROFILE_SIN] = {
        FNTECH2_PROFILE_SIN, "sin", FNTECH2_UI_FAMILY_NOIR_CYBER,
        { 0.24f, 0.08f, 0.08f, 1.0f },
        { 0.09f, 0.04f, 0.06f, 1.0f },
        { 0.95f, 0.22f, 0.18f, 1.0f },
        { 0.98f, 0.78f, 0.26f, 1.0f },
        { 0.95f, 0.22f, 0.18f, 0.58f },
    },
    [FNTECH2_PROFILE_HERETIC2] = {
        FNTECH2_PROFILE_HERETIC2, "heretic2", FNTECH2_UI_FAMILY_GOTHIC,
        { 0.09f, 0.20f, 0.15f, 1.0f },
        { 0.04f, 0.08f, 0.07f, 1.0f },
        { 0.24f, 0.86f, 0.48f, 1.0f },
        { 0.92f, 0.76f, 0.34f, 1.0f },
        { 0.92f, 0.76f, 0.34f, 0.58f },
    },
    [FNTECH2_PROFILE_DAIKATANA] = {
        FNTECH2_PROFILE_DAIKATANA, "daikatana", FNTECH2_UI_FAMILY_NOIR_CYBER,
        { 0.07f, 0.19f, 0.14f, 1.0f },
        { 0.03f, 0.07f, 0.06f, 1.0f },
        { 0.22f, 0.88f, 0.46f, 1.0f },
        { 0.95f, 0.82f, 0.34f, 1.0f },
        { 0.22f, 0.88f, 0.46f, 0.58f },
    },
    [FNTECH2_PROFILE_ANACHRONOX] = {
        FNTECH2_PROFILE_ANACHRONOX, "anachronox", FNTECH2_UI_FAMILY_NOIR_CYBER,
        { 0.08f, 0.13f, 0.24f, 1.0f },
        { 0.04f, 0.05f, 0.12f, 1.0f },
        { 0.16f, 0.84f, 0.92f, 1.0f },
        { 0.98f, 0.72f, 0.22f, 1.0f },
        { 0.16f, 0.84f, 0.92f, 0.60f },
    },
    [FNTECH2_PROFILE_UFOAI] = {
        FNTECH2_PROFILE_UFOAI, "ufoai", FNTECH2_UI_FAMILY_TACTICAL,
        { 0.06f, 0.16f, 0.19f, 1.0f },
        { 0.03f, 0.07f, 0.10f, 1.0f },
        { 0.22f, 0.90f, 0.54f, 1.0f },
        { 0.68f, 0.96f, 0.88f, 1.0f },
        { 0.22f, 0.90f, 0.54f, 0.58f },
    },
    [FNTECH2_PROFILE_SOF] = {
        FNTECH2_PROFILE_SOF, "sof", FNTECH2_UI_FAMILY_TACTICAL,
        { 0.17f, 0.19f, 0.15f, 1.0f },
        { 0.07f, 0.08f, 0.07f, 1.0f },
        { 0.86f, 0.22f, 0.16f, 1.0f },
        { 0.86f, 0.76f, 0.44f, 1.0f },
        { 0.86f, 0.22f, 0.16f, 0.58f },
    },
    [FNTECH2_PROFILE_HEXEN2] = {
        FNTECH2_PROFILE_HEXEN2, "hexen2", FNTECH2_UI_FAMILY_GOTHIC,
        { 0.24f, 0.09f, 0.10f, 1.0f },
        { 0.09f, 0.04f, 0.05f, 1.0f },
        { 0.86f, 0.68f, 0.22f, 1.0f },
        { 0.98f, 0.88f, 0.52f, 1.0f },
        { 0.86f, 0.24f, 0.22f, 0.60f },
    },
    [FNTECH2_PROFILE_KMQ2] = {
        FNTECH2_PROFILE_KMQ2, "kmq2", FNTECH2_UI_FAMILY_INDUSTRIAL,
        { 0.10f, 0.16f, 0.24f, 1.0f },
        { 0.05f, 0.08f, 0.14f, 1.0f },
        { 0.96f, 0.58f, 0.16f, 1.0f },
        { 0.42f, 0.80f, 0.98f, 1.0f },
        { 0.96f, 0.58f, 0.16f, 0.58f },
    },
    [FNTECH2_PROFILE_QW] = {
        FNTECH2_PROFILE_QW, "qw", FNTECH2_UI_FAMILY_ARCADE_INDIE,
        { 0.10f, 0.16f, 0.26f, 1.0f },
        { 0.04f, 0.07f, 0.13f, 1.0f },
        { 0.28f, 0.72f, 0.96f, 1.0f },
        { 0.96f, 0.66f, 0.22f, 1.0f },
        { 0.28f, 0.72f, 0.96f, 0.62f },
    },
    [FNTECH2_PROFILE_HEXENWORLD] = {
        FNTECH2_PROFILE_HEXENWORLD, "hw", FNTECH2_UI_FAMILY_GOTHIC,
        { 0.14f, 0.08f, 0.24f, 1.0f },
        { 0.06f, 0.03f, 0.11f, 1.0f },
        { 0.86f, 0.28f, 0.22f, 1.0f },
        { 0.98f, 0.84f, 0.42f, 1.0f },
        { 0.72f, 0.36f, 0.94f, 0.62f },
    },
};

typedef char fntech2_palette_count_check[
    (sizeof(k_palettes) / sizeof(k_palettes[0]) == FNTECH2_PROFILE_COUNT) ? 1 : -1];

typedef struct {
    const char *alias;
    fntech2_profile_id_t id;
} palette_alias_t;

static const palette_alias_t k_aliases[] = {
    { "quake2",        FNTECH2_PROFILE_Q2 },
    { "q2demo",        FNTECH2_PROFILE_Q2_DEMO },
    { "q2test",        FNTECH2_PROFILE_Q2_TEST },
    { "quake2re",      FNTECH2_PROFILE_Q2RE },
    { "gb",            FNTECH2_PROFILE_GRAVITYBONE },
    { "aq2",           FNTECH2_PROFILE_AQTION },
    { "action",        FNTECH2_PROFILE_AQTION },
    { "pb2",           FNTECH2_PROFILE_PAINTBALL2 },
    { "pball",         FNTECH2_PROFILE_PAINTBALL2 },
    { "kp",            FNTECH2_PROFILE_KINGPIN },
    { "quake",         FNTECH2_PROFILE_Q1 },
    { "quake1",        FNTECH2_PROFILE_Q1 },
    { "id1",           FNTECH2_PROFILE_Q1 },
    { "quake1re",      FNTECH2_PROFILE_Q1RE },
    { "singold",       FNTECH2_PROFILE_SIN },
    { "htic2",         FNTECH2_PROFILE_HERETIC2 },
    { "dk",            FNTECH2_PROFILE_DAIKATANA },
    { "anox",          FNTECH2_PROFILE_ANACHRONOX },
    { "ufo",           FNTECH2_PROFILE_UFOAI },
    { "hx2",           FNTECH2_PROFILE_HEXEN2 },
    { "kmquake2",      FNTECH2_PROFILE_KMQ2 },
    { "lazarus",       FNTECH2_PROFILE_KMQ2 },
    { "quakeworld",    FNTECH2_PROFILE_QW },
    { "hexenworld",    FNTECH2_PROFILE_HEXENWORLD },
    { "h2w",           FNTECH2_PROFILE_HEXENWORLD },
};

static const char *const k_family_keys[FNTECH2_UI_FAMILY_COUNT] = {
    [FNTECH2_UI_FAMILY_ENGINE]       = "engine",
    [FNTECH2_UI_FAMILY_INDUSTRIAL]   = "industrial",
    [FNTECH2_UI_FAMILY_GOTHIC]       = "gothic",
    [FNTECH2_UI_FAMILY_NOIR_CYBER]   = "noir_cyber",
    [FNTECH2_UI_FAMILY_TACTICAL]     = "tactical",
    [FNTECH2_UI_FAMILY_ARCADE_INDIE] = "arcade_indie",
};

const fntech2_theme_palette_t *Com_GameTheme_PaletteById(fntech2_profile_id_t id)
{
    if (id < 0 || id >= FNTECH2_PROFILE_COUNT)
        return &k_palettes[FNTECH2_PROFILE_INVALID];
    return &k_palettes[id];
}

const fntech2_theme_palette_t *Com_GameTheme_PaletteByKey(const char *key)
{
    if (!key || !key[0])
        return &k_palettes[FNTECH2_PROFILE_INVALID];
    for (size_t i = 0; i < FNTECH2_PROFILE_COUNT; ++i) {
        if (k_palettes[i].key && theme_strieq(k_palettes[i].key, key))
            return &k_palettes[i];
    }
    for (size_t i = 0; i < sizeof(k_aliases) / sizeof(k_aliases[0]); ++i) {
        if (theme_strieq(k_aliases[i].alias, key))
            return &k_palettes[k_aliases[i].id];
    }
    return &k_palettes[FNTECH2_PROFILE_INVALID];
}

const char *Com_GameTheme_FamilyKey(fntech2_ui_theme_family_t family)
{
    if (family < 0 || family >= FNTECH2_UI_FAMILY_COUNT)
        return "engine";
    return k_family_keys[family];
}

bool Com_GameTheme_FindFamilyByKey(const char *key, fntech2_ui_theme_family_t *out_family)
{
    if (!key || !key[0])
        return false;
    for (int i = 0; i < FNTECH2_UI_FAMILY_COUNT; ++i) {
        if (theme_strieq(k_family_keys[i], key)) {
            if (out_family) *out_family = (fntech2_ui_theme_family_t)i;
            return true;
        }
    }
    if (theme_strieq(key, "noir") || theme_strieq(key, "cyber")) {
        if (out_family) *out_family = FNTECH2_UI_FAMILY_NOIR_CYBER;
        return true;
    }
    if (theme_strieq(key, "arcade") || theme_strieq(key, "indie")) {
        if (out_family) *out_family = FNTECH2_UI_FAMILY_ARCADE_INDIE;
        return true;
    }
    return false;
}

size_t Com_GameTheme_PaletteCount(void)
{
    return FNTECH2_PROFILE_COUNT;
}
