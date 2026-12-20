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

#include "client/comp_mp.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

static int cm_stricmp(const char *a, const char *b)
{
    if (!a && !b) return 0;
    if (!a) return -1;
    if (!b) return 1;
    while (*a && *b) {
        int ca = tolower((unsigned char)*a++);
        int cb = tolower((unsigned char)*b++);
        if (ca != cb) return ca - cb;
    }
    return tolower((unsigned char)*a) - tolower((unsigned char)*b);
}

static bool cm_stristr(const char *haystack, const char *needle)
{
    if (!haystack || !needle || !needle[0])
        return false;
    size_t nlen = strlen(needle);
    for (const char *p = haystack; *p; p++) {
        size_t i = 0;
        while (i < nlen && p[i] &&
               tolower((unsigned char)p[i]) == tolower((unsigned char)needle[i])) {
            i++;
        }
        if (i == nlen)
            return true;
    }
    return false;
}

static void cm_strlcpy(char *dst, const char *src, size_t size)
{
    if (!dst || size == 0)
        return;
    if (!src) {
        dst[0] = '\0';
        return;
    }
    size_t len = strlen(src);
    if (len >= size)
        len = size - 1;
    memcpy(dst, src, len);
    dst[len] = '\0';
}

static float cm_clampf(float v, float lo, float hi)
{
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

static float cm_wrap_deg(float deg)
{
    while (deg > 180.0f) deg -= 360.0f;
    while (deg < -180.0f) deg += 360.0f;
    return deg;
}

/* =========================================================================
 * Q2MP-03: Pure Competitive Visibility & Model-Based TDM Helpers
 * ========================================================================= */

static uint8_t cm_skin_team_hint(const char *skin_name)
{
    if (!skin_name || !skin_name[0])
        return 0u;
    if (cm_stristr(skin_name, "ctf_r") || cm_stristr(skin_name, "red"))
        return 1u;
    if (cm_stristr(skin_name, "ctf_b") || cm_stristr(skin_name, "blue") ||
        cm_stristr(skin_name, "blu"))
        return 2u;
    if (cm_stristr(skin_name, "ctf_g") || cm_stristr(skin_name, "green") ||
        cm_stristr(skin_name, "grn"))
        return 3u;
    if (cm_stristr(skin_name, "ctf_y") || cm_stristr(skin_name, "yellow") ||
        cm_stristr(skin_name, "yel"))
        return 4u;
    return 0u;
}

uint8_t CompMP_ClassifyClassicTeam(const char *model_name, const char *skin_name,
                                   bool model_based_tdm)
{
    uint8_t skin_team = cm_skin_team_hint(skin_name);
    if (skin_team != 0u)
        return skin_team;

    if (!model_based_tdm || !model_name || !model_name[0])
        return 0u;

    /* Classic Q2 model-based TDM (OpenTDM / DF_MODELTEAMS): male vs female vs cyborg. */
    if (!cm_stricmp(model_name, "male"))
        return 1u;
    if (!cm_stricmp(model_name, "female"))
        return 2u;
    if (!cm_stricmp(model_name, "cyborg"))
        return 3u;
    if (!cm_stricmp(model_name, "crakhor"))
        return 4u;
    return 0u;
}

bool CompMP_IsClassicTeammate(const char *model_name, const char *skin_name,
                              const char *ref_model, const char *ref_skin,
                              bool model_based_tdm)
{
    uint8_t t_ent = CompMP_ClassifyClassicTeam(model_name, skin_name, model_based_tdm);
    uint8_t t_ref = CompMP_ClassifyClassicTeam(ref_model, ref_skin, model_based_tdm);
    if (t_ent != 0u && t_ref != 0u)
        return t_ent == t_ref;

    if (model_based_tdm && model_name && model_name[0] && ref_model && ref_model[0])
        return cm_stricmp(model_name, ref_model) == 0;

    return false;
}

static bool cm_safe_asset_token(const char *s)
{
    if (!s || !s[0])
        return false;
    for (const char *p = s; *p; p++) {
        unsigned char c = (unsigned char)*p;
        if (c == '.' && p[1] == '.')
            return false;
        if (c == '\\' || c == ':' || c <= 32 || c >= 127)
            return false;
    }
    return true;
}

bool CompMP_ResolveForcedModelSkin(bool is_teammate, bool allowed_by_policy,
                                   const char *enemy_model, const char *enemy_skin,
                                   const char *team_model, const char *team_skin,
                                   comp_forced_skin_t *out)
{
    if (!out)
        return false;
    memset(out, 0, sizeof(*out));

    if (!allowed_by_policy)
        return false;

    const char *raw_model = is_teammate ? team_model : enemy_model;
    const char *raw_skin  = is_teammate ? team_skin  : enemy_skin;

    bool has_model = (raw_model && raw_model[0] && cm_safe_asset_token(raw_model));
    bool has_skin  = (raw_skin  && raw_skin[0]  && cm_safe_asset_token(raw_skin));
    if (!has_model && !has_skin)
        return false;

    /* Allow combined "model/skin" syntax in either cvar (e.g. cl_enemyskin "male/grunt"). */
    const char *slash = has_skin ? strchr(raw_skin, '/') : NULL;
    if (slash) {
        size_t mlen = (size_t)(slash - raw_skin);
        if (mlen > 0 && mlen < sizeof(out->model)) {
            memcpy(out->model, raw_skin, mlen);
            out->model[mlen] = '\0';
        }
        cm_strlcpy(out->skin, slash + 1, sizeof(out->skin));
    } else {
        if (has_model) {
            const char *mslash = strchr(raw_model, '/');
            if (mslash) {
                size_t mlen = (size_t)(mslash - raw_model);
                if (mlen > 0 && mlen < sizeof(out->model)) {
                    memcpy(out->model, raw_model, mlen);
                    out->model[mlen] = '\0';
                }
                if (!has_skin)
                    cm_strlcpy(out->skin, mslash + 1, sizeof(out->skin));
            } else {
                cm_strlcpy(out->model, raw_model, sizeof(out->model));
            }
        }
        if (has_skin) {
            cm_strlcpy(out->skin, raw_skin, sizeof(out->skin));
        }
    }

    if (!out->model[0] && !out->skin[0])
        return false;

    out->forced = true;
    return true;
}

static int cm_hex_nibble(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
    if (c >= 'A' && c <= 'F') return 10 + (c - 'A');
    return -1;
}

bool CompMP_ParseColorRGB(const char *text, float out_rgb[3])
{
    if (!text || !out_rgb)
        return false;
    while (*text && isspace((unsigned char)*text))
        text++;
    if (!text[0])
        return false;

    static const struct {
        const char *name;
        float rgb[3];
    } named[] = {
        { "red",     { 1.00f, 0.12f, 0.08f } },
        { "green",   { 0.12f, 0.92f, 0.25f } },
        { "lime",    { 0.28f, 1.00f, 0.10f } },
        { "blue",    { 0.12f, 0.45f, 1.00f } },
        { "cyan",    { 0.10f, 0.90f, 1.00f } },
        { "yellow",  { 1.00f, 0.90f, 0.10f } },
        { "orange",  { 1.00f, 0.45f, 0.06f } },
        { "magenta", { 1.00f, 0.12f, 0.85f } },
        { "pink",    { 1.00f, 0.36f, 0.72f } },
        { "purple",  { 0.68f, 0.22f, 1.00f } },
        { "white",   { 1.00f, 1.00f, 1.00f } },
        { "gray",    { 0.45f, 0.48f, 0.52f } },
        { "grey",    { 0.45f, 0.48f, 0.52f } },
        { "slate",   { 0.30f, 0.35f, 0.42f } },
        { "sand",    { 0.60f, 0.56f, 0.48f } },
        { "black",   { 0.04f, 0.04f, 0.04f } },
    };
    for (size_t i = 0; i < sizeof(named) / sizeof(named[0]); i++) {
        if (!cm_stricmp(text, named[i].name)) {
            out_rgb[0] = named[i].rgb[0];
            out_rgb[1] = named[i].rgb[1];
            out_rgb[2] = named[i].rgb[2];
            return true;
        }
    }

    if (text[0] == '#') {
        size_t len = strlen(text + 1);
        if (len == 6) {
            int n[6];
            for (int i = 0; i < 6; i++) {
                n[i] = cm_hex_nibble(text[1 + i]);
                if (n[i] < 0) return false;
            }
            out_rgb[0] = ((n[0] << 4) | n[1]) / 255.0f;
            out_rgb[1] = ((n[2] << 4) | n[3]) / 255.0f;
            out_rgb[2] = ((n[4] << 4) | n[5]) / 255.0f;
            return true;
        }
        if (len == 3) {
            int n[3];
            for (int i = 0; i < 3; i++) {
                n[i] = cm_hex_nibble(text[1 + i]);
                if (n[i] < 0) return false;
            }
            out_rgb[0] = (n[0] * 17) / 255.0f;
            out_rgb[1] = (n[1] * 17) / 255.0f;
            out_rgb[2] = (n[2] * 17) / 255.0f;
            return true;
        }
        return false;
    }

    float r = 0.0f, g = 0.0f, b = 0.0f;
    if (sscanf(text, "%f %f %f", &r, &g, &b) == 3) {
        if (r > 1.0f || g > 1.0f || b > 1.0f) {
            r /= 255.0f;
            g /= 255.0f;
            b /= 255.0f;
        }
        out_rgb[0] = cm_clampf(r, 0.0f, 1.0f);
        out_rgb[1] = cm_clampf(g, 0.0f, 1.0f);
        out_rgb[2] = cm_clampf(b, 0.0f, 1.0f);
        return true;
    }
    return false;
}

/* =========================================================================
 * Q2MP-04: Strafe / CGaz / Q2 Snapzone Math
 * ========================================================================= */

void CompMP_ComputeStrafeHud(const float vel[3], float view_yaw_deg,
                             float forwardmove, float sidemove,
                             bool grounded, float max_speed,
                             float accel, float frametime,
                             comp_strafe_hud_t *state)
{
    if (!state || !vel)
        return;

    const float vx = vel[0];
    const float vy = vel[1];
    const float speed = sqrtf(vx * vx + vy * vy);

    if (state->grounded && !grounded) {
        state->pre_speed_xy = speed;
    }
    if (speed > state->peak_speed_xy) {
        state->peak_speed_xy = speed;
    } else if (grounded && speed < 5.0f) {
        state->peak_speed_xy = speed;
    }

    state->speed_xy = speed;
    state->grounded = grounded;

    float v_yaw = (speed > 1.0f) ? (atan2f(vy, vx) * (180.0f / (float)M_PI)) : view_yaw_deg;
    state->vel_yaw_deg = cm_wrap_deg(v_yaw);

    float wish_rel_deg = 0.0f;
    bool has_input = (fabsf(forwardmove) > 1.0f || fabsf(sidemove) > 1.0f);
    if (has_input) {
        /* Q2 convention: +forward along view_yaw, +sidemove to the right (-90 deg yaw). */
        wish_rel_deg = atan2f(-sidemove, forwardmove) * (180.0f / (float)M_PI);
    }
    float wish_yaw = cm_wrap_deg(view_yaw_deg + wish_rel_deg);
    state->wish_yaw_deg = wish_yaw;

    float v_max = (max_speed > 1.0f) ? max_speed : 300.0f;
    float dt = cm_clampf(frametime, 0.001f, 0.1f);
    float a = (accel > 0.1f) ? accel : 1.0f;
    float add_speed = a * v_max * dt;

    /* Standard id Tech 2/3 CGaz optimal angle:
     * min angle: cos(theta_min) = v_max / speed
     * opt angle: cos(theta_opt) = (v_max - add_speed) / speed */
    float cos_min = (speed > v_max) ? (v_max / speed) : 1.0f;
    float cos_opt = (speed > 1.0f) ? cm_clampf((v_max - add_speed) / speed, -1.0f, 1.0f) : 0.0f;
    state->min_angle_deg = acosf(cm_clampf(cos_min, -1.0f, 1.0f)) * (180.0f / (float)M_PI);
    state->opt_angle_deg = acosf(cos_opt) * (180.0f / (float)M_PI);
    state->max_angle_deg = 90.0f;

    float cur_delta = cm_wrap_deg(wish_yaw - state->vel_yaw_deg);
    state->cur_angle_deg = cur_delta;

    float abs_delta = fabsf(cur_delta);
    if (has_input && speed > 1.0f && abs_delta >= state->min_angle_deg && abs_delta < 90.0f) {
        float cos_cur = cosf(abs_delta * ((float)M_PI / 180.0f));
        float proj = speed * cos_cur;
        float add = v_max - proj;
        if (add > add_speed) add = add_speed;
        if (add > 0.0f) {
            float new_speed = sqrtf(speed * speed + add * add + 2.0f * speed * add * cos_cur);
            float opt_cos = cosf(state->opt_angle_deg * ((float)M_PI / 180.0f));
            float opt_new = sqrtf(speed * speed + add_speed * add_speed + 2.0f * speed * add_speed * opt_cos);
            float gain = new_speed - speed;
            float opt_gain = opt_new - speed;
            state->accelerating = gain > 0.001f;
            state->accel_ratio = (opt_gain > 0.001f) ? cm_clampf(gain / opt_gain, 0.0f, 1.0f) : 0.0f;
        } else {
            state->accelerating = false;
            state->accel_ratio = 0.0f;
        }
    } else {
        state->accelerating = false;
        state->accel_ratio = 0.0f;
    }

    /* Q2 1/8th-unit quantized snap zones sit near 45-degree multiples of world axes. */
    float snapped = floorf((wish_yaw + 22.5f) / 45.0f) * 45.0f;
    state->snap_zone_yaw_deg = cm_wrap_deg(snapped);
    state->in_snap_zone = has_input && (fabsf(cm_wrap_deg(wish_yaw - state->snap_zone_yaw_deg)) <= 7.5f);
}

/* =========================================================================
 * Q2MP-04: Damage-Scaled Hitsounds & Procedural Tone Synthesis
 * ========================================================================= */

float CompMP_ComputeHitsoundPitch(int damage, float min_pitch, float max_pitch)
{
    if (min_pitch < 0.25f) min_pitch = 0.25f;
    if (max_pitch > 2.5f)  max_pitch = 2.5f;
    if (min_pitch > max_pitch) {
        float tmp = min_pitch;
        min_pitch = max_pitch;
        max_pitch = tmp;
    }
    if (damage <= 0)
        return (min_pitch + max_pitch) * 0.5f;

    /* Quake Live convention: light ticks (<=15 dmg) -> high pitch,
     * heavy rail/rocket hits (>=100 dmg) -> low bassy pitch. */
    float t = cm_clampf((float)(damage - 15) / 85.0f, 0.0f, 1.0f);
    return max_pitch + (min_pitch - max_pitch) * t;
}

size_t CompMP_SynthesizeTonePCM(int kind, int sample_rate,
                                int16_t *out_samples, size_t max_samples)
{
    if (!out_samples || max_samples == 0 || sample_rate < 8000)
        return 0;

    const float dur_sec = (kind == 1) ? 0.14f : 0.065f;
    size_t count = (size_t)((float)sample_rate * dur_sec);
    if (count > max_samples)
        count = max_samples;

    for (size_t i = 0; i < count; i++) {
        float t = (float)i / (float)sample_rate;
        float env = expf(-t * ((kind == 1) ? 22.0f : 48.0f));
        float attack = (t < 0.003f) ? (t / 0.003f) : 1.0f;
        float s = 0.0f;
        if (kind == 1) {
            /* Kill chime: crisp two-note ascending interval (880 Hz -> 1320 Hz). */
            float freq = (t < 0.055f) ? 880.0f : 1318.5f;
            float env2 = (t < 0.055f) ? expf(-t * 28.0f) : expf(-(t - 0.055f) * 26.0f);
            s = (sinf(2.0f * (float)M_PI * freq * t) * 0.72f +
                 sinf(2.0f * (float)M_PI * freq * 2.0f * t) * 0.22f) * env2 * attack;
        } else {
            /* Hit tick: punchy short bell/blip around 980 Hz + harmonic click. */
            s = (sinf(2.0f * (float)M_PI * 980.0f * t) * 0.75f +
                 sinf(2.0f * (float)M_PI * 1960.0f * t) * 0.25f) * env * attack;
        }
        int val = (int)(s * 22000.0f);
        if (val > 32767) val = 32767;
        if (val < -32768) val = -32768;
        out_samples[i] = (int16_t)val;
    }
    return count;
}

/* =========================================================================
 * Q2MP-04: Per-Weapon Overrides & Native +zoom
 * ========================================================================= */

void CompMP_WeaponCfgInit(comp_weapon_cfg_table_t *tbl)
{
    if (tbl)
        memset(tbl, 0, sizeof(*tbl));
}

const char *CompMP_NormalizeWeaponName(const char *raw, char *buf, size_t buf_size)
{
    if (!buf || buf_size == 0)
        return "";
    buf[0] = '\0';
    if (!raw || !raw[0])
        return buf;

    /* Accept weapon model paths ("models/weapons/v_rail/tris.md2"), display names, or shorthands. */
    static const struct {
        const char *token;
        const char *canon;
    } aliases[] = {
        { "v_rail",      "railgun" },
        { "railgun",     "railgun" },
        { "rail",        "railgun" },
        { "rg",          "railgun" },
        { "v_rocket",    "rocket" },
        { "rocket",      "rocket" },
        { "rl",          "rocket" },
        { "v_shotg2",    "ssg" },
        { "supershotgun","ssg" },
        { "ssg",         "ssg" },
        { "v_shotg",     "shotgun" },
        { "shotgun",     "shotgun" },
        { "sg",          "shotgun" },
        { "v_chain",     "chaingun" },
        { "chaingun",    "chaingun" },
        { "cg",          "chaingun" },
        { "v_machn",     "machinegun" },
        { "machinegun",  "machinegun" },
        { "mg",          "machinegun" },
        { "v_hyperb",    "hyperblaster" },
        { "hyperblaster","hyperblaster" },
        { "hb",          "hyperblaster" },
        { "v_launch",    "grenade" },
        { "grenade",     "grenade" },
        { "gl",          "grenade" },
        { "v_bfg",       "bfg" },
        { "bfg",         "bfg" },
        { "v_blast",     "blaster" },
        { "blaster",     "blaster" },
    };

    for (size_t i = 0; i < sizeof(aliases) / sizeof(aliases[0]); i++) {
        if (cm_stristr(raw, aliases[i].token)) {
            cm_strlcpy(buf, aliases[i].canon, buf_size);
            return buf;
        }
    }

    size_t j = 0;
    for (const char *p = raw; *p && j + 1 < buf_size; p++) {
        if (isalnum((unsigned char)*p) || *p == '_' || *p == '-')
            buf[j++] = (char)tolower((unsigned char)*p);
    }
    buf[j] = '\0';
    return buf;
}

bool CompMP_WeaponCfgSet(comp_weapon_cfg_table_t *tbl, const char *weapon,
                         const char *param, const char *value)
{
    if (!tbl || !weapon || !param || !value)
        return false;

    char canon[32];
    CompMP_NormalizeWeaponName(weapon, canon, sizeof(canon));
    if (!canon[0])
        return false;

    comp_weapon_cfg_t *slot = NULL;
    for (int i = 0; i < tbl->count; i++) {
        if (!cm_stricmp(tbl->entries[i].weapon, canon)) {
            slot = &tbl->entries[i];
            break;
        }
    }
    if (!slot) {
        if (tbl->count >= COMP_MAX_WEAPON_CFGS)
            return false;
        slot = &tbl->entries[tbl->count++];
        memset(slot, 0, sizeof(*slot));
        cm_strlcpy(slot->weapon, canon, sizeof(slot->weapon));
    }

    if (!cm_stricmp(param, "fov")) {
        float v = (float)atof(value);
        if (v <= 0.0f) {
            slot->has_fov = false;
        } else {
            slot->has_fov = true;
            slot->fov = cm_clampf(v, 30.0f, 160.0f);
        }
        return true;
    }
    if (!cm_stricmp(param, "sens") || !cm_stricmp(param, "sensitivity")) {
        float v = (float)atof(value);
        if (v <= 0.0f) {
            slot->has_sens = false;
        } else {
            slot->has_sens = true;
            slot->sens_scale = cm_clampf(v, 0.05f, 10.0f);
        }
        return true;
    }
    if (!cm_stricmp(param, "crosshair")) {
        int v = atoi(value);
        if (v < 0) {
            slot->has_crosshair = false;
        } else {
            slot->has_crosshair = true;
            slot->crosshair_style = (v > 5) ? 5 : v;
        }
        return true;
    }
    if (!cm_stricmp(param, "chcolor") || !cm_stricmp(param, "color")) {
        if (!value[0] || !cm_stricmp(value, "default") || !cm_stricmp(value, "clear")) {
            slot->has_chcolor = false;
            slot->chcolor[0] = '\0';
            return true;
        }
        float rgb[3];
        if (!CompMP_ParseColorRGB(value, rgb))
            return false;
        slot->has_chcolor = true;
        cm_strlcpy(slot->chcolor, value, sizeof(slot->chcolor));
        return true;
    }
    if (!cm_stricmp(param, "chsize") || !cm_stricmp(param, "size")) {
        float v = (float)atof(value);
        if (v <= 0.0f) {
            slot->has_chsize = false;
        } else {
            slot->has_chsize = true;
            slot->chsize = cm_clampf(v, 0.25f, 4.0f);
        }
        return true;
    }
    if (!cm_stricmp(param, "gun") || !cm_stricmp(param, "cl_gun")) {
        int v = atoi(value);
        if (v < 0) {
            slot->has_gun = false;
        } else {
            slot->has_gun = true;
            slot->cl_gun = (v > 3) ? 3 : v;
        }
        return true;
    }
    if (!cm_stricmp(param, "gunalpha") || !cm_stricmp(param, "alpha")) {
        float v = (float)atof(value);
        if (v < 0.0f) {
            slot->has_gunalpha = false;
        } else {
            slot->has_gunalpha = true;
            slot->gunalpha = cm_clampf(v, 0.0f, 1.0f);
        }
        return true;
    }
    return false;
}

bool CompMP_WeaponCfgClear(comp_weapon_cfg_table_t *tbl, const char *weapon)
{
    if (!tbl)
        return false;
    if (!weapon || !weapon[0] || !cm_stricmp(weapon, "all")) {
        tbl->count = 0;
        return true;
    }
    char canon[32];
    CompMP_NormalizeWeaponName(weapon, canon, sizeof(canon));
    for (int i = 0; i < tbl->count; i++) {
        if (!cm_stricmp(tbl->entries[i].weapon, canon)) {
            tbl->entries[i] = tbl->entries[--tbl->count];
            return true;
        }
    }
    return false;
}

const comp_weapon_cfg_t *CompMP_WeaponCfgFind(const comp_weapon_cfg_table_t *tbl,
                                              const char *weapon_or_model)
{
    if (!tbl || !weapon_or_model || !weapon_or_model[0])
        return NULL;
    char canon[32];
    CompMP_NormalizeWeaponName(weapon_or_model, canon, sizeof(canon));
    if (!canon[0])
        return NULL;
    for (int i = 0; i < tbl->count; i++) {
        if (!cm_stricmp(tbl->entries[i].weapon, canon))
            return &tbl->entries[i];
    }
    return NULL;
}

void CompMP_ZoomUpdate(comp_zoom_state_t *z, float frametime_sec, float zoom_time_sec)
{
    if (!z)
        return;
    bool active = z->held || z->toggled;
    float target = active ? 1.0f : 0.0f;
    if (zoom_time_sec <= 0.001f || frametime_sec <= 0.0f) {
        z->frac = target;
        return;
    }
    float step = frametime_sec / zoom_time_sec;
    if (z->frac < target) {
        z->frac += step;
        if (z->frac > target) z->frac = target;
    } else if (z->frac > target) {
        z->frac -= step;
        if (z->frac < target) z->frac = target;
    }
}

float CompMP_ZoomEffectiveFov(const comp_zoom_state_t *z, float base_fov, float zoom_fov)
{
    if (!z || z->frac <= 0.0001f)
        return base_fov;
    float clamped_zoom = cm_clampf(zoom_fov, 15.0f, 120.0f);
    return base_fov + (clamped_zoom - base_fov) * cm_clampf(z->frac, 0.0f, 1.0f);
}

float CompMP_ZoomSensScale(const comp_zoom_state_t *z, float base_fov,
                           float zoom_fov, float zoom_sens)
{
    if (!z || z->frac <= 0.0001f)
        return 1.0f;
    float target_scale = 1.0f;
    if (zoom_sens > 0.001f) {
        target_scale = cm_clampf(zoom_sens, 0.05f, 4.0f);
    } else if (base_fov > 1.0f) {
        /* Auto tan-based visual-angle scaling when cl_zoomsens == 0. */
        float eff = CompMP_ZoomEffectiveFov(z, base_fov, zoom_fov);
        float t_base = tanf(base_fov * 0.5f * ((float)M_PI / 180.0f));
        float t_eff  = tanf(eff * 0.5f * ((float)M_PI / 180.0f));
        if (t_base > 0.001f)
            return cm_clampf(t_eff / t_base, 0.05f, 2.0f);
    }
    return 1.0f + (target_scale - 1.0f) * cm_clampf(z->frac, 0.0f, 1.0f);
}

/* =========================================================================
 * Q2MP-04: Killfeed / Obituary Parsing
 * ========================================================================= */

static void cm_strip_colors(const char *src, char *dst, size_t dst_size)
{
    size_t j = 0;
    for (size_t i = 0; src && src[i] && j + 1 < dst_size; i++) {
        unsigned char c = (unsigned char)src[i];
        if (c == '^' && src[i + 1] && ((src[i + 1] >= '0' && src[i + 1] <= '9') || src[i + 1] == '^')) {
            if (src[i + 1] == '^')
                dst[j++] = '^';
            i++;
            continue;
        }
        c &= 0x7fu;
        if (c == '\r' || c == '\n')
            break;
        if (c >= 32 && c < 127)
            dst[j++] = (char)c;
    }
    dst[j] = '\0';
}

bool CompMP_ParseObituaryLine(const char *line, const char *local_name,
                              comp_killfeed_entry_t *out)
{
    if (!line || !out)
        return false;
    memset(out, 0, sizeof(*out));

    char clean[192];
    cm_strip_colors(line, clean, sizeof(clean));
    if (strlen(clean) < 6)
        return false;

    /* Ignore chat lines ("name: message") and system prefixes. */
    if (strstr(clean, ": ") != NULL)
        return false;

    static const struct {
        const char *phrase;
        const char *weapon;
    } patterns[] = {
        { " was railed by ",                "RAIL" },
        { " ate ",                          "RL"   },
        { " almost dodged ",                "RL"   },
        { " was gunned down by ",           "SSG"  },
        { " was blown away by ",            "SSG"  },
        { " was machinegunned by ",         "MG"   },
        { " was cut in half by ",           "CG"   },
        { " was popped by ",                "GL"   },
        { " was shredded by ",              "GL"   },
        { " caught ",                       "HG"   },
        { " didn't see ",                   "HG"   },
        { " feels ",                        "HG"   },
        { " was melted by ",                "HB"   },
        { " saw the pretty lights from ",   "BFG"  },
        { " was disintegrated by ",         "BFG"  },
        { " couldn't hide from ",           "BFG"  },
        { " was blasted by ",               "BLST" },
        { " tried to invade ",              "TELE" },
        { " was killed by ",                "FRAG" },
    };

    for (size_t i = 0; i < sizeof(patterns) / sizeof(patterns[0]); i++) {
        const char *pos = strstr(clean, patterns[i].phrase);
        if (!pos || pos == clean)
            continue;

        size_t vlen = (size_t)(pos - clean);
        if (vlen >= sizeof(out->victim))
            vlen = sizeof(out->victim) - 1;
        memcpy(out->victim, clean, vlen);
        out->victim[vlen] = '\0';

        const char *after = pos + strlen(patterns[i].phrase);
        char killer[64];
        cm_strlcpy(killer, after, sizeof(killer));

        /* Trim Q2 possessives ("'s rocket", "'s BFG", trailing period). */
        char *poss = strstr(killer, "'s ");
        if (poss)
            *poss = '\0';
        size_t klen = strlen(killer);
        while (klen > 0 && (killer[klen - 1] == '.' || killer[klen - 1] == '!' || killer[klen - 1] == ' '))
            killer[--klen] = '\0';

        cm_strlcpy(out->attacker, killer, sizeof(out->attacker));
        cm_strlcpy(out->weapon, patterns[i].weapon, sizeof(out->weapon));
        cm_strlcpy(out->raw, clean, sizeof(out->raw));
        out->is_suicide = false;
        if (local_name && local_name[0]) {
            out->local_involved = (!cm_stricmp(out->attacker, local_name) ||
                                   !cm_stricmp(out->victim, local_name));
        }
        return out->victim[0] && out->attacker[0];
    }

    static const char *suicides[] = {
        " suicides.", " cratered.", " sank like a rock.", " melted.",
        " does a back flip into the lava.", " blew up.", " blew himself up.",
        " blew herself up.", " killed himself.", " killed herself.",
        " tripped on ", " tried to put the pin back in."
    };
    for (size_t i = 0; i < sizeof(suicides) / sizeof(suicides[0]); i++) {
        const char *pos = strstr(clean, suicides[i]);
        if (!pos || pos == clean)
            continue;
        size_t vlen = (size_t)(pos - clean);
        if (vlen >= sizeof(out->victim))
            vlen = sizeof(out->victim) - 1;
        memcpy(out->victim, clean, vlen);
        out->victim[vlen] = '\0';
        cm_strlcpy(out->weapon, "SELF", sizeof(out->weapon));
        cm_strlcpy(out->raw, clean, sizeof(out->raw));
        out->is_suicide = true;
        if (local_name && local_name[0])
            out->local_involved = !cm_stricmp(out->victim, local_name);
        return out->victim[0] != '\0';
    }

    return false;
}

void CompMP_KillfeedPush(comp_killfeed_t *kf, const comp_killfeed_entry_t *entry,
                         unsigned now_ms)
{
    if (!kf || !entry)
        return;
    if (kf->count >= COMP_KILLFEED_MAX) {
        memmove(&kf->items[0], &kf->items[1],
                (COMP_KILLFEED_MAX - 1) * sizeof(kf->items[0]));
        kf->count = COMP_KILLFEED_MAX - 1;
    }
    kf->items[kf->count] = *entry;
    kf->items[kf->count].timestamp_ms = now_ms;
    kf->count++;
}

/* =========================================================================
 * Q2MP-06: Templated Auto-Record, Bookmarks & Offline Practice Timers
 * ========================================================================= */

static void cm_append_sanitized(char *out, size_t out_size, size_t *pos, const char *s)
{
    if (!s || !out || !pos)
        return;
    for (const char *p = s; *p && *pos + 1 < out_size; p++) {
        unsigned char c = (unsigned char)*p;
        if (isalnum(c) || c == '-' || c == '_') {
            out[(*pos)++] = (char)c;
        } else if (c == '.' || c == ':' || c == ' ') {
            if (*pos > 0 && out[*pos - 1] != '_')
                out[(*pos)++] = '_';
        }
    }
    out[*pos] = '\0';
}

size_t CompMP_FormatAutoRecordName(const char *tmpl,
                                   const char *map, const char *server,
                                   const char *pov, const char *mod,
                                   int year, int mon, int day,
                                   int hour, int min, int sec,
                                   char *out, size_t out_size)
{
    if (!out || out_size == 0)
        return 0;
    out[0] = '\0';

    const char *fmt = (tmpl && tmpl[0]) ? tmpl : "auto_{map}_{date}_{time}";
    char date_buf[16];
    char time_buf[16];
    snprintf(date_buf, sizeof(date_buf), "%04d%02d%02d", year, mon, day);
    snprintf(time_buf, sizeof(time_buf), "%02d%02d%02d", hour, min, sec);

    size_t pos = 0;
    for (const char *p = fmt; *p && pos + 1 < out_size; ) {
        if (*p == '%') {
            char tmp[16];
            if (p[1] == 'Y') {
                snprintf(tmp, sizeof(tmp), "%04d", year);
                cm_append_sanitized(out, out_size, &pos, tmp);
                p += 2; continue;
            }
            if (p[1] == 'm' && strncmp(p + 1, "map", 3) != 0 && strncmp(p + 1, "mod", 3) != 0) {
                snprintf(tmp, sizeof(tmp), "%02d", mon);
                cm_append_sanitized(out, out_size, &pos, tmp);
                p += 2; continue;
            }
            if (p[1] == 'd') {
                snprintf(tmp, sizeof(tmp), "%02d", day);
                cm_append_sanitized(out, out_size, &pos, tmp);
                p += 2; continue;
            }
            if (p[1] == 'H') {
                snprintf(tmp, sizeof(tmp), "%02d", hour);
                cm_append_sanitized(out, out_size, &pos, tmp);
                p += 2; continue;
            }
            if (p[1] == 'M') {
                snprintf(tmp, sizeof(tmp), "%02d", min);
                cm_append_sanitized(out, out_size, &pos, tmp);
                p += 2; continue;
            }
            if (p[1] == 'S') {
                snprintf(tmp, sizeof(tmp), "%02d", sec);
                cm_append_sanitized(out, out_size, &pos, tmp);
                p += 2; continue;
            }
            if (strncmp(p + 1, "map", 3) == 0) {
                cm_append_sanitized(out, out_size, &pos, (map && map[0]) ? map : "unknown");
                p += 4; continue;
            }
            if (strncmp(p + 1, "server", 6) == 0) {
                cm_append_sanitized(out, out_size, &pos, (server && server[0]) ? server : "local");
                p += 7; continue;
            }
            if (strncmp(p + 1, "pov", 3) == 0) {
                cm_append_sanitized(out, out_size, &pos, (pov && pov[0]) ? pov : "player");
                p += 4; continue;
            }
            if (strncmp(p + 1, "mod", 3) == 0) {
                cm_append_sanitized(out, out_size, &pos, (mod && mod[0]) ? mod : "baseq2");
                p += 4; continue;
            }
        }
        if (*p == '{') {
            const char *end = strchr(p + 1, '}');
            if (end) {
                size_t tok_len = (size_t)(end - (p + 1));
                char tok[32];
                if (tok_len < sizeof(tok)) {
                    memcpy(tok, p + 1, tok_len);
                    tok[tok_len] = '\0';
                    if (!cm_stricmp(tok, "date"))
                        cm_append_sanitized(out, out_size, &pos, date_buf);
                    else if (!cm_stricmp(tok, "time"))
                        cm_append_sanitized(out, out_size, &pos, time_buf);
                    else if (!cm_stricmp(tok, "map"))
                        cm_append_sanitized(out, out_size, &pos, (map && map[0]) ? map : "unknown");
                    else if (!cm_stricmp(tok, "server"))
                        cm_append_sanitized(out, out_size, &pos, (server && server[0]) ? server : "local");
                    else if (!cm_stricmp(tok, "pov") || !cm_stricmp(tok, "player"))
                        cm_append_sanitized(out, out_size, &pos, (pov && pov[0]) ? pov : "player");
                    else if (!cm_stricmp(tok, "mod") || !cm_stricmp(tok, "game"))
                        cm_append_sanitized(out, out_size, &pos, (mod && mod[0]) ? mod : "baseq2");
                    p = end + 1;
                    continue;
                }
            }
        }
        unsigned char c = (unsigned char)*p++;
        if (isalnum(c) || c == '-' || c == '_')
            out[pos++] = (char)c;
    }
    out[pos] = '\0';
    if (pos == 0) {
        int n = snprintf(out, out_size, "auto_%s_%s", date_buf, time_buf);
        pos = (n > 0 && (size_t)n < out_size) ? (size_t)n : 0;
    }
    return pos;
}

bool CompMP_BookmarkAdd(comp_demo_bookmarks_t *bm, int frame, float percent,
                        const char *label)
{
    if (!bm || frame < 0 || bm->count >= COMP_MAX_DEMO_BOOKMARKS)
        return false;

    for (int i = 0; i < bm->count; i++) {
        if (bm->items[i].frame == frame) {
            if (label && label[0])
                cm_strlcpy(bm->items[i].label, label, sizeof(bm->items[i].label));
            return true;
        }
    }

    int idx = bm->count;
    while (idx > 0 && bm->items[idx - 1].frame > frame) {
        bm->items[idx] = bm->items[idx - 1];
        idx--;
    }
    bm->items[idx].frame = frame;
    bm->items[idx].percent = cm_clampf(percent, 0.0f, 100.0f);
    if (label && label[0]) {
        cm_strlcpy(bm->items[idx].label, label, sizeof(bm->items[idx].label));
    } else {
        snprintf(bm->items[idx].label, sizeof(bm->items[idx].label), "Mark #%d", bm->count + 1);
    }
    bm->count++;
    return true;
}

int CompMP_BookmarkNext(const comp_demo_bookmarks_t *bm, int current_frame)
{
    if (!bm || bm->count <= 0)
        return -1;
    for (int i = 0; i < bm->count; i++) {
        if (bm->items[i].frame > current_frame)
            return bm->items[i].frame;
    }
    return bm->items[0].frame;
}

int CompMP_BookmarkPrev(const comp_demo_bookmarks_t *bm, int current_frame)
{
    if (!bm || bm->count <= 0)
        return -1;
    for (int i = bm->count - 1; i >= 0; i--) {
        if (bm->items[i].frame < current_frame)
            return bm->items[i].frame;
    }
    return bm->items[bm->count - 1].frame;
}

void CompMP_BookmarkClear(comp_demo_bookmarks_t *bm)
{
    if (bm)
        bm->count = 0;
}

size_t CompMP_BookmarksSerialize(const comp_demo_bookmarks_t *bm, char *out, size_t out_size)
{
    if (!bm || !out || out_size == 0)
        return 0;
    size_t pos = 0;
    out[0] = '\0';
    for (int i = 0; i < bm->count; i++) {
        char safe_lbl[48];
        size_t j = 0;
        for (const char *p = bm->items[i].label; *p && j + 1 < sizeof(safe_lbl); p++) {
            unsigned char c = (unsigned char)*p;
            if (c >= 32 && c < 127 && c != '\r' && c != '\n')
                safe_lbl[j++] = (char)c;
        }
        safe_lbl[j] = '\0';
        int n = snprintf(out + pos, out_size - pos, "%d %.2f %s\n",
                         bm->items[i].frame, bm->items[i].percent,
                         safe_lbl[0] ? safe_lbl : "Mark");
        if (n <= 0 || (size_t)n >= out_size - pos)
            break;
        pos += (size_t)n;
    }
    return pos;
}

int CompMP_BookmarksDeserialize(comp_demo_bookmarks_t *bm, const char *text)
{
    if (!bm || !text)
        return 0;
    CompMP_BookmarkClear(bm);
    const char *p = text;
    while (*p) {
        const char *eol = strchr(p, '\n');
        size_t len = eol ? (size_t)(eol - p) : strlen(p);
        char line[128];
        if (len >= sizeof(line))
            len = sizeof(line) - 1;
        memcpy(line, p, len);
        line[len] = '\0';
        if (len > 0 && line[len - 1] == '\r')
            line[len - 1] = '\0';

        int frame = -1;
        float pct = 0.0f;
        int consumed = 0;
        if (sscanf(line, "%d %f %n", &frame, &pct, &consumed) >= 2 && frame >= 0) {
            const char *lbl = (consumed > 0 && (size_t)consumed < len) ? (line + consumed) : "";
            CompMP_BookmarkAdd(bm, frame, pct, lbl);
        }
        if (!eol)
            break;
        p = eol + 1;
    }
    return bm->count;
}

/* =========================================================================
 * Combat Telemetry, Floating Damage Popups, Net Telemetry & Team Macros
 * ========================================================================= */

void CompMP_StatsReset(comp_match_stats_t *st)
{
    if (st)
        memset(st, 0, sizeof(*st));
}

void CompMP_StatsRecordHit(comp_match_stats_t *st, int damage, unsigned now_ms)
{
    if (!st || damage <= 0)
        return;
    if (damage > 10000)
        damage = 10000;
    st->total_damage += damage;
    st->hits++;

    if (now_ms >= st->burst_time_ms && (now_ms - st->burst_time_ms) <= 550u) {
        st->burst_damage += damage;
    } else {
        st->burst_damage = damage;
    }
    st->burst_time_ms = now_ms;

    if (st->popup_count >= COMP_DMG_POPUP_MAX) {
        memmove(&st->popups[0], &st->popups[1],
                (COMP_DMG_POPUP_MAX - 1) * sizeof(st->popups[0]));
        st->popup_count = COMP_DMG_POPUP_MAX - 1;
    }
    st->popups[st->popup_count].damage = damage;
    st->popups[st->popup_count].timestamp_ms = now_ms;
    st->popups[st->popup_count].is_kill = false;
    st->popup_count++;
}

static void cm_stats_add_weapon_frag(comp_match_stats_t *st, const char *weapon)
{
    if (!st || !weapon || !weapon[0])
        return;
    for (int i = 0; i < st->weap_count; i++) {
        if (!cm_stricmp(st->weap_frags[i].weapon, weapon)) {
            st->weap_frags[i].frags++;
            return;
        }
    }
    if (st->weap_count < COMP_WEAPON_STATS_MAX) {
        comp_weap_stat_t *w = &st->weap_frags[st->weap_count++];
        cm_strlcpy(w->weapon, weapon, sizeof(w->weapon));
        w->frags = 1;
    }
}

bool CompMP_StatsRecordKillEvent(comp_match_stats_t *st,
                                 const comp_killfeed_entry_t *entry,
                                 const char *local_name,
                                 unsigned now_ms)
{
    if (!st || !entry || !local_name || !local_name[0])
        return false;

    if (entry->is_suicide) {
        if (!cm_stricmp(entry->victim, local_name)) {
            st->suicides++;
            st->deaths++;
            st->current_streak = 0;
        }
        return false;
    }

    bool highlight = false;
    if (!cm_stricmp(entry->attacker, local_name)) {
        st->frags++;
        st->current_streak++;
        if (st->current_streak > st->best_streak)
            st->best_streak = st->current_streak;
        if (st->last_frag_ms > 0 && now_ms >= st->last_frag_ms &&
            (now_ms - st->last_frag_ms) <= 4000u) {
            st->multikill_count++;
            highlight = true;
        }
        if (st->current_streak >= 3 && (st->current_streak == 3 || st->current_streak == 5 || (st->current_streak % 5) == 0)) {
            highlight = true;
        }
        st->last_frag_ms = now_ms;
        cm_stats_add_weapon_frag(st, entry->weapon);
        if (st->popup_count > 0 && now_ms - st->popups[st->popup_count - 1].timestamp_ms < 250u) {
            st->popups[st->popup_count - 1].is_kill = true;
        }
    } else if (!cm_stricmp(entry->victim, local_name)) {
        st->deaths++;
        st->current_streak = 0;
    }
    return highlight;
}

float CompMP_StatsKD(const comp_match_stats_t *st)
{
    if (!st)
        return 0.0f;
    if (st->deaths <= 0)
        return (float)st->frags;
    return (float)st->frags / (float)st->deaths;
}

void CompMP_NetTelemetryReset(comp_net_telemetry_t *nt)
{
    if (nt)
        memset(nt, 0, sizeof(*nt));
}

void CompMP_NetTelemetryPush(comp_net_telemetry_t *nt, int ping_ms, bool dropped, int server_hz)
{
    if (!nt)
        return;
    if (ping_ms < 0) ping_ms = 0;
    if (ping_ms > 999) ping_ms = 999;

    nt->pings[nt->head] = ping_ms;
    nt->dropped[nt->head] = dropped ? 1u : 0u;
    nt->head = (nt->head + 1) % COMP_NET_SAMPLE_MAX;
    if (nt->count < COMP_NET_SAMPLE_MAX)
        nt->count++;

    int valid_pings = 0;
    int sum_ping = 0;
    int drop_cnt = 0;
    int jit_sum = 0;
    int jit_cnt = 0;
    int prev_ping = -1;

    int oldest = (nt->head + COMP_NET_SAMPLE_MAX - nt->count) % COMP_NET_SAMPLE_MAX;
    for (int i = 0; i < nt->count; i++) {
        int idx = (oldest + i) % COMP_NET_SAMPLE_MAX;
        if (nt->dropped[idx]) {
            drop_cnt++;
        } else {
            int p = nt->pings[idx];
            sum_ping += p;
            valid_pings++;
            if (prev_ping >= 0) {
                int diff = p - prev_ping;
                if (diff < 0) diff = -diff;
                jit_sum += diff;
                jit_cnt++;
            }
            prev_ping = p;
        }
    }

    nt->ping_ms = (valid_pings > 0) ? (sum_ping / valid_pings) : ping_ms;
    nt->jitter_ms = (jit_cnt > 0) ? (jit_sum / jit_cnt) : 0;
    nt->loss_pct = (nt->count > 0) ? ((drop_cnt * 100 + nt->count / 2) / nt->count) : 0;
    if (server_hz > 0)
        nt->server_hz = server_hz;
}

static void cm_append_raw(char *out, size_t out_size, size_t *pos, const char *s)
{
    if (!out || !pos || !s)
        return;
    while (*s && *pos + 1 < out_size) {
        unsigned char c = (unsigned char)*s++;
        if (c == '\r' || c == '\n' || c == ';')
            continue;
        out[(*pos)++] = (char)c;
    }
    out[*pos] = '\0';
}

size_t CompMP_ExpandTeamMacros(const char *input, const comp_team_macro_ctx_t *ctx,
                               char *out, size_t out_size)
{
    if (!out || out_size == 0)
        return 0;
    out[0] = '\0';
    if (!input)
        return 0;

    size_t pos = 0;
    for (const char *p = input; *p && pos + 1 < out_size; ) {
        if (*p == '%' && p[1] && ctx) {
            char code = (char)tolower((unsigned char)p[1]);
            char tmp[32];
            if (code == '%') {
                out[pos++] = '%';
                out[pos] = '\0';
                p += 2;
                continue;
            }
            if (code == 'h') {
                snprintf(tmp, sizeof(tmp), "%d", ctx->health);
                cm_append_raw(out, out_size, &pos, tmp);
                p += 2;
                continue;
            }
            if (code == 'a') {
                snprintf(tmp, sizeof(tmp), "%d", ctx->armor);
                cm_append_raw(out, out_size, &pos, tmp);
                p += 2;
                continue;
            }
            if (code == 'w') {
                cm_append_raw(out, out_size, &pos, (ctx->weapon && ctx->weapon[0]) ? ctx->weapon : "none");
                p += 2;
                continue;
            }
            if (code == 'l') {
                cm_append_raw(out, out_size, &pos, (ctx->location && ctx->location[0]) ? ctx->location : "somewhere");
                p += 2;
                continue;
            }
            if (code == 't') {
                cm_append_raw(out, out_size, &pos, (ctx->timer && ctx->timer[0]) ? ctx->timer : "0:00");
                p += 2;
                continue;
            }
            if (code == 'p') {
                cm_append_raw(out, out_size, &pos, (ctx->powerups && ctx->powerups[0]) ? ctx->powerups : "none");
                p += 2;
                continue;
            }
        }
        out[pos++] = *p++;
    }
    out[pos] = '\0';
    return pos;
}

bool CompMP_PracticeTimersAllowed(bool is_live_remote_mp, bool is_demo_or_spec)
{
    if (is_live_remote_mp && !is_demo_or_spec)
        return false;
    return true;
}

bool CompMP_PracticeTimerTrigger(comp_practice_timers_t *pt,
                                 bool is_live_remote_mp, bool is_demo_or_spec,
                                 int entity_num, const char *model_path,
                                 unsigned now_ms)
{
    if (!pt)
        return false;
    if (!CompMP_PracticeTimersAllowed(is_live_remote_mp, is_demo_or_spec)) {
        pt->count = 0;
        return false;
    }
    if (!model_path || !model_path[0])
        return false;

    const char *label = NULL;
    unsigned duration = 0;
    float col[3] = { 1.0f, 1.0f, 1.0f };

    if (cm_stristr(model_path, "mega_h")) {
        label = "MEGA";
        duration = 20000u; /* Classic Q2 Mega Health starts 20s after wear-off; practice approximation */
        col[0] = 0.25f; col[1] = 0.60f; col[2] = 1.00f;
    } else if (cm_stristr(model_path, "armor/body")) {
        label = "RED ARMOR";
        duration = 20000u;
        col[0] = 1.00f; col[1] = 0.22f; col[2] = 0.18f;
    } else if (cm_stristr(model_path, "armor/combat")) {
        label = "YELLOW ARMOR";
        duration = 20000u;
        col[0] = 1.00f; col[1] = 0.88f; col[2] = 0.15f;
    } else if (cm_stristr(model_path, "armor/jacket")) {
        label = "GREEN ARMOR";
        duration = 20000u;
        col[0] = 0.22f; col[1] = 0.90f; col[2] = 0.30f;
    } else if (cm_stristr(model_path, "quaddama")) {
        label = "QUAD";
        duration = 60000u;
        col[0] = 0.10f; col[1] = 0.85f; col[2] = 1.00f;
    } else if (cm_stristr(model_path, "invulner")) {
        label = "PENT";
        duration = 300000u;
        col[0] = 1.00f; col[1] = 0.18f; col[2] = 0.22f;
    } else if (cm_stristr(model_path, "armor/shield") || cm_stristr(model_path, "armor/screen")) {
        label = "POWER SHIELD";
        duration = 60000u;
        col[0] = 0.18f; col[1] = 0.95f; col[2] = 0.68f;
    } else {
        return false;
    }

    int slot = -1;
    for (int i = 0; i < pt->count; i++) {
        if (pt->items[i].entity_num == entity_num) {
            slot = i;
            break;
        }
    }
    if (slot < 0) {
        if (pt->count >= COMP_MAX_PRACTICE_TIMERS)
            slot = COMP_MAX_PRACTICE_TIMERS - 1;
        else
            slot = pt->count++;
    }

    comp_practice_timer_t *t = &pt->items[slot];
    cm_strlcpy(t->name, label, sizeof(t->name));
    t->entity_num = entity_num;
    t->duration_ms = duration;
    t->respawn_ms = now_ms + duration;
    t->color[0] = col[0];
    t->color[1] = col[1];
    t->color[2] = col[2];
    t->active = true;
    return true;
}

void CompMP_PracticeTimersPrune(comp_practice_timers_t *pt, unsigned now_ms)
{
    if (!pt)
        return;
    int dst = 0;
    for (int i = 0; i < pt->count; i++) {
        if (pt->items[i].active && pt->items[i].respawn_ms > now_ms) {
            if (dst != i)
                pt->items[dst] = pt->items[i];
            dst++;
        }
    }
    pt->count = dst;
}

/* =========================================================================
 * Q2MP-05: Full-Server Connect Queue & quake2:// URI Sanitization
 * ========================================================================= */

void CompMP_ConnectQueueStart(comp_connect_queue_t *q, const char *addr,
                              unsigned now_ms, unsigned interval_ms)
{
    if (!q || !addr || !addr[0])
        return;
    q->active = true;
    cm_strlcpy(q->address, addr, sizeof(q->address));
    q->interval_ms = (interval_ms >= 500u && interval_ms <= 30000u) ? interval_ms : 2500u;
    q->next_retry_ms = now_ms + q->interval_ms;
    q->attempts = 0;
}

void CompMP_ConnectQueueStop(comp_connect_queue_t *q)
{
    if (!q)
        return;
    q->active = false;
    q->address[0] = '\0';
    q->attempts = 0;
}

bool CompMP_ConnectQueueShouldRetry(comp_connect_queue_t *q, unsigned now_ms)
{
    if (!q || !q->active || !q->address[0])
        return false;
    if ((int)(now_ms - q->next_retry_ms) < 0)
        return false;
    q->attempts++;
    q->next_retry_ms = now_ms + q->interval_ms;
    return true;
}

bool CompMP_ParseQuake2URI(const char *uri, char *out_addr, size_t out_size)
{
    if (!uri || !out_addr || out_size < 4)
        return false;
    out_addr[0] = '\0';

    while (*uri && isspace((unsigned char)*uri))
        uri++;

    const char *p = uri;
    if (strlen(p) >= 9 &&
        tolower((unsigned char)p[0]) == 'q' &&
        tolower((unsigned char)p[1]) == 'u' &&
        tolower((unsigned char)p[2]) == 'a' &&
        tolower((unsigned char)p[3]) == 'k' &&
        tolower((unsigned char)p[4]) == 'e' &&
        p[5] == '2' && p[6] == ':' && p[7] == '/' && p[8] == '/') {
        p += 9;
    } else {
        return false;
    }

    size_t len = 0;
    while (*p && *p != '/' && *p != '?' && *p != '#') {
        unsigned char c = (unsigned char)*p++;
        /* Strict host:port character whitelist — reject command/newline/quote injection. */
        if (!(isalnum(c) || c == '.' || c == '-' || c == ':' || c == '[' || c == ']'))
            return false;
        if (len + 1 >= out_size)
            return false;
        out_addr[len++] = (char)c;
    }
    out_addr[len] = '\0';
    return len >= 3;
}

/* =========================================================================
 * Engine-Integrated Client Runtime Implementation
 * ========================================================================= */
#ifndef FNTECH2_COMP_MP_PURE_ONLY

#include "client.h"
#include "client/video.h"
#include "common/aspect.h"
#include "common/comp_policy.h"
#include "common/game_profile.h"

/* Visibility cvars (Q2MP-03) */
static cvar_t *cl_enemymodel;
static cvar_t *cl_enemyskin;
static cvar_t *cl_teammodel;
static cvar_t *cl_teamskin;
static cvar_t *r_brightskins;
static cvar_t *cl_brightskin_enemy_color;
static cvar_t *cl_brightskin_team_color;

/* Competitive HUD / Strafe / Hitsound / Zoom cvars (Q2MP-04) */
static cvar_t *scr_weapon_bar;
static cvar_t *scr_killfeed;
static cvar_t *scr_killfeed_time;
static cvar_t *scr_strafe_hud;
static cvar_t *scr_showkeys;
static cvar_t *scr_caster_hud;
static cvar_t *scr_damage_done;
static cvar_t *scr_match_stats;
static cvar_t *scr_net_telemetry;

static cvar_t *cl_hitsound;
static cvar_t *cl_hitsound_volume;
static cvar_t *cl_hitsound_min_pitch;
static cvar_t *cl_hitsound_max_pitch;
static cvar_t *cl_killsound;

static cvar_t *cl_zoomfov;
static cvar_t *cl_zoomsens;
static cvar_t *cl_zoomtime;

/* Discovery / Queue / Demo / Practice / Team Macros / Antilag cvars */
static cvar_t *cl_connect_queue;
static cvar_t *cl_autorecord_format;
static cvar_t *cl_autoscreenshot;
static cvar_t *cl_demo_autobookmark;
static cvar_t *demo_freecam;
static cvar_t *demo_freecam_speed;
static cvar_t *cl_practice_item_timers;
static cvar_t *cl_team_macros;
static cvar_t *cl_antilag;

typedef struct {
    char    name[48];
    int     frags;
    int     deaths;
} comp_roster_score_t;

/* Runtime state */
static comp_weapon_cfg_table_t g_weapcfg;
static comp_zoom_state_t       g_zoom;
static comp_killfeed_t         g_killfeed;
static comp_strafe_hud_t       g_strafe;
static comp_demo_bookmarks_t   g_bookmarks;
static comp_practice_timers_t  g_practice_timers;
static comp_connect_queue_t    g_connect_queue;
static comp_match_stats_t      g_match_stats;
static comp_net_telemetry_t    g_net_telemetry;
static comp_roster_score_t     g_roster_scores[32];
static int                     g_roster_score_count;
static char                    g_demo_bm_path[MAX_QPATH];
static unsigned                g_last_net_sample_ms;
static unsigned                g_last_net_dropped;
static bool                    g_intermission_sshot_taken;
static bool                    g_freecam_initialized;
static vec3_t                  g_freecam_org;
static vec3_t                  g_freecam_angles;
static unsigned                g_last_hitsound_ms;
static unsigned                g_last_killsound_ms;

static bool cm_is_live_remote_mp(void)
{
    if (cls.state != ca_active || cls.demo.playback)
        return false;
    if (cl.maxclients <= 1)
        return false;
    static cvar_t *cv_sv_running;
    if (!cv_sv_running)
        cv_sv_running = Cvar_FindVar("sv_running");
    if (cv_sv_running && cv_sv_running->integer)
        return false;
    return true;
}

static bool cm_is_safe_cmd_token(const char *s)
{
    if (!s || !s[0])
        return false;
    for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
        if (*p <= 0x20u || *p >= 0x7fu || *p == ';' || *p == '"')
            return false;
    }
    return true;
}

static bool cm_is_spectating_or_demo(void)
{
    if (cls.demo.playback)
        return true;
    return (cl.frame.ps.stats[STAT_SPECTATOR] != 0) ||
           (cl.frame.ps.pmove.pm_type == PM_SPECTATOR);
}

static const char *cm_current_weapon_model_name(void)
{
    if (cls.state != ca_active)
        return "";
    int gunidx = cl.frame.ps.gunindex;
    if (gunidx > 0 && gunidx < cl.csr.max_models &&
        (unsigned)cl.csr.models + (unsigned)gunidx < MAX_MAX_CONFIGSTRINGS) {
        return cl.configstrings[cl.csr.models + gunidx];
    }
    return "";
}

static void CL_CompMP_PlayProceduralTone(int kind, float pitch, float volume)
{
    const int rate = 22050;
    const char *name = (kind == 0) ? "__comp_hitsound_tone" : "__comp_killsound_tone";
    int16_t pcm[4096];
    size_t n = CompMP_SynthesizeTonePCM(kind, rate, pcm, sizeof(pcm) / sizeof(pcm[0]));
    if (n == 0)
        return;
    qhandle_t sfx = S_RegisterPCM(name, rate, 2, 1, (int)n, (const byte *)pcm);
    if (!sfx)
        return;
    float vol = cm_clampf(volume, 0.0f, 1.0f);
    float eff_pitch = cm_clampf(pitch, 0.5f, 2.0f);
    S_StartSoundPitch(NULL, listener_entnum, 257, sfx, vol, ATTN_NONE, 0, eff_pitch);
}

void CL_CompMP_TriggerHitsound(int damage)
{
    if (damage > 0) {
        CompMP_StatsRecordHit(&g_match_stats, damage, cls.realtime);
    }
    if (!cl_hitsound || cl_hitsound->integer <= 0)
        return;
    if (cls.realtime - g_last_hitsound_ms < 25u)
        return;
    g_last_hitsound_ms = cls.realtime;

    float min_p = cl_hitsound_min_pitch ? cl_hitsound_min_pitch->value : 0.65f;
    float max_p = cl_hitsound_max_pitch ? cl_hitsound_max_pitch->value : 1.35f;
    float pitch = (cl_hitsound->integer >= 2)
        ? CompMP_ComputeHitsoundPitch(damage, min_p, max_p)
        : 1.0f;
    float vol = cl_hitsound_volume ? cm_clampf(cl_hitsound_volume->value, 0.0f, 1.5f) : 1.0f;
    if (vol <= 0.001f)
        return;

    if (cl.sfx_hit_marker) {
        S_StartSoundPitch(NULL, listener_entnum, 257, cl.sfx_hit_marker,
                          cm_clampf(vol, 0.0f, 1.0f), ATTN_NONE, 0, pitch);
    } else {
        CL_CompMP_PlayProceduralTone(0, pitch, vol);
    }
}

void CL_CompMP_TriggerKillsound(void)
{
    if (!cl_killsound || !cl_killsound->integer)
        return;
    if (cls.realtime - g_last_killsound_ms < 80u)
        return;
    g_last_killsound_ms = cls.realtime;

    float vol = cl_hitsound_volume ? cm_clampf(cl_hitsound_volume->value, 0.0f, 1.5f) : 1.0f;
    if (vol <= 0.001f)
        return;
    CL_CompMP_PlayProceduralTone(1, 1.0f, vol);
}

static void cm_roster_record_obituary(const comp_killfeed_entry_t *e)
{
    if (!e)
        return;
    const char *names[2] = { e->is_suicide ? NULL : e->attacker, e->victim };
    for (int k = 0; k < 2; k++) {
        const char *nm = names[k];
        if (!nm || !nm[0])
            continue;
        comp_roster_score_t *slot = NULL;
        for (int i = 0; i < g_roster_score_count; i++) {
            if (!cm_stricmp(g_roster_scores[i].name, nm)) {
                slot = &g_roster_scores[i];
                break;
            }
        }
        if (!slot && g_roster_score_count < (int)q_countof(g_roster_scores)) {
            slot = &g_roster_scores[g_roster_score_count++];
            memset(slot, 0, sizeof(*slot));
            cm_strlcpy(slot->name, nm, sizeof(slot->name));
        }
        if (slot) {
            if (k == 0)
                slot->frags++;
            else {
                slot->deaths++;
                if (e->is_suicide && slot->frags > 0)
                    slot->frags--;
            }
        }
    }
}

static const comp_roster_score_t *cm_roster_find(const char *name)
{
    if (!name || !name[0])
        return NULL;
    for (int i = 0; i < g_roster_score_count; i++) {
        if (!cm_stricmp(g_roster_scores[i].name, name))
            return &g_roster_scores[i];
    }
    return NULL;
}

static void cm_save_demo_bookmarks(void)
{
    if (!g_demo_bm_path[0])
        return;
    if (g_bookmarks.count <= 0) {
        FS_RemoveFile(g_demo_bm_path);
        return;
    }
    char buf[4096];
    size_t len = CompMP_BookmarksSerialize(&g_bookmarks, buf, sizeof(buf));
    if (len == 0)
        return;
    qhandle_t f = 0;
    FS_OpenFile(g_demo_bm_path, &f, FS_MODE_WRITE | FS_FLAG_TEXT);
    if (f) {
        FS_Write(buf, len, f);
        FS_CloseFile(f);
    }
}

static void cm_load_demo_bookmarks(void)
{
    CompMP_BookmarkClear(&g_bookmarks);
    if (!g_demo_bm_path[0])
        return;
    void *data = NULL;
    int len = FS_LoadFile(g_demo_bm_path, &data);
    if (len > 0 && data) {
        char *text = Z_Malloc((size_t)len + 1);
        memcpy(text, data, (size_t)len);
        text[len] = '\0';
        int loaded = CompMP_BookmarksDeserialize(&g_bookmarks, text);
        Z_Free(text);
        if (loaded > 0) {
            Com_Printf("Loaded %d demo bookmark%s from %s.\n",
                       loaded, loaded == 1 ? "" : "s", g_demo_bm_path);
        }
    }
    if (data)
        FS_FreeFile(data);
}

/* Console commands */
static void CL_ZoomDown_f(void) { g_zoom.held = true; }
static void CL_ZoomUp_f(void)   { g_zoom.held = false; }
static void CL_ZoomToggle_f(void) { g_zoom.toggled = !g_zoom.toggled; }

static void CL_WeapCfg_c(genctx_t *ctx, int argnum)
{
    static const char *const weapons[] = {
        "list", "clear", "blaster", "shotgun", "ssg", "machinegun",
        "chaingun", "grenade", "rocket", "hyperblaster", "railgun", "bfg"
    };
    static const char *const params[] = {
        "fov", "sens", "crosshair", "chcolor", "chsize", "gun", "alpha"
    };
    if (argnum == 1) {
        for (size_t i = 0; i < q_countof(weapons); i++)
            Prompt_AddMatch(ctx, weapons[i]);
    } else if (argnum == 2) {
        for (size_t i = 0; i < q_countof(params); i++)
            Prompt_AddMatch(ctx, params[i]);
    }
}

static void CL_WeapCfg_f(void)
{
    int argc = Cmd_Argc();
    if (argc < 2) {
        Com_Printf("Usage: weapcfg <weapon> <fov|sens|crosshair|chcolor|chsize|gun|alpha> <value> | weapcfg clear [weapon|all] | weapcfg list\n");
        return;
    }
    const char *sub = Cmd_Argv(1);
    if (!cm_stricmp(sub, "list")) {
        if (g_weapcfg.count == 0) {
            Com_Printf("No per-weapon overrides configured.\n");
            return;
        }
        for (int i = 0; i < g_weapcfg.count; i++) {
            const comp_weapon_cfg_t *e = &g_weapcfg.entries[i];
            Com_Printf("  %-12s fov=%s%.0f sens=%s%.2f ch=%s%d chcol=%s chsz=%s%.2f gun=%s%d alpha=%s%.2f\n",
                       e->weapon,
                       e->has_fov ? "" : "(def)", e->has_fov ? e->fov : 0.0f,
                       e->has_sens ? "" : "(def)", e->has_sens ? e->sens_scale : 1.0f,
                       e->has_crosshair ? "" : "(def)", e->has_crosshair ? e->crosshair_style : -1,
                       e->has_chcolor ? e->chcolor : "(def)",
                       e->has_chsize ? "" : "(def)", e->has_chsize ? e->chsize : 1.0f,
                       e->has_gun ? "" : "(def)", e->has_gun ? e->cl_gun : -1,
                       e->has_gunalpha ? "" : "(def)", e->has_gunalpha ? e->gunalpha : 1.0f);
        }
        return;
    }
    if (!cm_stricmp(sub, "clear")) {
        const char *target = (argc >= 3) ? Cmd_Argv(2) : "all";
        CompMP_WeaponCfgClear(&g_weapcfg, target);
        Com_Printf("Cleared per-weapon override(s): %s\n", target);
        return;
    }
    if (argc < 4) {
        Com_Printf("Usage: weapcfg <weapon> <fov|sens|crosshair|chcolor|chsize|gun|alpha> <value>\n");
        return;
    }
    if (CompMP_WeaponCfgSet(&g_weapcfg, Cmd_Argv(1), Cmd_Argv(2), Cmd_Argv(3))) {
        Com_Printf("Updated weapon override: %s %s = %s\n", Cmd_Argv(1), Cmd_Argv(2), Cmd_Argv(3));
    } else {
        Com_Printf("Invalid weapon override parameter or value '%s %s'.\n", Cmd_Argv(2), Cmd_Argv(3));
    }
}

static void CL_CompStats_f(void)
{
    if (Cmd_Argc() >= 2 && !cm_stricmp(Cmd_Argv(1), "reset")) {
        CompMP_StatsReset(&g_match_stats);
        g_roster_score_count = 0;
        Com_Printf("Competitive match telemetry reset.\n");
        return;
    }
    float avg_dmg = (g_match_stats.hits > 0)
        ? ((float)g_match_stats.total_damage / (float)g_match_stats.hits)
        : 0.0f;
    Com_Printf("Match Combat Stats: Frags=%d Deaths=%d (Suicides=%d) K/D=%.2f Streak=%d (Best=%d, Multi=%d)\n",
               g_match_stats.frags, g_match_stats.deaths, g_match_stats.suicides,
               CompMP_StatsKD(&g_match_stats),
               g_match_stats.current_streak, g_match_stats.best_streak,
               g_match_stats.multikill_count);
    Com_Printf("  Damage=%d Hits=%d (Avg %.1f/hit) | Net: ping=%dms jitter=%dms loss=%d%% tick=%dHz\n",
               g_match_stats.total_damage, g_match_stats.hits, avg_dmg,
               g_net_telemetry.ping_ms, g_net_telemetry.jitter_ms,
               g_net_telemetry.loss_pct, g_net_telemetry.server_hz);
    if (g_match_stats.weap_count > 0) {
        Com_Printf("  Weapon Frags:");
        for (int i = 0; i < g_match_stats.weap_count; i++) {
            Com_Printf(" %s=%d", g_match_stats.weap_frags[i].weapon, g_match_stats.weap_frags[i].frags);
        }
        Com_Printf("\n");
    }
}

static cvar_t *cl_fps_preset_cvar;

static void CL_FpsPreset_Changed(cvar_t *self)
{
    if (!self || self->integer <= 0)
        return;
    cvar_t *cv_maxfps = Cvar_FindVar("cl_maxfps");
    cvar_t *cv_rmaxfps = Cvar_FindVar("r_maxfps");
    cvar_t *cv_async = Cvar_FindVar("cl_async");
    int hz = self->integer;
    if (cv_maxfps)
        Cvar_SetInteger(cv_maxfps, hz, FROM_CONSOLE);
    Com_Printf("cl_maxfps set to %d Hz (cl_async=%d, r_maxfps=%d).\n",
               cv_maxfps ? cv_maxfps->integer : hz,
               cv_async ? cv_async->integer : 1,
               cv_rmaxfps ? cv_rmaxfps->integer : 0);
}

static void CL_ConnectQueue_f(void)
{
    if (Cmd_Argc() < 2) {
        if (g_connect_queue.active) {
            Com_Printf("Connect queue active for %s (attempts=%d). Use 'connect_queue stop' to cancel.\n",
                       g_connect_queue.address, g_connect_queue.attempts);
        } else {
            Com_Printf("Usage: connect_queue <address|stop>\n");
        }
        return;
    }
    const char *arg = Cmd_Argv(1);
    if (!cm_stricmp(arg, "stop") || !cm_stricmp(arg, "cancel") || !cm_stricmp(arg, "off")) {
        CompMP_ConnectQueueStop(&g_connect_queue);
        Com_Printf("Connect queue stopped.\n");
        return;
    }
    char clean[128];
    if (CompMP_ParseQuake2URI(arg, clean, sizeof(clean)))
        arg = clean;
    if (!cm_is_safe_cmd_token(arg)) {
        Com_WPrintf("connect_queue: invalid server address\n");
        return;
    }
    CompMP_ConnectQueueStart(&g_connect_queue, arg, cls.realtime, 2500u);
    Com_Printf("Queued auto-retry connect to %s (every 2.5s until slot opens).\n", g_connect_queue.address);
    Cbuf_AddText(&cmd_buffer, va("connect \"%s\"\n", g_connect_queue.address));
}

static void CL_DemoBookmark_f(void)
{
    if (!cls.demo.playback) {
        Com_Printf("Demo bookmark requires active demo playback.\n");
        return;
    }
    const char *label = (Cmd_Argc() >= 2) ? Cmd_Args() : "";
    float pct = cm_clampf(cls.demo.file_progress * 100.0f, 0.0f, 100.0f);
    if (CompMP_BookmarkAdd(&g_bookmarks, cls.demo.frames_read, pct, label)) {
        cm_save_demo_bookmarks();
        Com_Printf("Bookmarked demo frame %d (%.1f%%)%s%s\n",
                   cls.demo.frames_read, pct,
                   label[0] ? ": " : "", label);
    }
}

static void CL_DemoBookmarkList_f(void)
{
    if (g_bookmarks.count == 0) {
        Com_Printf("No demo bookmarks set.\n");
        return;
    }
    Com_Printf("Demo Bookmarks (%d):\n", g_bookmarks.count);
    for (int i = 0; i < g_bookmarks.count; i++) {
        Com_Printf("  #%d  frame %-6d (%5.1f%%)  %s\n",
                   i + 1, g_bookmarks.items[i].frame,
                   g_bookmarks.items[i].percent,
                   g_bookmarks.items[i].label);
    }
}

static void CL_DemoBookmarkClear_f(void)
{
    CompMP_BookmarkClear(&g_bookmarks);
    cm_save_demo_bookmarks();
    Com_Printf("Cleared demo bookmarks.\n");
}

static void CL_DemoBookmarkNext_f(void)
{
    if (!cls.demo.playback)
        return;
    int target = CompMP_BookmarkNext(&g_bookmarks, cls.demo.frames_read);
    if (target >= 0)
        Cbuf_AddText(&cmd_buffer, va("seek %d\n", target));
    else
        Com_Printf("No demo bookmarks set.\n");
}

static void CL_DemoBookmarkPrev_f(void)
{
    if (!cls.demo.playback)
        return;
    int target = CompMP_BookmarkPrev(&g_bookmarks, cls.demo.frames_read);
    if (target >= 0)
        Cbuf_AddText(&cmd_buffer, va("seek %d\n", target));
    else
        Com_Printf("No demo bookmarks set.\n");
}

static void CL_PracticeStart_f(void)
{
    const char *map = (Cmd_Argc() >= 2) ? Cmd_Argv(1) : "q2dm1";
    if (!cm_is_safe_cmd_token(map)) {
        Com_WPrintf("practice_start: invalid map name\n");
        return;
    }
    int bots = (Cmd_Argc() >= 3) ? atoi(Cmd_Argv(2)) : 1;
    int skill = (Cmd_Argc() >= 4) ? atoi(Cmd_Argv(3)) : 3;
    if (bots < 0) bots = 0;
    if (bots > 15) bots = 15;
    if (skill < 1) skill = 1;
    if (skill > 5) skill = 5;

    Cvar_Set("deathmatch", "1");
    Cvar_Set("coop", "0");
    Cvar_Set("maxclients", va("%d", (bots + 2 > 8) ? (bots + 2) : 8));
    Cvar_Set("bot_enable", "1");
    Cvar_Set("bot_skill", va("%d", skill));
    Cvar_Set("bot_startCount", va("%d", bots));
    Cvar_Set("cl_practice_item_timers", "1");
    Com_Printf("Starting Competitive Practice on %s (%d bot%s, skill %d, offline item timers ON).\n",
               map, bots, bots == 1 ? "" : "s", skill);
    Cbuf_InsertText(&cmd_buffer, va("map \"%s\"\n", map));
}

static bool g_weapcfg_cmd_registered;

static const cmdreg_t c_comp_mp_early[] = {
    { "weapcfg", CL_WeapCfg_f, CL_WeapCfg_c },
    { NULL }
};

void CL_CompMP_InitEarly(void)
{
    if (!g_weapcfg_cmd_registered) {
        CompMP_WeaponCfgInit(&g_weapcfg);
        Cmd_Register(c_comp_mp_early);
        g_weapcfg_cmd_registered = true;
    }
}

static const cmdreg_t c_comp_mp[] = {
    { "+zoom", CL_ZoomDown_f },
    { "-zoom", CL_ZoomUp_f },
    { "zoomtoggle", CL_ZoomToggle_f },
    { "comp_stats", CL_CompStats_f },
    { "connect_queue", CL_ConnectQueue_f },
    { "demo_bookmark", CL_DemoBookmark_f },
    { "demo_bookmark_next", CL_DemoBookmarkNext_f },
    { "demo_bookmark_prev", CL_DemoBookmarkPrev_f },
    { "demo_bookmark_list", CL_DemoBookmarkList_f },
    { "demo_bookmark_clear", CL_DemoBookmarkClear_f },
    { "practice_start", CL_PracticeStart_f },
    { NULL }
};

void CL_CompMP_Init(void)
{
    if (!g_weapcfg_cmd_registered) {
        CL_CompMP_InitEarly();
    }
    memset(&g_zoom, 0, sizeof(g_zoom));
    memset(&g_killfeed, 0, sizeof(g_killfeed));
    memset(&g_strafe, 0, sizeof(g_strafe));
    CompMP_BookmarkClear(&g_bookmarks);
    memset(&g_practice_timers, 0, sizeof(g_practice_timers));
    CompMP_ConnectQueueStop(&g_connect_queue);
    CompMP_StatsReset(&g_match_stats);
    CompMP_NetTelemetryReset(&g_net_telemetry);
    g_roster_score_count = 0;
    g_demo_bm_path[0] = '\0';

    cl_enemymodel = Cvar_Get("cl_enemymodel", "", CVAR_ARCHIVE);
    cl_enemyskin  = Cvar_Get("cl_enemyskin", "", CVAR_ARCHIVE);
    cl_teammodel  = Cvar_Get("cl_teammodel", "", CVAR_ARCHIVE);
    cl_teamskin   = Cvar_Get("cl_teamskin", "", CVAR_ARCHIVE);
    r_brightskins = Cvar_Get("r_brightskins", "0", CVAR_ARCHIVE);
    cl_brightskin_enemy_color = Cvar_Get("cl_brightskin_enemy_color", "lime", CVAR_ARCHIVE);
    cl_brightskin_team_color  = Cvar_Get("cl_brightskin_team_color", "cyan", CVAR_ARCHIVE);

    scr_weapon_bar    = Cvar_Get("scr_weapon_bar", "0", CVAR_ARCHIVE);
    scr_killfeed      = Cvar_Get("scr_killfeed", "0", CVAR_ARCHIVE);
    scr_killfeed_time = Cvar_Get("scr_killfeed_time", "6.0", CVAR_ARCHIVE);
    scr_strafe_hud    = Cvar_Get("scr_strafe_hud", "0", CVAR_ARCHIVE);
    scr_showkeys      = Cvar_Get("scr_showkeys", "0", CVAR_ARCHIVE);
    scr_caster_hud    = Cvar_Get("scr_caster_hud", "0", CVAR_ARCHIVE);
    scr_damage_done   = Cvar_Get("scr_damage_done", "0", CVAR_ARCHIVE);
    scr_match_stats   = Cvar_Get("scr_match_stats", "0", CVAR_ARCHIVE);
    scr_net_telemetry = Cvar_Get("scr_net_telemetry", "0", CVAR_ARCHIVE);

    cl_hitsound           = Cvar_Get("cl_hitsound", "0", CVAR_ARCHIVE);
    cl_hitsound_volume    = Cvar_Get("cl_hitsound_volume", "1.0", CVAR_ARCHIVE);
    cl_hitsound_min_pitch = Cvar_Get("cl_hitsound_min_pitch", "0.65", CVAR_ARCHIVE);
    cl_hitsound_max_pitch = Cvar_Get("cl_hitsound_max_pitch", "1.35", CVAR_ARCHIVE);
    cl_killsound          = Cvar_Get("cl_killsound", "0", CVAR_ARCHIVE);

    cl_zoomfov  = Cvar_Get("cl_zoomfov", "45", CVAR_ARCHIVE);
    cl_zoomsens = Cvar_Get("cl_zoomsens", "0", CVAR_ARCHIVE);
    cl_zoomtime = Cvar_Get("cl_zoomtime", "0.08", CVAR_ARCHIVE);
    cl_fps_preset_cvar = Cvar_Get("cl_fps_preset", "0", CVAR_ARCHIVE);
    cl_fps_preset_cvar->changed = CL_FpsPreset_Changed;

    cl_connect_queue        = Cvar_Get("cl_connect_queue", "0", CVAR_ARCHIVE);
    cl_autorecord_format    = Cvar_Get("cl_autorecord_format", "auto_{map}_{date}_{time}", CVAR_ARCHIVE);
    cl_autoscreenshot       = Cvar_Get("cl_autoscreenshot", "0", CVAR_ARCHIVE);
    cl_demo_autobookmark    = Cvar_Get("cl_demo_autobookmark", "0", CVAR_ARCHIVE);
    demo_freecam            = Cvar_Get("demo_freecam", "0", CVAR_ARCHIVE);
    demo_freecam_speed      = Cvar_Get("demo_freecam_speed", "400", CVAR_ARCHIVE);
    cl_practice_item_timers = Cvar_Get("cl_practice_item_timers", "0", CVAR_ARCHIVE);
    cl_team_macros          = Cvar_Get("cl_team_macros", "0", CVAR_ARCHIVE);
    cl_antilag              = Cvar_Get("cl_antilag", "1", CVAR_USERINFO | CVAR_ARCHIVE);

    Cmd_Register(c_comp_mp);
}

void CL_CompMP_Shutdown(void)
{
    if (cl_fps_preset_cvar && cl_fps_preset_cvar->changed == CL_FpsPreset_Changed)
        cl_fps_preset_cvar->changed = NULL;
    Cmd_Deregister(c_comp_mp);
    if (g_weapcfg_cmd_registered) {
        Cmd_Deregister(c_comp_mp_early);
        g_weapcfg_cmd_registered = false;
    }
    CompMP_ConnectQueueStop(&g_connect_queue);
}

void CL_CompMP_OnMapStart(void)
{
    g_intermission_sshot_taken = false;
    g_freecam_initialized = false;
    g_practice_timers.count = 0;
    g_strafe.peak_speed_xy = 0.0f;
    g_strafe.pre_speed_xy = 0.0f;
    CompMP_StatsReset(&g_match_stats);
    CompMP_NetTelemetryReset(&g_net_telemetry);
    g_roster_score_count = 0;
    g_last_net_sample_ms = cls.realtime;
    g_last_net_dropped = cls.netchan.total_dropped;
    if (g_connect_queue.active) {
        CompMP_ConnectQueueStop(&g_connect_queue);
        VID_FlashWindow(true);
    }
}

void CL_CompMP_OnDisconnect(void)
{
    g_zoom.held = false;
    g_zoom.toggled = false;
    g_zoom.frac = 0.0f;
    g_killfeed.count = 0;
    g_practice_timers.count = 0;
    CompMP_BookmarkClear(&g_bookmarks);
    g_demo_bm_path[0] = '\0';
    g_roster_score_count = 0;
    g_freecam_initialized = false;
    g_intermission_sshot_taken = false;
}

void CL_CompMP_OnDemoStart(const char *demo_name)
{
    g_demo_bm_path[0] = '\0';
    if (!demo_name || !demo_name[0]) {
        CompMP_BookmarkClear(&g_bookmarks);
        return;
    }
    char stem[MAX_QPATH];
    COM_StripExtension(stem, demo_name, sizeof(stem));
    if (stem[0] && Q_snprintf(g_demo_bm_path, sizeof(g_demo_bm_path), "%s.bm", stem) < sizeof(g_demo_bm_path)) {
        cm_load_demo_bookmarks();
    } else {
        CompMP_BookmarkClear(&g_bookmarks);
    }
}

void CL_CompMP_OnPrint(int level, const char *text)
{
    if (!text || !text[0])
        return;

    /* Detect server full rejection for opt-in auto-retry connect queue. */
    if (cl_connect_queue && cl_connect_queue->integer &&
        (cm_stristr(text, "server is full") || cm_stristr(text, "no free slots"))) {
        if (cls.servername[0] && !g_connect_queue.active) {
            CL_CompMP_OnServerFull(cls.servername);
        }
    }

    if (level == PRINT_CHAT)
        return;

    /* Obituary / Killfeed parsing + match stats + caster roster + killsound + demo auto-bookmark. */
    const char *local_name = info_name ? info_name->string : "";
    comp_killfeed_entry_t entry;
    if (CompMP_ParseObituaryLine(text, local_name, &entry)) {
        CompMP_KillfeedPush(&g_killfeed, &entry, cls.realtime);
        cm_roster_record_obituary(&entry);
        bool highlight = CompMP_StatsRecordKillEvent(&g_match_stats, &entry, local_name, cls.realtime);
        if (!cls.demo.playback && local_name[0] &&
            !entry.is_suicide && !cm_stricmp(entry.attacker, local_name)) {
            CL_CompMP_TriggerKillsound();
        }
        if (highlight && cl_demo_autobookmark && cl_demo_autobookmark->integer && cls.demo.playback) {
            float pct = cm_clampf(cls.demo.file_progress * 100.0f, 0.0f, 100.0f);
            char lbl[48];
            Q_snprintf(lbl, sizeof(lbl), "Highlight %s (%d streak)",
                       entry.weapon[0] ? entry.weapon : "FRAG", g_match_stats.current_streak);
            if (CompMP_BookmarkAdd(&g_bookmarks, cls.demo.frames_read, pct, lbl)) {
                cm_save_demo_bookmarks();
            }
        }
    }
}

void CL_CompMP_OnIntermission(void)
{
    if (g_intermission_sshot_taken || cls.demo.playback)
        return;
    g_intermission_sshot_taken = true;
    if (cl_autoscreenshot && cl_autoscreenshot->integer && cl.maxclients > 1) {
        Cbuf_AddText(&cmd_buffer, "screenshot\n");
    }
}

void CL_CompMP_OnServerFull(const char *addr)
{
    if (!cl_connect_queue || !cl_connect_queue->integer)
        return;
    if (!cm_is_safe_cmd_token(addr))
        return;
    CompMP_ConnectQueueStart(&g_connect_queue, addr, cls.realtime, 2500u);
    Com_Printf("Server full — queued auto-retry for %s (use 'connect_queue stop' to cancel).\n",
               g_connect_queue.address);
}

void CL_CompMP_CancelConnectQueue(void)
{
    if (g_connect_queue.active) {
        CompMP_ConnectQueueStop(&g_connect_queue);
    }
}

void CL_CompMP_Frame(float frametime_sec)
{
    CL_CompMP_UpdateZoomAndWeaponOverrides(frametime_sec);

    if (g_connect_queue.active && cls.state == ca_disconnected) {
        if (!cm_is_safe_cmd_token(g_connect_queue.address)) {
            CompMP_ConnectQueueStop(&g_connect_queue);
        } else if (CompMP_ConnectQueueShouldRetry(&g_connect_queue, cls.realtime)) {
            Com_Printf("Connect queue retry #%d -> %s...\n",
                       g_connect_queue.attempts, g_connect_queue.address);
            Cbuf_AddText(&cmd_buffer, va("connect \"%s\"\n", g_connect_queue.address));
        }
    }

    if (cls.state == ca_active) {
        bool grounded = (cl.frame.ps.pmove.pm_flags & PMF_ON_GROUND) != 0;
        float vel[3];
        if (!cls.demo.playback && cl_predict && cl_predict->integer) {
            VectorCopy(cl.predicted_velocity, vel);
        } else {
            VectorCopy(cl.frame.ps.pmove.velocity, vel);
        }
        CompMP_ComputeStrafeHud(vel, cl.refdef.viewangles[YAW],
                                (float)cl.cmd.forwardmove, (float)cl.cmd.sidemove,
                                grounded, 300.0f, grounded ? 10.0f : 1.0f,
                                frametime_sec > 0.0f ? frametime_sec : 0.016f,
                                &g_strafe);

        if (CL_GetLayoutFlags(&cl.frame.ps) & LAYOUTS_LAYOUT) {
            if (cl.frame.ps.pmove.pm_type == PM_FREEZE)
                CL_CompMP_OnIntermission();
        }

        unsigned now_ms = (cl.time > 0) ? (unsigned)cl.time : 0u;
        CompMP_PracticeTimersPrune(&g_practice_timers, now_ms);
        if (cm_is_live_remote_mp() && !cm_is_spectating_or_demo()) {
            g_practice_timers.count = 0;
        }

        if (!cls.demo.playback && cls.realtime - g_last_net_sample_ms >= 250u) {
            g_last_net_sample_ms = cls.realtime;
            bool dropped = (cls.netchan.total_dropped > g_last_net_dropped);
            g_last_net_dropped = cls.netchan.total_dropped;
            int hz = (cl.frametime.time > 0) ? (1000 / cl.frametime.time) : 10;
            CompMP_NetTelemetryPush(&g_net_telemetry, (int)cls.measure.ping, dropped, hz);
        }
    }
}

void CL_CompMP_WriteConfig(int fs_handle)
{
    qhandle_t f = (qhandle_t)fs_handle;
    if (!f || g_weapcfg.count <= 0)
        return;
    FS_FPrintf(f, "\n// per-weapon competitive overrides\n");
    for (int i = 0; i < g_weapcfg.count; i++) {
        const comp_weapon_cfg_t *e = &g_weapcfg.entries[i];
        if (e->has_fov)
            FS_FPrintf(f, "weapcfg %s fov %.2f\n", e->weapon, e->fov);
        if (e->has_sens)
            FS_FPrintf(f, "weapcfg %s sens %.3f\n", e->weapon, e->sens_scale);
        if (e->has_crosshair)
            FS_FPrintf(f, "weapcfg %s crosshair %d\n", e->weapon, e->crosshair_style);
        if (e->has_chcolor && e->chcolor[0])
            FS_FPrintf(f, "weapcfg %s chcolor \"%s\"\n", e->weapon, e->chcolor);
        if (e->has_chsize)
            FS_FPrintf(f, "weapcfg %s chsize %.2f\n", e->weapon, e->chsize);
        if (e->has_gun)
            FS_FPrintf(f, "weapcfg %s gun %d\n", e->weapon, e->cl_gun);
        if (e->has_gunalpha)
            FS_FPrintf(f, "weapcfg %s alpha %.2f\n", e->weapon, e->gunalpha);
    }
}

bool CL_CompMP_ExpandOutgoingSayTeam(const char *raw_cmd, char *out, size_t out_size)
{
    if (!cl_team_macros || !cl_team_macros->integer || !raw_cmd || !out || out_size < 16)
        return false;
    if (Q_strncasecmp(raw_cmd, "say_team ", 9) != 0)
        return false;
    if (!strchr(raw_cmd + 9, '%'))
        return false;

    char wcanon[32];
    CompMP_NormalizeWeaponName(cm_current_weapon_model_name(), wcanon, sizeof(wcanon));

    char loc_buf[64] = "";
    const char *loc_val = "";
    cmd_macro_t *m_loc = Cmd_FindMacro("loc_here");
    if (m_loc && m_loc->function) {
        m_loc->function(loc_buf, sizeof(loc_buf));
        loc_val = loc_buf;
    }

    char timer_buf[16];
    unsigned secs = (cl.time > 0) ? ((unsigned)cl.time / 1000u) : 0u;
    Q_snprintf(timer_buf, sizeof(timer_buf), "%u:%02u", secs / 60u, secs % 60u);

    char pwr_buf[48] = "";
    int pnum = cl.frame.clientNum + 1;
    if (pnum > 0 && pnum < MAX_EDICTS && cl_entities[pnum].serverframe == cl.frame.number) {
        unsigned fx = cl_entities[pnum].current.effects;
        if (fx & EF_QUAD)  Q_strlcat(pwr_buf, pwr_buf[0] ? "+QUAD" : "QUAD", sizeof(pwr_buf));
        if (fx & EF_PENT)  Q_strlcat(pwr_buf, pwr_buf[0] ? "+PENT" : "PENT", sizeof(pwr_buf));
        if (fx & EF_FLAG1) Q_strlcat(pwr_buf, pwr_buf[0] ? "+REDFLAG" : "REDFLAG", sizeof(pwr_buf));
        if (fx & EF_FLAG2) Q_strlcat(pwr_buf, pwr_buf[0] ? "+BLUEFLAG" : "BLUEFLAG", sizeof(pwr_buf));
    }

    comp_team_macro_ctx_t ctx = {
        .health   = cl.frame.ps.stats[STAT_HEALTH],
        .armor    = cl.frame.ps.stats[STAT_ARMOR],
        .weapon   = wcanon[0] ? wcanon : "blaster",
        .location = loc_val[0] ? loc_val : cl.mapname,
        .timer    = timer_buf,
        .powerups = pwr_buf[0] ? pwr_buf : "none",
    };

    Q_strlcpy(out, "say_team ", out_size);
    CompMP_ExpandTeamMacros(raw_cmd + 9, &ctx, out + 9, out_size - 9);
    return true;
}

bool CL_CompMP_ResolvePlayerForcedSkin(bool is_teammate, bool live_mp_player,
                                       comp_forced_skin_t *out)
{
    bool allowed = CompPolicy_ClientAllows(COMP_ALLOW_FORCED_SKINS, live_mp_player);
    return CompMP_ResolveForcedModelSkin(
        is_teammate, allowed,
        cl_enemymodel ? cl_enemymodel->string : "",
        cl_enemyskin  ? cl_enemyskin->string  : "",
        cl_teammodel  ? cl_teammodel->string  : "",
        cl_teamskin   ? cl_teamskin->string   : "",
        out);
}

bool CL_CompMP_GetBrightskin(bool is_teammate, bool live_mp_player,
                             float out_rgb[3])
{
    if (!r_brightskins || r_brightskins->integer <= 0 || !out_rgb)
        return false;
    if (!CompPolicy_ClientAllows(COMP_ALLOW_BRIGHTSKINS, live_mp_player))
        return false;
    if (r_brightskins->integer == 2 && is_teammate)
        return false;

    const char *cstr = is_teammate
        ? (cl_brightskin_team_color ? cl_brightskin_team_color->string : "cyan")
        : (cl_brightskin_enemy_color ? cl_brightskin_enemy_color->string : "lime");
    if (!CompMP_ParseColorRGB(cstr, out_rgb)) {
        if (is_teammate) {
            out_rgb[0] = 0.10f; out_rgb[1] = 0.90f; out_rgb[2] = 1.00f;
        } else {
            out_rgb[0] = 0.28f; out_rgb[1] = 1.00f; out_rgb[2] = 0.10f;
        }
    }
    return true;
}

void CL_CompMP_UpdateZoomAndWeaponOverrides(float frametime_sec)
{
    float zt = cl_zoomtime ? cm_clampf(cl_zoomtime->value, 0.0f, 1.0f) : 0.08f;
    CompMP_ZoomUpdate(&g_zoom, frametime_sec, zt);
}

float CL_CompMP_GetEffectiveFov(float base_fov)
{
    float fov = base_fov;
    const comp_weapon_cfg_t *wcfg = CompMP_WeaponCfgFind(&g_weapcfg, cm_current_weapon_model_name());
    if (wcfg && wcfg->has_fov)
        fov = wcfg->fov;
    float zf = cl_zoomfov ? cl_zoomfov->value : 45.0f;
    return CompMP_ZoomEffectiveFov(&g_zoom, fov, zf);
}

float CL_CompMP_GetEffectiveSensScale(float base_fov)
{
    float scale = 1.0f;
    const comp_weapon_cfg_t *wcfg = CompMP_WeaponCfgFind(&g_weapcfg, cm_current_weapon_model_name());
    if (wcfg && wcfg->has_sens)
        scale *= wcfg->sens_scale;
    float zf = cl_zoomfov ? cl_zoomfov->value : 45.0f;
    float zs = cl_zoomsens ? cl_zoomsens->value : 0.0f;
    scale *= CompMP_ZoomSensScale(&g_zoom, base_fov, zf, zs);
    return scale;
}

int CL_CompMP_GetEffectiveClGun(int default_cl_gun)
{
    const comp_weapon_cfg_t *wcfg = CompMP_WeaponCfgFind(&g_weapcfg, cm_current_weapon_model_name());
    if (wcfg && wcfg->has_gun)
        return wcfg->cl_gun;
    return default_cl_gun;
}

float CL_CompMP_GetEffectiveGunAlpha(float default_alpha)
{
    const comp_weapon_cfg_t *wcfg = CompMP_WeaponCfgFind(&g_weapcfg, cm_current_weapon_model_name());
    if (wcfg && wcfg->has_gunalpha)
        return wcfg->gunalpha;
    return default_alpha;
}

int CL_CompMP_GetEffectiveCrosshairStyle(int default_style)
{
    const comp_weapon_cfg_t *wcfg = CompMP_WeaponCfgFind(&g_weapcfg, cm_current_weapon_model_name());
    if (wcfg && wcfg->has_crosshair)
        return wcfg->crosshair_style;
    return default_style;
}

const char *CL_CompMP_GetEffectiveCrosshairColor(const char *default_color)
{
    const comp_weapon_cfg_t *wcfg = CompMP_WeaponCfgFind(&g_weapcfg, cm_current_weapon_model_name());
    if (wcfg && wcfg->has_chcolor && wcfg->chcolor[0])
        return wcfg->chcolor;
    return default_color;
}

float CL_CompMP_GetEffectiveCrosshairSizeScale(void)
{
    const comp_weapon_cfg_t *wcfg = CompMP_WeaponCfgFind(&g_weapcfg, cm_current_weapon_model_name());
    if (wcfg && wcfg->has_chsize && wcfg->chsize > 0.0f)
        return wcfg->chsize;
    return 1.0f;
}

void CL_CompMP_TrackEntityDisappearance(int entnum, const char *model_path)
{
    if (!cl_practice_item_timers || !cl_practice_item_timers->integer)
        return;
    unsigned now_ms = (cl.time > 0) ? (unsigned)cl.time : 0u;
    CompMP_PracticeTimerTrigger(&g_practice_timers,
                                cm_is_live_remote_mp(),
                                cm_is_spectating_or_demo(),
                                entnum, model_path, now_ms);
}

bool CL_CompMP_DemoFreecamActive(void)
{
    return cls.demo.playback && demo_freecam && demo_freecam->integer != 0;
}

void CL_CompMP_ApplyDemoFreecam(float vieworg[3], float viewangles[3], float frametime)
{
    if (!CL_CompMP_DemoFreecamActive() || !vieworg || !viewangles)
        return;

    if (!g_freecam_initialized) {
        VectorCopy(vieworg, g_freecam_org);
        VectorCopy(viewangles, g_freecam_angles);
        g_freecam_initialized = true;
    }

    VectorCopy(cl.viewangles, g_freecam_angles);
    vec3_t fwd, right, up;
    AngleVectors(g_freecam_angles, fwd, right, up);
    float spd = demo_freecam_speed ? cm_clampf(demo_freecam_speed->value, 50.0f, 2000.0f) : 400.0f;
    float dt = cm_clampf(frametime, 0.0f, 0.1f);
    float fmove = cm_clampf((float)cl.cmd.forwardmove / 200.0f, -1.0f, 1.0f);
    float smove = cm_clampf((float)cl.cmd.sidemove / 200.0f, -1.0f, 1.0f);
    float umove = ((cl.cmd.buttons & BUTTON_JUMP) ? 1.0f : 0.0f) -
                  ((cl.cmd.buttons & BUTTON_CROUCH) ? 1.0f : 0.0f);

    VectorMA(g_freecam_org, fmove * spd * dt, fwd, g_freecam_org);
    VectorMA(g_freecam_org, smove * spd * dt, right, g_freecam_org);
    g_freecam_org[2] += umove * spd * dt;

    VectorCopy(g_freecam_org, vieworg);
    VectorCopy(g_freecam_angles, viewangles);
}

/* =========================================================================
 * Classic 2D Competitive Overlays (OpenGL & Vulkan Symmetric)
 * ========================================================================= */

static void cm_query_weapon_slot_state(const char *item_match, const char *ammo_match,
                                       bool *out_known, bool *out_owned, int *out_ammo)
{
    *out_known = false;
    *out_owned = true;
    *out_ammo = -1;

    /* Q2RE live wheel bitmask + exact ammo count */
    if (cgame && cgame->GetOwnedWeaponWheelWeapons && cgame->GetWeaponWheelAmmoCount &&
        cl.wheel_data.num_weapons > 0) {
        uint32_t owned_mask = cgame->GetOwnedWeaponWheelWeapons(&cl.frame.ps);
        for (int i = 0; i < cl.wheel_data.num_weapons; i++) {
            int idx = cl.wheel_data.weapons[i].item_index;
            if (idx <= 0 || idx >= MAX_ITEMS)
                continue;
            const char *iname = cl.configstrings[cl.csr.items + idx];
            if (!iname || !cm_stristr(iname, item_match))
                continue;
            *out_known = true;
            *out_owned = (owned_mask & BIT(i)) != 0;
            int aid = cl.wheel_data.weapons[i].ammo_index;
            if (aid >= 0 && aid < cl.wheel_data.num_ammo)
                *out_ammo = cgame->GetWeaponWheelAmmoCount(&cl.frame.ps, aid);
            return;
        }
    }

    /* Classic Q2 inventory array fallback (only when server has sent an inventory packet) */
    bool any_inv = false;
    for (int i = 0; i < MAX_ITEMS; i++) {
        if (cl.cgame_data.inventory[i] > 0) {
            any_inv = true;
            break;
        }
    }
    if (!any_inv)
        return;

    for (int i = 1; i < MAX_ITEMS; i++) {
        const char *iname = cl.configstrings[cl.csr.items + i];
        if (!iname || !iname[0])
            continue;
        if (!*out_known && cm_stristr(iname, item_match)) {
            *out_known = true;
            *out_owned = cl.cgame_data.inventory[i] > 0;
        }
        if (ammo_match && ammo_match[0] && *out_ammo < 0 && !cm_stricmp(iname, ammo_match)) {
            *out_ammo = cl.cgame_data.inventory[i];
        }
    }
}

static void cm_draw_weapon_bar(int hud_x, int hud_y, int hud_w, int hud_h, float alpha)
{
    int mode = scr_weapon_bar ? scr_weapon_bar->integer : 0;
    if (mode <= 0)
        return;
    /* Classic Q2 / Q2RE compact weapon slots strip along lower-center above status bar */
    static const struct {
        const char *tag;
        const char *match;
        const char *item_name;
        const char *ammo_name;
    } slots[] = {
        { "1:BL", "v_blast",  "Blaster",        NULL       },
        { "2:SG", "v_shotg/", "Shotgun",        "Shells"   },
        { "3:SS", "v_shotg2", "Super Shotgun",  "Shells"   },
        { "4:MG", "v_machn",  "Machinegun",     "Bullets"  },
        { "5:CG", "v_chain",  "Chaingun",       "Bullets"  },
        { "6:GL", "v_launch", "Grenade",        "Grenades" },
        { "7:RL", "v_rocket", "Rocket",         "Rockets"  },
        { "8:HB", "v_hyperb", "HyperBlaster",   "Cells"    },
        { "9:RG", "v_rail",   "Railgun",        "Slugs"    },
        { "0:BF", "v_bfg",    "BFG",            "Cells"    },
    };
    const int nslots = (int)(sizeof(slots) / sizeof(slots[0]));
    const int cell_w = 38;
    const int cell_h = (mode >= 2) ? 24 : 16;
    const int gap = 2;
    const int total_w = nslots * cell_w + (nslots - 1) * gap;
    const int x0 = hud_x + (hud_w - total_w) / 2;
    const int y0 = hud_y + hud_h - ((mode >= 2) ? 54 : 46);
    const char *cur_gun = cm_current_weapon_model_name();

    for (int i = 0; i < nslots; i++) {
        int x = x0 + i * (cell_w + gap);
        bool active = (cur_gun[0] && cm_stristr(cur_gun, slots[i].match));
        bool known = false, owned = true;
        int ammo = -1;
        cm_query_weapon_slot_state(slots[i].item_name, slots[i].ammo_name, &known, &owned, &ammo);
        if (active) {
            owned = true;
            if (ammo < 0 && slots[i].ammo_name)
                ammo = cl.frame.ps.stats[STAT_AMMO];
        }

        color_t bg;
        color_t fg;
        if (active) {
            bg = COLOR_RGBA(245, 158, 11, (int)cm_clampf(215.0f * alpha, 0.0f, 255.0f));
            fg = COLOR_RGBA(10, 12, 16, (int)cm_clampf(245.0f * alpha, 0.0f, 255.0f));
        } else if (known && !owned) {
            bg = COLOR_RGBA(10, 13, 18, (int)cm_clampf(90.0f * alpha, 0.0f, 255.0f));
            fg = COLOR_RGBA(105, 115, 130, (int)cm_clampf(135.0f * alpha, 0.0f, 255.0f));
        } else {
            bg = COLOR_RGBA(12, 16, 24, (int)cm_clampf(160.0f * alpha, 0.0f, 255.0f));
            fg = COLOR_RGBA(225, 232, 244, (int)cm_clampf(240.0f * alpha, 0.0f, 255.0f));
        }
        R_DrawFill32(x, y0, cell_w, cell_h, bg);
        if (!active && known && owned) {
            R_DrawFill32(x, y0, cell_w, 2, COLOR_RGBA(56, 232, 130, (int)(175.0f * alpha)));
        }
        SCR_DrawStringStretch(x + 3, y0 + 4, 1, UI_LEFT, 8, slots[i].tag, fg, scr.font_pic);
        if (mode >= 2 && owned && ammo >= 0) {
            char abuf[8];
            Q_snprintf(abuf, sizeof(abuf), "%d", ammo);
            color_t acol = active
                ? COLOR_RGBA(20, 20, 24, (int)(240.0f * alpha))
                : (ammo == 0 ? COLOR_RGBA(240, 80, 72, (int)(225.0f * alpha))
                             : COLOR_RGBA(155, 200, 255, (int)(220.0f * alpha)));
            SCR_DrawStringStretch(x + cell_w / 2, y0 + 14, 1, UI_CENTER, sizeof(abuf), abuf, acol, scr.font_pic);
        }
    }
}

static void cm_draw_killfeed(int hud_x, int hud_y, int hud_w, float alpha)
{
    if (!scr_killfeed || !scr_killfeed->integer || g_killfeed.count == 0)
        return;

    unsigned hold_ms = (unsigned)(cm_clampf(scr_killfeed_time ? scr_killfeed_time->value : 6.0f, 1.0f, 30.0f) * 1000.0f);
    int y = hud_y + 42;
    const int rx = hud_x + hud_w - 8;

    for (int i = g_killfeed.count - 1; i >= 0; i--) {
        const comp_killfeed_entry_t *e = &g_killfeed.items[i];
        unsigned age = cls.realtime - e->timestamp_ms;
        if (age > hold_ms)
            continue;

        float fade = (age + 600u > hold_ms) ? ((float)(hold_ms - age) / 600.0f) : 1.0f;
        float ea = alpha * cm_clampf(fade, 0.0f, 1.0f);
        char line[128];
        if (e->is_suicide) {
            Q_snprintf(line, sizeof(line), "^1[%s] ^7%s", e->weapon, e->victim);
        } else {
            Q_snprintf(line, sizeof(line), "^7%s ^3[%s] ^7%s", e->attacker, e->weapon, e->victim);
        }
        int vis = (int)Aspect_VisibleStringLength(line, sizeof(line));
        int bw = vis * CONCHAR_WIDTH + 12;
        int bx = rx - bw;
        color_t bg = e->local_involved
            ? COLOR_RGBA(48, 28, 12, (int)(185.0f * ea))
            : COLOR_RGBA(10, 14, 20, (int)(160.0f * ea));
        R_DrawFill32(bx, y, bw, CONCHAR_HEIGHT + 4, bg);
        SCR_DrawStringStretch(bx + 6, y + 2, 1, UI_LEFT, sizeof(line),
                              line, COLOR_RGBA(255, 255, 255, (int)(255.0f * ea)), scr.font_pic);
        y += CONCHAR_HEIGHT + 6;
    }
}

static void cm_draw_strafe_hud(int hud_x, int hud_y, int hud_w, int hud_h, float alpha)
{
    int mode = scr_strafe_hud ? scr_strafe_hud->integer : 0;
    if (mode <= 0)
        return;

    const int cx = hud_x + hud_w / 2;
    const int cy = hud_y + hud_h / 2;
    uint8_t a_fg = (uint8_t)cm_clampf(235.0f * alpha, 0.0f, 255.0f);

    /* Numeric speed + pre-speed / peak-speed below crosshair */
    char sbuf[64];
    Q_snprintf(sbuf, sizeof(sbuf), "%3d ups  ^9(pre:%d pk:%d)",
               (int)lroundf(g_strafe.speed_xy),
               (int)lroundf(g_strafe.pre_speed_xy),
               (int)lroundf(g_strafe.peak_speed_xy));
    SCR_DrawStringStretch(cx, cy + 28, 1, UI_CENTER, sizeof(sbuf), sbuf,
                          g_strafe.accelerating
                              ? COLOR_RGBA(80, 255, 130, a_fg)
                              : COLOR_RGBA(220, 232, 245, a_fg),
                          scr.font_pic);

    if (mode >= 2) {
        /* CGaz optimal strafe acceleration bar spanning +/- 90 degrees */
        const int bar_w = 180;
        const int bar_h = 8;
        const int bx = cx - bar_w / 2;
        const int by = cy + 16;
        R_DrawFill32(bx, by, bar_w, bar_h, COLOR_RGBA(10, 14, 20, (int)(170.0f * alpha)));

        /* Draw left & right optimal acceleration zones */
        float px_per_deg = (float)bar_w / 180.0f;
        int min_px = (int)(g_strafe.min_angle_deg * px_per_deg);
        int opt_px = (int)(g_strafe.opt_angle_deg * px_per_deg);
        int zone_w = max(4, (bar_w / 2) - opt_px);
        color_t zone_col = COLOR_RGBA(45, 220, 120, (int)(165.0f * alpha));
        if (opt_px < bar_w / 2) {
            R_DrawFill32(cx + opt_px, by + 1, zone_w, bar_h - 2, zone_col);
            R_DrawFill32(cx - opt_px - zone_w, by + 1, zone_w, bar_h - 2, zone_col);
        }
        /* Optimal peak markers */
        R_DrawFill32(cx + opt_px, by, 2, bar_h, COLOR_RGBA(255, 220, 60, a_fg));
        R_DrawFill32(cx - opt_px - 2, by, 2, bar_h, COLOR_RGBA(255, 220, 60, a_fg));
        (void)min_px;

        /* Snapzone ticks (Q2 45 deg quantized bands) */
        if (mode >= 3) {
            color_t snap_col = g_strafe.in_snap_zone
                ? COLOR_RGBA(80, 220, 255, a_fg)
                : COLOR_RGBA(120, 160, 200, (int)(120.0f * alpha));
            int snap_dx = (int)(cm_wrap_deg(g_strafe.snap_zone_yaw_deg - g_strafe.vel_yaw_deg) * px_per_deg);
            if (snap_dx >= -bar_w / 2 && snap_dx <= bar_w / 2) {
                R_DrawFill32(cx + snap_dx - 1, by - 2, 2, bar_h + 4, snap_col);
            }
        }

        /* Current wishdir cursor */
        int cur_dx = (int)cm_clampf(g_strafe.cur_angle_deg * px_per_deg, -(float)(bar_w / 2), (float)(bar_w / 2));
        R_DrawFill32(cx + cur_dx - 1, by - 1, 3, bar_h + 2, COLOR_RGBA(255, 255, 255, a_fg));
    }
}

static void cm_draw_showkeys(int hud_x, int hud_y, int hud_w, int hud_h, float alpha)
{
    if (!scr_showkeys || !scr_showkeys->integer)
        return;

    const int ox = hud_x + hud_w - 86;
    const int oy = hud_y + hud_h - 92;
    const int kw = 22, kh = 18, g = 2;
    bool k_w = cl.cmd.forwardmove > 0;
    bool k_s = cl.cmd.forwardmove < 0;
    bool k_a = cl.cmd.sidemove < 0;
    bool k_d = cl.cmd.sidemove > 0;
    bool k_j = (cl.cmd.buttons & BUTTON_JUMP) != 0;
    bool k_c = (cl.cmd.buttons & BUTTON_CROUCH) != 0;
    bool k_f = (cl.cmd.buttons & BUTTON_ATTACK) != 0;

    struct { int x, y, w; const char *lbl; bool on; } keys[] = {
        { ox + kw + g,       oy,          kw,          "W",   k_w },
        { ox,                oy + kh + g, kw,          "A",   k_a },
        { ox + kw + g,       oy + kh + g, kw,          "S",   k_s },
        { ox + 2*(kw + g),   oy + kh + g, kw,          "D",   k_d },
        { ox,                oy + 2*(kh+g), kw*2 + g,  "JMP", k_j },
        { ox + 2*(kw + g),   oy + 2*(kh+g), kw,        "C",   k_c },
        { ox,                oy,          kw,          "M1",  k_f },
    };
    for (size_t i = 0; i < sizeof(keys) / sizeof(keys[0]); i++) {
        color_t bg = keys[i].on
            ? COLOR_RGBA(56, 232, 130, (int)(220.0f * alpha))
            : COLOR_RGBA(12, 16, 24, (int)(155.0f * alpha));
        color_t fg = keys[i].on
            ? COLOR_RGBA(8, 12, 16, (int)(255.0f * alpha))
            : COLOR_RGBA(185, 195, 210, (int)(220.0f * alpha));
        R_DrawFill32(keys[i].x, keys[i].y, keys[i].w, kh, bg);
        SCR_DrawStringStretch(keys[i].x + keys[i].w / 2, keys[i].y + 5, 1,
                              UI_CENTER, 4, keys[i].lbl, fg, scr.font_pic);
    }
}

static void cm_draw_practice_timers(int hud_x, int hud_y, float alpha)
{
    if (!cl_practice_item_timers || !cl_practice_item_timers->integer)
        return;
    if (g_practice_timers.count == 0)
        return;
    if (!CompMP_PracticeTimersAllowed(cm_is_live_remote_mp(), cm_is_spectating_or_demo()))
        return;

    int x = hud_x + 8;
    int y = hud_y + 44;
    R_DrawFill32(x, y, 166, 14, COLOR_RGBA(14, 18, 28, (int)(185.0f * alpha)));
    SCR_DrawStringStretch(x + 4, y + 3, 1, UI_LEFT, 32, "^3PRACTICE ITEM TIMERS",
                          COLOR_RGBA(255, 255, 255, (int)(240.0f * alpha)), scr.font_pic);
    y += 16;

    unsigned now_ms = (cl.time > 0) ? (unsigned)cl.time : 0u;
    for (int i = 0; i < g_practice_timers.count; i++) {
        const comp_practice_timer_t *t = &g_practice_timers.items[i];
        if (!t->active || t->respawn_ms <= now_ms)
            continue;
        float rem_s = (float)(t->respawn_ms - now_ms) * 0.001f;
        char buf[64];
        Q_snprintf(buf, sizeof(buf), "%-12s %4.1fs", t->name, rem_s);
        R_DrawFill32(x, y, 166, 12, COLOR_RGBA(10, 14, 20, (int)(160.0f * alpha)));
        R_DrawFill32(x, y, 3, 12, COLOR_RGBA((int)(t->color[0] * 255.0f),
                                             (int)(t->color[1] * 255.0f),
                                             (int)(t->color[2] * 255.0f),
                                             (int)(240.0f * alpha)));
        SCR_DrawStringStretch(x + 6, y + 2, 1, UI_LEFT, sizeof(buf), buf,
                              COLOR_RGBA(235, 240, 248, (int)(240.0f * alpha)), scr.font_pic);
        y += 13;
    }
}

static const char *cm_short_weapon_tag(const char *model_name)
{
    if (!model_name || !model_name[0])
        return "--";
    if (cm_stristr(model_name, "rail"))    return "RG";
    if (cm_stristr(model_name, "rocket"))  return "RL";
    if (cm_stristr(model_name, "shotg2"))  return "SS";
    if (cm_stristr(model_name, "shotg"))   return "SG";
    if (cm_stristr(model_name, "chain"))   return "CG";
    if (cm_stristr(model_name, "machn"))   return "MG";
    if (cm_stristr(model_name, "hyperb"))  return "HB";
    if (cm_stristr(model_name, "launch"))  return "GL";
    if (cm_stristr(model_name, "bfg"))     return "BF";
    if (cm_stristr(model_name, "blast"))   return "BL";
    return "--";
}

static void cm_draw_caster_hud(int hud_x, int hud_y, float alpha)
{
    if (!scr_caster_hud || !scr_caster_hud->integer)
        return;
    if (!cm_is_spectating_or_demo())
        return;

    int x = hud_x + 8;
    int y = hud_y + 116;
    const int panel_w = 248;
    int shown = 0;
    const int lim = min(cl.maxclients, MAX_CLIENTS);
    const int pov_slot = cl.frame.clientNum;

    for (int i = 0; i < lim && shown < 10; i++) {
        const clientinfo_t *ci = &cl.clientinfo[i];
        if (!ci->name[0])
            continue;
        if (shown == 0) {
            R_DrawFill32(x, y, panel_w, 15, COLOR_RGBA(16, 22, 34, (int)(205.0f * alpha)));
            SCR_DrawStringStretch(x + 6, y + 3, 1, UI_LEFT, 48,
                                  "^5CASTER ROSTER   ^9WPN   F/D   PWR",
                                  COLOR_RGBA(255, 255, 255, (int)(245.0f * alpha)), scr.font_pic);
            y += 16;
        }

        const bool is_pov = (i == pov_slot);
        uint8_t team = CompMP_ClassifyClassicTeam(ci->model_name, ci->skin_name, true);
        color_t stripe = COLOR_RGBA(110, 128, 150, (int)(220.0f * alpha));
        if (team == 1u)      stripe = COLOR_RGBA(239, 68, 68, (int)(240.0f * alpha));
        else if (team == 2u) stripe = COLOR_RGBA(59, 130, 246, (int)(240.0f * alpha));
        else if (team == 3u) stripe = COLOR_RGBA(34, 197, 94, (int)(240.0f * alpha));
        else if (team == 4u) stripe = COLOR_RGBA(245, 190, 24, (int)(240.0f * alpha));

        const char *wtag = "--";
        char pwr[24] = "";
        int entnum = i + 1;
        if (entnum > 0 && entnum < MAX_EDICTS && cl_entities[entnum].serverframe == cl.frame.number) {
            const entity_state_t *es = &cl_entities[entnum].current;
            if (es->modelindex2 > 0 && es->modelindex2 < MAX_CLIENTWEAPONMODELS &&
                cl.weaponModels[es->modelindex2][0]) {
                wtag = cm_short_weapon_tag(cl.weaponModels[es->modelindex2]);
            }
            if (es->effects & EF_QUAD)  Q_strlcat(pwr, "^5Q", sizeof(pwr));
            if (es->effects & EF_PENT)  Q_strlcat(pwr, "^1P", sizeof(pwr));
            if (es->effects & EF_FLAG1) Q_strlcat(pwr, "^1F1", sizeof(pwr));
            if (es->effects & EF_FLAG2) Q_strlcat(pwr, "^4F2", sizeof(pwr));
            if (es->effects & EF_COLOR_SHELL) Q_strlcat(pwr, "^2S", sizeof(pwr));
        } else if (is_pov) {
            wtag = cm_short_weapon_tag(cm_current_weapon_model_name());
        }

        const comp_roster_score_t *sc = cm_roster_find(ci->name);
        int frags = sc ? sc->frags : 0;
        int deaths = sc ? sc->deaths : 0;

        color_t row_bg = is_pov
            ? COLOR_RGBA(44, 34, 16, (int)(195.0f * alpha))
            : COLOR_RGBA(10, 14, 20, (int)(168.0f * alpha));
        R_DrawFill32(x, y, panel_w, 13, row_bg);
        R_DrawFill32(x, y, 3, 13, stripe);

        char row[96];
        Q_snprintf(row, sizeof(row), "%c%-13.13s ^3%-2s ^7%2d/%-2d %s",
                   is_pov ? '>' : ' ', ci->name, wtag, frags, deaths, pwr);
        SCR_DrawStringStretch(x + 6, y + 2, 1, UI_LEFT, sizeof(row), row,
                              COLOR_RGBA(235, 240, 248, (int)(240.0f * alpha)), scr.font_pic);
        y += 14;
        shown++;
    }

    if (shown > 0) {
        int hp = cl.frame.ps.stats[STAT_HEALTH];
        int ar = cl.frame.ps.stats[STAT_ARMOR];
        int am = cl.frame.ps.stats[STAT_AMMO];
        char povbuf[64];
        Q_snprintf(povbuf, sizeof(povbuf), "^3POV  ^2HP:%-3d ^3AR:%-3d ^5AM:%-3d", hp, ar, am);
        R_DrawFill32(x, y + 2, panel_w, 14, COLOR_RGBA(14, 20, 30, (int)(195.0f * alpha)));
        SCR_DrawStringStretch(x + 6, y + 5, 1, UI_LEFT, sizeof(povbuf), povbuf,
                              COLOR_RGBA(255, 255, 255, (int)(240.0f * alpha)), scr.font_pic);
    }
}

static void cm_draw_damage_done(int hud_x, int hud_y, int hud_w, int hud_h, float alpha)
{
    int mode = scr_damage_done ? scr_damage_done->integer : 0;
    if (mode <= 0)
        return;

    const int cx = hud_x + hud_w / 2;
    const int cy = hud_y + hud_h / 2;
    if (mode == 1) {
        if (g_match_stats.burst_damage <= 0)
            return;
        unsigned age = cls.realtime - g_match_stats.burst_time_ms;
        if (age > 900u)
            return;
        float fade = (age > 450u) ? (1.0f - (float)(age - 450u) / 450.0f) : 1.0f;
        int dmg = g_match_stats.burst_damage;
        color_t col = (dmg >= 80)
            ? COLOR_RGBA(255, 84, 72, (int)(255.0f * alpha * fade))
            : (dmg >= 30 ? COLOR_RGBA(250, 204, 48, (int)(255.0f * alpha * fade))
                         : COLOR_RGBA(230, 240, 250, (int)(245.0f * alpha * fade)));
        char buf[24];
        Q_snprintf(buf, sizeof(buf), "+%d", dmg);
        SCR_DrawStringStretch(cx + 18, cy - 16, 1, UI_LEFT, sizeof(buf), buf, col, scr.font_pic);
    } else {
        for (int i = 0; i < g_match_stats.popup_count; i++) {
            const comp_dmg_popup_t *p = &g_match_stats.popups[i];
            unsigned age = cls.realtime - p->timestamp_ms;
            if (age > 850u)
                continue;
            float frac = (float)age / 850.0f;
            float fade = 1.0f - frac;
            int dy = (int)(frac * 24.0f) + (g_match_stats.popup_count - 1 - i) * 10;
            color_t col = p->is_kill
                ? COLOR_RGBA(255, 68, 68, (int)(255.0f * alpha * fade))
                : (p->damage >= 80 ? COLOR_RGBA(255, 130, 56, (int)(255.0f * alpha * fade))
                                   : COLOR_RGBA(250, 224, 96, (int)(250.0f * alpha * fade)));
            char buf[24];
            Q_snprintf(buf, sizeof(buf), "+%d%s", p->damage, p->is_kill ? "!" : "");
            SCR_DrawStringStretch(cx + 18, cy - 14 - dy, 1, UI_LEFT, sizeof(buf), buf, col, scr.font_pic);
        }
    }
}

static void cm_draw_match_stats_strip(int hud_x, int hud_y, int hud_h, float alpha)
{
    if (!scr_match_stats || !scr_match_stats->integer)
        return;
    char buf[72];
    Q_snprintf(buf, sizeof(buf), "^3DMG ^7%d  ^2K/D ^7%d/%d  ^5STRK ^7%d",
               g_match_stats.total_damage,
               g_match_stats.frags, g_match_stats.deaths,
               g_match_stats.current_streak);
    int vis = (int)Aspect_VisibleStringLength(buf, sizeof(buf));
    int bw = vis * CONCHAR_WIDTH + 10;
    int x = hud_x + 8;
    int y = hud_y + hud_h - 72;
    R_DrawFill32(x, y, bw, 14, COLOR_RGBA(10, 14, 22, (int)(170.0f * alpha)));
    SCR_DrawStringStretch(x + 5, y + 3, 1, UI_LEFT, sizeof(buf), buf,
                          COLOR_RGBA(255, 255, 255, (int)(240.0f * alpha)), scr.font_pic);
}

static void cm_draw_net_telemetry(int hud_x, int hud_y, int hud_w, float alpha)
{
    if (!scr_net_telemetry || !scr_net_telemetry->integer || cls.demo.playback)
        return;
    int ping = g_net_telemetry.count > 0 ? g_net_telemetry.ping_ms : (int)cls.measure.ping;
    int jit  = g_net_telemetry.jitter_ms;
    int loss = g_net_telemetry.loss_pct;
    int hz   = g_net_telemetry.server_hz > 0 ? g_net_telemetry.server_hz
             : (cl.frametime.time > 0 ? (1000 / cl.frametime.time) : 10);

    const char *pcol = (loss >= 5 || ping >= 120) ? "^1" : ((loss > 0 || jit >= 10 || ping >= 70) ? "^3" : "^2");
    char buf[64];
    Q_snprintf(buf, sizeof(buf), "%s%dms ^9+/-%d %s%d%% ^5%dHz",
               pcol, ping, jit, loss > 0 ? "^1" : "^7", loss, hz);
    int vis = (int)Aspect_VisibleStringLength(buf, sizeof(buf));
    int bw = vis * CONCHAR_WIDTH + 10;
    int x = hud_x + hud_w - bw - 8;
    int y = hud_y + 24;
    R_DrawFill32(x, y, bw, 14, COLOR_RGBA(10, 14, 22, (int)(175.0f * alpha)));
    SCR_DrawStringStretch(x + 5, y + 3, 1, UI_LEFT, sizeof(buf), buf,
                          COLOR_RGBA(255, 255, 255, (int)(240.0f * alpha)), scr.font_pic);
}

void CL_CompMP_DrawOverlays(int hud_x, int hud_y, int hud_w, int hud_h, float alpha)
{
    if (cls.state != ca_active || alpha <= 0.01f)
        return;
    cm_draw_weapon_bar(hud_x, hud_y, hud_w, hud_h, alpha);
    cm_draw_killfeed(hud_x, hud_y, hud_w, alpha);
    cm_draw_strafe_hud(hud_x, hud_y, hud_w, hud_h, alpha);
    cm_draw_damage_done(hud_x, hud_y, hud_w, hud_h, alpha);
    cm_draw_match_stats_strip(hud_x, hud_y, hud_h, alpha);
    cm_draw_net_telemetry(hud_x, hud_y, hud_w, alpha);
    cm_draw_showkeys(hud_x, hud_y, hud_w, hud_h, alpha);
    cm_draw_practice_timers(hud_x, hud_y, alpha);
    cm_draw_caster_hud(hud_x, hud_y, alpha);

    if (CL_CompMP_DemoFreecamActive()) {
        SCR_DrawStringStretch(hud_x + hud_w / 2, hud_y + 38, 1, UI_CENTER, 32,
                              "^5[DEMO FREECAM]",
                              COLOR_RGBA(255, 255, 255, (int)(230.0f * alpha)), scr.font_pic);
    }
}

void CL_CompMP_DrawDemoBookmarks(int bar_x, int bar_y, int bar_w, int bar_h)
{
    if (!cls.demo.playback || g_bookmarks.count == 0 || bar_w <= 4)
        return;
    int best_idx = -1;
    int best_dist = 999999;
    for (int i = 0; i < g_bookmarks.count; i++) {
        float frac = cm_clampf(g_bookmarks.items[i].percent * 0.01f, 0.0f, 1.0f);
        int mx = bar_x + (int)(frac * (float)(bar_w - 2));
        R_DrawFill32(mx, bar_y - 3, 2, bar_h + 6, COLOR_RGBA(255, 210, 48, 255));
        int dist = abs(g_bookmarks.items[i].frame - cls.demo.frames_read);
        if (dist < best_dist) {
            best_dist = dist;
            best_idx = i;
        }
    }
    if (best_idx >= 0 && g_bookmarks.items[best_idx].label[0]) {
        const comp_demo_bookmark_t *b = &g_bookmarks.items[best_idx];
        float frac = cm_clampf(b->percent * 0.01f, 0.0f, 1.0f);
        int mx = bar_x + (int)(frac * (float)(bar_w - 2));
        char tag[64];
        Q_snprintf(tag, sizeof(tag), "^3[%s]", b->label);
        int vis = (int)Aspect_VisibleStringLength(tag, sizeof(tag));
        int tw = vis * CONCHAR_WIDTH + 8;
        int tx = Q_clip(mx - tw / 2, bar_x + 2, bar_x + bar_w - tw - 2);
        int ty = max(2, bar_y - 16);
        R_DrawFill32(tx, ty, tw, 12, COLOR_RGBA(12, 16, 24, 200));
        SCR_DrawStringStretch(tx + 4, ty + 2, 1, UI_LEFT, sizeof(tag), tag,
                              COLOR_RGBA(255, 235, 140, 255), scr.font_pic);
    }
}

const comp_killfeed_t *CL_CompMP_GetKillfeed(void)
{
    return &g_killfeed;
}

const comp_strafe_hud_t *CL_CompMP_GetStrafeHud(void)
{
    return &g_strafe;
}

const comp_practice_timers_t *CL_CompMP_GetPracticeTimers(void)
{
    return &g_practice_timers;
}

const comp_match_stats_t *CL_CompMP_GetMatchStats(void)
{
    return &g_match_stats;
}

const comp_net_telemetry_t *CL_CompMP_GetNetTelemetry(void)
{
    return &g_net_telemetry;
}

size_t CL_CompMP_FormatCurrentAutoRecord(char *out, size_t out_size)
{
    time_t now = time(NULL);
    struct tm tmbuf;
    memset(&tmbuf, 0, sizeof(tmbuf));
#ifdef _WIN32
    localtime_s(&tmbuf, &now);
#else
    localtime_r(&now, &tmbuf);
#endif
    return CompMP_FormatAutoRecordName(
        cl_autorecord_format ? cl_autorecord_format->string : NULL,
        cl.mapname,
        cls.servername[0] ? cls.servername : "local",
        info_name ? info_name->string : "player",
        fs_game ? fs_game->string : "baseq2",
        tmbuf.tm_year + 1900, tmbuf.tm_mon + 1, tmbuf.tm_mday,
        tmbuf.tm_hour, tmbuf.tm_min, tmbuf.tm_sec,
        out, out_size);
}

#endif /* !FNTECH2_COMP_MP_PURE_ONLY */
