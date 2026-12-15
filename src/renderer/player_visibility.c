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
*/

#include "renderer/player_visibility.h"
#include "common/cvar.h"
#include <ctype.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

static const float k_default_enemy_color[3] = { 1.0f, 0.12f, 0.05f };
static const float k_default_team_color[3]  = { 0.10f, 0.85f, 0.35f };
static const float k_default_team1_color[3] = { 1.0f, 0.12f, 0.05f };
static const float k_default_team2_color[3] = { 0.10f, 0.45f, 1.0f };
static const float k_default_team3_color[3] = { 0.15f, 0.90f, 0.25f };
static const float k_default_team4_color[3] = { 1.0f, 0.82f, 0.10f };

static cvar_t *cv_hl_mode;
static cvar_t *cv_hl_enemy_legacy;
static cvar_t *cv_hl_team_legacy;
static cvar_t *cv_outline_width_legacy;

static cvar_t *cv_outline_enemy;
static cvar_t *cv_outline_team;
static cvar_t *cv_rimlight_enemy;
static cvar_t *cv_rimlight_team;
static cvar_t *cv_outline_width;
static cvar_t *cv_outline_team_colors;
static cvar_t *cv_outline_through_walls;
static cvar_t *cv_outline_occluded_alpha;
static cvar_t *cv_outline_distance_fade;
static cvar_t *cv_rimlight_power;
static cvar_t *cv_rimlight_floor;
static cvar_t *cv_enemy_color;
static cvar_t *cv_team_color;
static cvar_t *cv_team1_color;
static cvar_t *cv_team2_color;

static bool pv_syncing_cvars;

static void pv_set_var(cvar_t *var, const char *value)
{
    if (!var || !value)
        return;
    Cvar_SetByVar(var, value, FROM_CODE);
}

static void pv_hl_mode_changed(cvar_t *self)
{
    if (pv_syncing_cvars || !self)
        return;
    pv_syncing_cvars = true;
    int mode = Q_clip(self->integer, 0, 3);
    switch (mode) {
    case 0:
        pv_set_var(cv_outline_enemy, "0");
        pv_set_var(cv_outline_team, "0");
        pv_set_var(cv_rimlight_enemy, "-1");
        pv_set_var(cv_rimlight_team, "-1");
        break;
    case 1:
        pv_set_var(cv_outline_enemy, "0");
        pv_set_var(cv_outline_team, "0");
        pv_set_var(cv_rimlight_enemy, "1");
        pv_set_var(cv_rimlight_team, "1");
        break;
    case 2:
        pv_set_var(cv_outline_enemy, "1");
        pv_set_var(cv_outline_team, "1");
        pv_set_var(cv_rimlight_enemy, "0");
        pv_set_var(cv_rimlight_team, "0");
        break;
    case 3:
    default:
        pv_set_var(cv_outline_enemy, "1");
        pv_set_var(cv_outline_team, "1");
        pv_set_var(cv_rimlight_enemy, "-1");
        pv_set_var(cv_rimlight_team, "-1");
        break;
    }
    pv_syncing_cvars = false;
}

static void pv_outline_width_changed(cvar_t *self)
{
    if (pv_syncing_cvars || !self)
        return;
    pv_syncing_cvars = true;
    if (self == cv_outline_width && cv_outline_width_legacy)
        pv_set_var(cv_outline_width_legacy, self->string);
    else if (self == cv_outline_width_legacy && cv_outline_width)
        pv_set_var(cv_outline_width, self->string);
    pv_syncing_cvars = false;
}

static void pv_legacy_enemy_color_changed(cvar_t *self)
{
    if (pv_syncing_cvars || !self || !cv_enemy_color)
        return;
    pv_syncing_cvars = true;
    pv_set_var(cv_enemy_color, self->string);
    pv_syncing_cvars = false;
}

static void pv_legacy_team_color_changed(cvar_t *self)
{
    if (pv_syncing_cvars || !self || !cv_team_color)
        return;
    pv_syncing_cvars = true;
    pv_set_var(cv_team_color, self->string);
    pv_syncing_cvars = false;
}

static void pv_enemy_color_changed(cvar_t *self)
{
    if (pv_syncing_cvars || !self || !cv_hl_enemy_legacy)
        return;
    pv_syncing_cvars = true;
    pv_set_var(cv_hl_enemy_legacy, self->string);
    pv_syncing_cvars = false;
}

static void pv_team_color_changed(cvar_t *self)
{
    if (pv_syncing_cvars || !self || !cv_hl_team_legacy)
        return;
    pv_syncing_cvars = true;
    pv_set_var(cv_hl_team_legacy, self->string);
    pv_syncing_cvars = false;
}

void R_PlayerVis_RegisterCvars(void)
{
    cv_outline_enemy = Cvar_Get("r_player_outline_enemy", "0", CVAR_ARCHIVE);
    cv_outline_team = Cvar_Get("r_player_outline_team", "0", CVAR_ARCHIVE);
    cv_rimlight_enemy = Cvar_Get("r_player_rimlight_enemy", "-1", CVAR_ARCHIVE);
    cv_rimlight_team = Cvar_Get("r_player_rimlight_team", "-1", CVAR_ARCHIVE);
    cv_outline_width = Cvar_Get("r_player_outline_width", "2.5", CVAR_ARCHIVE);
    cv_outline_team_colors = Cvar_Get("r_player_outline_team_colors", "1", CVAR_ARCHIVE);
    cv_outline_through_walls = Cvar_Get("r_player_outline_through_walls", "1", CVAR_ARCHIVE);
    cv_outline_occluded_alpha = Cvar_Get("r_player_outline_occluded_alpha", "0.55", CVAR_ARCHIVE);
    cv_outline_distance_fade = Cvar_Get("r_player_outline_distance_fade", "1", CVAR_ARCHIVE);
    cv_rimlight_power = Cvar_Get("r_player_rimlight_power", "3.0", CVAR_ARCHIVE);
    cv_rimlight_floor = Cvar_Get("r_player_rimlight_floor", "0.0", CVAR_ARCHIVE);
    cv_enemy_color = Cvar_Get("r_player_enemy_color", "1 0.12 0.05", CVAR_ARCHIVE);
    cv_team_color = Cvar_Get("r_player_team_color", "0.1 0.85 0.35", CVAR_ARCHIVE);
    cv_team1_color = Cvar_Get("r_player_team1_color", "1 0.12 0.05", CVAR_ARCHIVE);
    cv_team2_color = Cvar_Get("r_player_team2_color", "0.1 0.45 1", CVAR_ARCHIVE);

    /* Backward-compatible fnTech2 highlight cvars */
    cv_hl_mode = Cvar_Get("cl_playerHighlight", "0", CVAR_ARCHIVE);
    cv_hl_enemy_legacy = Cvar_Get("cl_playerHighlightEnemy", "1 0.12 0.05", CVAR_ARCHIVE);
    cv_hl_team_legacy = Cvar_Get("cl_playerHighlightTeam", "0.1 0.85 0.35", CVAR_ARCHIVE);
    cv_outline_width_legacy = Cvar_Get("cl_player_outline_width", "2.5", CVAR_ARCHIVE);

    cv_hl_mode->changed = pv_hl_mode_changed;
    cv_outline_width->changed = pv_outline_width_changed;
    cv_outline_width_legacy->changed = pv_outline_width_changed;
    cv_hl_enemy_legacy->changed = pv_legacy_enemy_color_changed;
    cv_hl_team_legacy->changed = pv_legacy_team_color_changed;
    cv_enemy_color->changed = pv_enemy_color_changed;
    cv_team_color->changed = pv_team_color_changed;

    /* Reconcile startup CLI overrides (+set cl_playerHighlight ... etc.) */
    if ((cv_outline_width_legacy->flags & CVAR_MODIFIED) &&
        !(cv_outline_width->flags & CVAR_MODIFIED)) {
        pv_outline_width_changed(cv_outline_width_legacy);
    }
    if ((cv_hl_enemy_legacy->flags & CVAR_MODIFIED) &&
        !(cv_enemy_color->flags & CVAR_MODIFIED)) {
        pv_legacy_enemy_color_changed(cv_hl_enemy_legacy);
    }
    if ((cv_hl_team_legacy->flags & CVAR_MODIFIED) &&
        !(cv_team_color->flags & CVAR_MODIFIED)) {
        pv_legacy_team_color_changed(cv_hl_team_legacy);
    }
}

void R_PlayerVis_DefaultSettings(r_player_vis_settings_t *out)
{
    if (!out)
        return;
    memset(out, 0, sizeof(*out));
    out->outline_enemy = 0.0f;
    out->outline_team = 0.0f;
    out->rimlight_enemy = -1.0f;
    out->rimlight_team = -1.0f;
    out->outline_width = R_PLAYERVIS_OUTLINE_WIDTH_DEFAULT;
    out->outline_occluded_alpha = R_PLAYERVIS_OCCLUDED_ALPHA_DEFAULT;
    out->outline_team_colors = true;
    out->outline_distance_fade = true;
    out->through_walls = R_PLAYERVIS_XRAY_TEAM_AND_SPEC;
    out->rimlight_power = R_PLAYERVIS_RIMLIGHT_POWER_DEFAULT;
    out->rimlight_floor = R_PLAYERVIS_RIMLIGHT_FLOOR_DEFAULT;
    memcpy(out->enemy_color, k_default_enemy_color, sizeof(out->enemy_color));
    memcpy(out->team_color, k_default_team_color, sizeof(out->team_color));
    memcpy(out->team1_color, k_default_team1_color, sizeof(out->team1_color));
    memcpy(out->team2_color, k_default_team2_color, sizeof(out->team2_color));
    memcpy(out->team3_color, k_default_team3_color, sizeof(out->team3_color));
    memcpy(out->team4_color, k_default_team4_color, sizeof(out->team4_color));
}

static int pv_hex_nibble(char c)
{
    if (c >= '0' && c <= '9')
        return c - '0';
    if (c >= 'a' && c <= 'f')
        return 10 + (c - 'a');
    if (c >= 'A' && c <= 'F')
        return 10 + (c - 'A');
    return -1;
}

typedef struct {
    const char *name;
    float rgb[3];
} pv_named_color_t;

static const pv_named_color_t k_named_colors[] = {
    { "red",     { 1.00f, 0.12f, 0.05f } },
    { "green",   { 0.10f, 0.85f, 0.35f } },
    { "lime",    { 0.35f, 1.00f, 0.10f } },
    { "blue",    { 0.10f, 0.45f, 1.00f } },
    { "cyan",    { 0.10f, 0.88f, 1.00f } },
    { "aqua",    { 0.10f, 0.88f, 1.00f } },
    { "yellow",  { 1.00f, 0.88f, 0.10f } },
    { "gold",    { 1.00f, 0.78f, 0.12f } },
    { "orange",  { 1.00f, 0.45f, 0.05f } },
    { "magenta", { 1.00f, 0.12f, 0.85f } },
    { "pink",    { 1.00f, 0.35f, 0.72f } },
    { "purple",  { 0.68f, 0.20f, 1.00f } },
    { "violet",  { 0.68f, 0.20f, 1.00f } },
    { "white",   { 1.00f, 1.00f, 1.00f } },
    { "silver",  { 0.78f, 0.80f, 0.84f } },
    { "gray",    { 0.55f, 0.55f, 0.55f } },
    { "grey",    { 0.55f, 0.55f, 0.55f } },
    { "black",   { 0.00f, 0.00f, 0.00f } },
};

bool R_PlayerVis_ParseColor(const char *text, const float fallback[3], float out_rgb[3])
{
    if (!out_rgb)
        return false;
    if (fallback) {
        out_rgb[0] = fallback[0];
        out_rgb[1] = fallback[1];
        out_rgb[2] = fallback[2];
    } else {
        out_rgb[0] = out_rgb[1] = out_rgb[2] = 1.0f;
    }
    if (!text)
        return false;

    while (*text && isspace((unsigned char)*text))
        text++;
    if (!*text)
        return false;

    /* Hex color: #RGB, #RRGGBB, #RRGGBBAA (alpha ignored) */
    if (*text == '#') {
        const char *hex = text + 1;
        size_t len = 0;
        while (hex[len] && !isspace((unsigned char)hex[len]))
            len++;
        if (len == 3) {
            int r = pv_hex_nibble(hex[0]);
            int g = pv_hex_nibble(hex[1]);
            int b = pv_hex_nibble(hex[2]);
            if (r >= 0 && g >= 0 && b >= 0) {
                out_rgb[0] = (float)(r * 17) / 255.0f;
                out_rgb[1] = (float)(g * 17) / 255.0f;
                out_rgb[2] = (float)(b * 17) / 255.0f;
                return true;
            }
        } else if (len == 6 || len == 8) {
            int h[6];
            bool ok = true;
            for (int i = 0; i < 6; i++) {
                h[i] = pv_hex_nibble(hex[i]);
                if (h[i] < 0)
                    ok = false;
            }
            if (ok) {
                out_rgb[0] = (float)((h[0] << 4) | h[1]) / 255.0f;
                out_rgb[1] = (float)((h[2] << 4) | h[3]) / 255.0f;
                out_rgb[2] = (float)((h[4] << 4) | h[5]) / 255.0f;
                return true;
            }
        }
        return false;
    }

    /* Named color */
    if (isalpha((unsigned char)*text)) {
        char buf[32];
        size_t n = 0;
        while (text[n] && !isspace((unsigned char)text[n]) && n + 1 < sizeof(buf)) {
            buf[n] = (char)tolower((unsigned char)text[n]);
            n++;
        }
        buf[n] = '\0';
        for (size_t i = 0; i < q_countof(k_named_colors); i++) {
            if (strcmp(buf, k_named_colors[i].name) == 0) {
                out_rgb[0] = k_named_colors[i].rgb[0];
                out_rgb[1] = k_named_colors[i].rgb[1];
                out_rgb[2] = k_named_colors[i].rgb[2];
                return true;
            }
        }
        return false;
    }

    /* Numeric triple: "r g b" or "r, g, b". Accepts 0..1 floats or 0..255 ints (>1.0). */
    float parsed[3];
    const char *cursor = text;
    bool any_over_one = false;
    for (int ch = 0; ch < 3; ch++) {
        while (*cursor == ' ' || *cursor == '\t' || *cursor == ',')
            cursor++;
        if (!*cursor)
            return false;
        char *end = NULL;
        float v = strtof(cursor, &end);
        if (end == cursor || !isfinite(v))
            return false;
        if (v > 1.0f)
            any_over_one = true;
        parsed[ch] = v;
        cursor = end;
    }
    const float inv = any_over_one ? (1.0f / 255.0f) : 1.0f;
    for (int ch = 0; ch < 3; ch++) {
        out_rgb[ch] = Q_clipf(parsed[ch] * inv, 0.0f, 1.0f);
    }
    return true;
}

static float pv_read_clamped_float(const cvar_t *var, float min_v, float max_v, float fallback)
{
    if (!var || !isfinite(var->value))
        return fallback;
    return Q_clipf(var->value, min_v, max_v);
}

typedef struct {
    const cvar_t *src;
    int           mod_count;
    bool          valid;
    vec3_t        rgb;
} pv_color_cache_t;

static void pv_read_cached_color(pv_color_cache_t *cache,
                                 const cvar_t *primary,
                                 const cvar_t *legacy,
                                 const vec3_t fallback,
                                 vec3_t out_rgb)
{
    const cvar_t *src = (primary && primary->string && primary->string[0]) ? primary : legacy;
    if (!src) {
        VectorCopy(fallback, out_rgb);
        return;
    }
    if (cache->valid && cache->src == src && cache->mod_count == src->modified_count) {
        VectorCopy(cache->rgb, out_rgb);
        return;
    }
    R_PlayerVis_ParseColor(src->string, fallback, cache->rgb);
    cache->src = src;
    cache->mod_count = src->modified_count;
    cache->valid = true;
    VectorCopy(cache->rgb, out_rgb);
}

void R_PlayerVis_ReadSettings(r_player_vis_settings_t *out)
{
    if (!out)
        return;
    R_PlayerVis_DefaultSettings(out);

    const cvar_t *oe = cv_outline_enemy ? cv_outline_enemy : Cvar_FindVar("r_player_outline_enemy");
    const cvar_t *ot = cv_outline_team ? cv_outline_team : Cvar_FindVar("r_player_outline_team");
    const cvar_t *re = cv_rimlight_enemy ? cv_rimlight_enemy : Cvar_FindVar("r_player_rimlight_enemy");
    const cvar_t *rt = cv_rimlight_team ? cv_rimlight_team : Cvar_FindVar("r_player_rimlight_team");
    const cvar_t *ow = cv_outline_width ? cv_outline_width : Cvar_FindVar("r_player_outline_width");
    const cvar_t *ow_leg = cv_outline_width_legacy ? cv_outline_width_legacy : Cvar_FindVar("cl_player_outline_width");
    const cvar_t *otc = cv_outline_team_colors ? cv_outline_team_colors : Cvar_FindVar("r_player_outline_team_colors");
    const cvar_t *oxr = cv_outline_through_walls ? cv_outline_through_walls : Cvar_FindVar("r_player_outline_through_walls");
    const cvar_t *ooc = cv_outline_occluded_alpha ? cv_outline_occluded_alpha : Cvar_FindVar("r_player_outline_occluded_alpha");
    const cvar_t *odf = cv_outline_distance_fade ? cv_outline_distance_fade : Cvar_FindVar("r_player_outline_distance_fade");
    const cvar_t *rp = cv_rimlight_power ? cv_rimlight_power : Cvar_FindVar("r_player_rimlight_power");
    const cvar_t *rf = cv_rimlight_floor ? cv_rimlight_floor : Cvar_FindVar("r_player_rimlight_floor");
    const cvar_t *ec = cv_enemy_color ? cv_enemy_color : Cvar_FindVar("r_player_enemy_color");
    const cvar_t *tc = cv_team_color ? cv_team_color : Cvar_FindVar("r_player_team_color");
    const cvar_t *t1 = cv_team1_color ? cv_team1_color : Cvar_FindVar("r_player_team1_color");
    const cvar_t *t2 = cv_team2_color ? cv_team2_color : Cvar_FindVar("r_player_team2_color");
    const cvar_t *hl = cv_hl_mode ? cv_hl_mode : Cvar_FindVar("cl_playerHighlight");
    const cvar_t *ec_leg = cv_hl_enemy_legacy ? cv_hl_enemy_legacy : Cvar_FindVar("cl_playerHighlightEnemy");
    const cvar_t *tc_leg = cv_hl_team_legacy ? cv_hl_team_legacy : Cvar_FindVar("cl_playerHighlightTeam");

    out->outline_enemy = pv_read_clamped_float(oe, 0.0f, 1.0f, 0.0f);
    out->outline_team = pv_read_clamped_float(ot, 0.0f, 1.0f, 0.0f);
    out->rimlight_enemy = pv_read_clamped_float(re, -1.0f, 1.0f, -1.0f);
    out->rimlight_team = pv_read_clamped_float(rt, -1.0f, 1.0f, -1.0f);

    /* Bridge startup +set cl_playerHighlight 1|2|3 when granular strengths were not set */
    const int hl_mode = hl ? Q_clip(hl->integer, 0, 3) : 0;
    if (hl_mode > 0) {
        const bool any_outline_set = (out->outline_enemy > 0.0f || out->outline_team > 0.0f);
        const bool any_rim_set = (out->rimlight_enemy > 0.0f || out->rimlight_team > 0.0f);
        if (hl_mode == 1) {
            if (!any_rim_set) {
                out->rimlight_enemy = 1.0f;
                out->rimlight_team = 1.0f;
            }
        } else if (hl_mode == 2) {
            if (!any_outline_set) {
                out->outline_enemy = 1.0f;
                out->outline_team = 1.0f;
            }
            if (out->rimlight_enemy < 0.0f)
                out->rimlight_enemy = 0.0f;
            if (out->rimlight_team < 0.0f)
                out->rimlight_team = 0.0f;
        } else if (hl_mode == 3) {
            if (!any_outline_set) {
                out->outline_enemy = 1.0f;
                out->outline_team = 1.0f;
            }
        }
    }

    const cvar_t *width_src = ow ? ow : ow_leg;
    out->outline_width = pv_read_clamped_float(width_src,
                                               R_PLAYERVIS_OUTLINE_WIDTH_MIN,
                                               R_PLAYERVIS_OUTLINE_WIDTH_MAX,
                                               R_PLAYERVIS_OUTLINE_WIDTH_DEFAULT);
    out->outline_team_colors = otc ? (otc->integer != 0) : true;
    out->through_walls = (r_player_vis_through_wall_t)Q_clip(
        oxr ? oxr->integer : (int)R_PLAYERVIS_XRAY_TEAM_AND_SPEC,
        (int)R_PLAYERVIS_XRAY_NEVER,
        (int)R_PLAYERVIS_XRAY_SPEC_ONLY);
    out->outline_occluded_alpha = pv_read_clamped_float(ooc, 0.0f, 1.0f,
                                                        R_PLAYERVIS_OCCLUDED_ALPHA_DEFAULT);
    out->outline_distance_fade = odf ? (odf->integer != 0) : true;
    out->rimlight_power = pv_read_clamped_float(rp,
                                                R_PLAYERVIS_RIMLIGHT_POWER_MIN,
                                                R_PLAYERVIS_RIMLIGHT_POWER_MAX,
                                                R_PLAYERVIS_RIMLIGHT_POWER_DEFAULT);
    out->rimlight_floor = pv_read_clamped_float(rf, 0.0f, 1.0f,
                                                R_PLAYERVIS_RIMLIGHT_FLOOR_DEFAULT);

    static pv_color_cache_t cache_enemy, cache_team, cache_team1, cache_team2;
    pv_read_cached_color(&cache_enemy, ec, ec_leg, k_default_enemy_color, out->enemy_color);
    pv_read_cached_color(&cache_team,  tc, tc_leg, k_default_team_color,  out->team_color);
    pv_read_cached_color(&cache_team1, t1, NULL,   k_default_team1_color, out->team1_color);
    pv_read_cached_color(&cache_team2, t2, NULL,   k_default_team2_color, out->team2_color);
}

static float pv_effective_rim_strength(float outline_strength, float rim_override, float rim_power)
{
    if (rim_power <= 0.0f)
        return 0.0f;
    if (rim_override >= 0.0f)
        return Q_clipf(rim_override, 0.0f, 1.0f);
    return Q_clipf(outline_strength, 0.0f, 1.0f);
}

bool R_PlayerVis_SettingsActive(const r_player_vis_settings_t *settings)
{
    if (!settings)
        return false;
    if (settings->outline_enemy > 0.0f || settings->outline_team > 0.0f)
        return true;
    if (pv_effective_rim_strength(settings->outline_enemy, settings->rimlight_enemy,
                                  settings->rimlight_power) > 0.0f)
        return true;
    if (pv_effective_rim_strength(settings->outline_team, settings->rimlight_team,
                                  settings->rimlight_power) > 0.0f)
        return true;
    return false;
}

r_player_vis_class_t R_PlayerVis_ClassifyTarget(r_player_vis_game_mode_t mode,
                                                uint8_t target_team,
                                                uint8_t reference_team,
                                                bool spectating,
                                                bool free_flight)
{
    if (mode == R_PLAYERVIS_MODE_COOP) {
        return spectating ? R_PLAYERVIS_CLASS_SPECTATOR_COOP
                          : R_PLAYERVIS_CLASS_COOP_ALLY;
    }

    bool teammate = false;
    if (mode == R_PLAYERVIS_MODE_TDM) {
        if (free_flight) {
            teammate = (target_team == 1u);
        } else {
            teammate = (reference_team != 0u && target_team == reference_team);
        }
    } else {
        /* FFA / SP-with-bots: no allies unless mode is explicitly Co-op or TDM */
        teammate = false;
    }

    if (spectating) {
        return teammate ? R_PLAYERVIS_CLASS_SPECTATOR_TEAMMATE
                        : R_PLAYERVIS_CLASS_SPECTATOR_ENEMY;
    }
    return teammate ? R_PLAYERVIS_CLASS_TEAMMATE
                    : R_PLAYERVIS_CLASS_ENEMY;
}

static const float *pv_game_team_color(const r_player_vis_settings_t *settings, uint8_t team_index)
{
    switch (team_index) {
    case 1:
        return settings->team1_color;
    case 2:
        return settings->team2_color;
    case 3:
        return settings->team3_color;
    case 4:
        return settings->team4_color;
    default:
        return settings->enemy_color;
    }
}

bool R_PlayerVis_Resolve(const r_player_vis_settings_t *settings,
                         r_player_vis_class_t vis_class,
                         uint8_t target_team,
                         r_player_vis_resolved_t *out)
{
    if (!out)
        return false;
    memset(out, 0, sizeof(*out));
    if (!settings || vis_class == R_PLAYERVIS_CLASS_NONE)
        return false;

    const bool is_spectator =
        vis_class == R_PLAYERVIS_CLASS_SPECTATOR_ENEMY ||
        vis_class == R_PLAYERVIS_CLASS_SPECTATOR_TEAMMATE ||
        vis_class == R_PLAYERVIS_CLASS_SPECTATOR_COOP;
    const bool is_coop =
        vis_class == R_PLAYERVIS_CLASS_COOP_ALLY ||
        vis_class == R_PLAYERVIS_CLASS_SPECTATOR_COOP;
    const bool is_teammate =
        vis_class == R_PLAYERVIS_CLASS_TEAMMATE ||
        vis_class == R_PLAYERVIS_CLASS_COOP_ALLY ||
        vis_class == R_PLAYERVIS_CLASS_SPECTATOR_TEAMMATE ||
        vis_class == R_PLAYERVIS_CLASS_SPECTATOR_COOP;

    const float enemy_rim = pv_effective_rim_strength(
        settings->outline_enemy, settings->rimlight_enemy, settings->rimlight_power);
    const float team_rim = pv_effective_rim_strength(
        settings->outline_team, settings->rimlight_team, settings->rimlight_power);

    float outline_s;
    float rim_s;
    if (is_coop) {
        outline_s = settings->outline_team;
        rim_s = team_rim;
    } else if (is_spectator) {
        outline_s = max(settings->outline_enemy, settings->outline_team);
        rim_s = max(enemy_rim, team_rim);
    } else if (is_teammate) {
        outline_s = settings->outline_team;
        rim_s = team_rim;
    } else {
        outline_s = settings->outline_enemy;
        rim_s = enemy_rim;
    }

    outline_s = Q_clipf(outline_s, 0.0f, 1.0f);
    rim_s = Q_clipf(rim_s, 0.0f, 1.0f);
    if (outline_s <= 0.0f && rim_s <= 0.0f)
        return false;

    /* Color selection:
     * - Co-op allies (playing or spectating) ALWAYS use ally/team relationship
     *   color rather than Red Team 1, even when team-color mode is enabled.
     * - TDM/CTF players with a valid game team (1..4) use game-team colors
     *   when team-color mode is on OR while spectating.
     * - FFA (target_team == 0) always uses enemy relationship color so
     *   customizing r_player_enemy_color works immediately in FFA. */
    const float *rgb;
    if (is_coop) {
        rgb = settings->team_color;
    } else if ((is_spectator || settings->outline_team_colors) && target_team >= 1u && target_team <= 4u) {
        rgb = pv_game_team_color(settings, target_team);
    } else if (is_teammate) {
        rgb = settings->team_color;
    } else {
        rgb = settings->enemy_color;
    }

    bool through_walls = false;
    if (outline_s > 0.0f) {
        if (settings->through_walls == R_PLAYERVIS_XRAY_TEAM_AND_SPEC) {
            through_walls = is_spectator || is_teammate;
        } else if (settings->through_walls == R_PLAYERVIS_XRAY_SPEC_ONLY) {
            through_walls = is_spectator;
        }
    }

    out->active = true;
    out->has_outline = outline_s > 0.0f;
    out->has_rimlight = rim_s > 0.0f;
    out->through_walls = through_walls;
    out->distance_fade = settings->outline_distance_fade;
    out->outline_strength = outline_s;
    out->outline_width = Q_clipf(settings->outline_width,
                                 R_PLAYERVIS_OUTLINE_WIDTH_MIN,
                                 R_PLAYERVIS_OUTLINE_WIDTH_MAX);
    out->outline_occluded_alpha = Q_clipf(settings->outline_occluded_alpha, 0.0f, 1.0f);
    out->rim_strength = rim_s;
    out->rim_power = Q_clipf(settings->rimlight_power,
                             R_PLAYERVIS_RIMLIGHT_POWER_MIN,
                             R_PLAYERVIS_RIMLIGHT_POWER_MAX);
    out->rim_floor = Q_clipf(settings->rimlight_floor, 0.0f, 1.0f);

    const uint8_t r8 = (uint8_t)Q_clip((int)(rgb[0] * 255.0f + 0.5f), 0, 255);
    const uint8_t g8 = (uint8_t)Q_clip((int)(rgb[1] * 255.0f + 0.5f), 0, 255);
    const uint8_t b8 = (uint8_t)Q_clip((int)(rgb[2] * 255.0f + 0.5f), 0, 255);
    const uint8_t a8 = (uint8_t)Q_clip((int)(outline_s * 255.0f + 0.5f), 0, 255);
    out->color = COLOR_RGBA(r8, g8, b8, a8 ? a8 : 255);
    return true;
}

void R_PlayerVis_ApplyToEntity(entity_t *ent, const r_player_vis_resolved_t *resolved)
{
    if (!ent)
        return;
    if (!resolved || !resolved->active) {
        R_PlayerVis_ClearEntity(ent);
        return;
    }
    /* Never reveal cloaked/translucent players, viewer models, or weapon models */
    if (ent->flags & (RF_VIEWERMODEL | RF_WEAPONMODEL | RF_TRANSLUCENT | RF_TRANS_ADDITIVE)) {
        R_PlayerVis_ClearEntity(ent);
        return;
    }

    ent->highlight_rgba = resolved->color;
    ent->outline_flags = resolved->distance_fade ? R_ENTITY_OUTLINE_FLAG_DIST_FADE : 0u;

    if (resolved->has_outline) {
        ent->flags |= RF_OUTLINE;
        if (resolved->through_walls)
            ent->flags |= RF_OUTLINE_NODEPTH;
        else
            ent->flags &= ~RF_OUTLINE_NODEPTH;
        ent->outline_width = resolved->outline_width;
        /* Store 1..255 for active occluded alpha; 0 means strictly visible-only
         * (encoded as 1 when occluded_alpha is ~0? No: 0 = visible-only when
         * through_walls is set, or skip NODEPTH if occluded_alpha <= 0.001f!). */
        if (resolved->through_walls && resolved->outline_occluded_alpha <= 0.001f) {
            ent->flags &= ~RF_OUTLINE_NODEPTH;
            ent->outline_occluded_alpha = 0u;
        } else {
            ent->outline_occluded_alpha = (uint8_t)Q_clip(
                (int)(resolved->outline_occluded_alpha * 255.0f + 0.5f), 1, 255);
        }
    } else {
        ent->flags &= ~(RF_OUTLINE | RF_OUTLINE_NODEPTH);
        ent->outline_width = 0.0f;
        ent->outline_occluded_alpha = 0u;
    }

    if (resolved->has_rimlight) {
        ent->flags |= RF_RIMLIGHT;
        ent->rim_strength = (uint8_t)Q_clip((int)(resolved->rim_strength * 255.0f + 0.5f), 1, 255);
        ent->rim_power = resolved->rim_power;
        ent->rim_floor = (uint8_t)Q_clip((int)(resolved->rim_floor * 255.0f + 0.5f), 0, 255);
    } else {
        ent->flags &= ~RF_RIMLIGHT;
        ent->rim_strength = 0u;
        ent->rim_power = 0.0f;
        ent->rim_floor = 0u;
    }
}

void R_PlayerVis_ClearEntity(entity_t *ent)
{
    if (!ent)
        return;
    ent->flags &= ~(RF_OUTLINE | RF_OUTLINE_NODEPTH | RF_RIMLIGHT);
    ent->highlight_rgba.u32 = 0u;
    ent->rim_strength = 0u;
    ent->outline_occluded_alpha = 0u;
    ent->outline_flags = 0u;
    ent->rim_floor = 0u;
    ent->outline_width = 0.0f;
    ent->rim_power = 0.0f;
}

bool R_PlayerVis_ClassicTeamFromSkin(const char *skin_name, uint8_t *out_team)
{
    if (out_team)
        *out_team = 0u;
    if (!skin_name || !skin_name[0])
        return false;

    /* Strip any path prefix just in case */
    const char *base = strrchr(skin_name, '/');
    base = base ? (base + 1) : skin_name;

    if (!Q_strncasecmp(base, "ctf_r", 5) || !Q_strcasecmp(base, "red") ||
        !Q_strncasecmp(base, "red_", 4)) {
        if (out_team)
            *out_team = 1u;
        return true;
    }
    if (!Q_strncasecmp(base, "ctf_b", 5) || !Q_strcasecmp(base, "blue") ||
        !Q_strncasecmp(base, "blue_", 5)) {
        if (out_team)
            *out_team = 2u;
        return true;
    }
    if (!Q_strncasecmp(base, "ctf_g", 5) || !Q_strcasecmp(base, "green") ||
        !Q_strncasecmp(base, "green_", 6)) {
        if (out_team)
            *out_team = 3u;
        return true;
    }
    if (!Q_strncasecmp(base, "ctf_y", 5) || !Q_strcasecmp(base, "yellow") ||
        !Q_strncasecmp(base, "yellow_", 7)) {
        if (out_team)
            *out_team = 4u;
        return true;
    }
    return false;
}

static bool pv_contains_icase(const char *haystack, const char *needle)
{
    if (!haystack || !needle || !*needle)
        return false;
    size_t nlen = strlen(needle);
    for (const char *p = haystack; *p; p++) {
        if (!Q_strncasecmp(p, needle, nlen))
            return true;
    }
    return false;
}

r_player_vis_game_mode_t R_PlayerVis_InferClassicQ2Mode(int maxclients,
                                                        bool local_coop,
                                                        bool local_dm,
                                                        bool local_teamplay,
                                                        const char *statusbar,
                                                        const char *gamedir,
                                                        bool any_ctf_skins)
{
    if (maxclients <= 1)
        return R_PLAYERVIS_MODE_SP;
    if (local_coop && !local_dm)
        return R_PLAYERVIS_MODE_COOP;
    if (local_teamplay || any_ctf_skins)
        return R_PLAYERVIS_MODE_TDM;
    if (gamedir && !Q_strcasecmp(gamedir, "ctf"))
        return R_PLAYERVIS_MODE_TDM;
    if (statusbar && statusbar[0]) {
        if (pv_contains_icase(statusbar, "ctf"))
            return R_PLAYERVIS_MODE_TDM;
        /* Retail Q2 dm_statusbar appends STAT_FRAGS ("num 3 14") and
         * "SPECTATOR MODE"; single_statusbar (shared by SP and Co-op) has neither. */
        if (!local_dm &&
            !pv_contains_icase(statusbar, "num 3 14") &&
            !pv_contains_icase(statusbar, "spectator") &&
            !pv_contains_icase(statusbar, "frags")) {
            return R_PLAYERVIS_MODE_COOP;
        }
    }
    return R_PLAYERVIS_MODE_FFA;
}
