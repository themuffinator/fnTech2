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

/*
 * Native Soldier of Fortune (2000) tactical HUD.
 *
 * Uses authentic retail/demo pics/interface2/<name>.m32 and
 * pics/menus/weapons/w_<name>.m32 graphics rendered cleanly on both OpenGL and
 * Vulkan via the shared 2D renderer interface.
 */

#include "sof/sof_hud.h"
#include "sof/sof_game.h"
#include "client.h"

#include <stdio.h>
#include <string.h>

typedef struct {
    bool        loaded;
    qhandle_t   font;
    qhandle_t   frame_health;
    qhandle_t   frame_stealth;
    qhandle_t   frame_bottom;
    qhandle_t   frame_top;
    qhandle_t   health_bar;
    qhandle_t   armor_bar;
    qhandle_t   eye_icon;
    qhandle_t   digits[10];
    qhandle_t   weapon_pics[SOF_WEAP_COUNT];
    qhandle_t   item_pics[SOF_ITEM_COUNT];
} sof_hud_media_t;

static sof_hud_media_t sof_hud;

static qhandle_t SoF_RegOptionalPic(const char *name)
{
    if (!name || !name[0])
        return 0;
    return R_RegisterImage(name, IT_PIC, IF_PERMANENT | IF_OPTIONAL);
}

void HUD_TouchSoFPics(void)
{
    memset(&sof_hud, 0, sizeof(sof_hud));

    sof_hud.font = R_RegisterImage("/pics/console/conchars.m32", IT_FONT, IF_PERMANENT | IF_OPTIONAL);
    if (!sof_hud.font)
        sof_hud.font = scr.font_pic;

    sof_hud.frame_health  = SoF_RegOptionalPic("interface2/frame_health");
    sof_hud.frame_stealth = SoF_RegOptionalPic("interface2/frame_stealth");
    sof_hud.frame_bottom  = SoF_RegOptionalPic("interface2/frame_bottom");
    sof_hud.frame_top     = SoF_RegOptionalPic("interface2/frame_top");
    sof_hud.health_bar    = SoF_RegOptionalPic("interface2/health");
    sof_hud.armor_bar     = SoF_RegOptionalPic("interface2/armor");
    sof_hud.eye_icon      = SoF_RegOptionalPic("interface2/eye");

    for (int i = 0; i < 10; i++) {
        sof_hud.digits[i] = SoF_RegOptionalPic(va("interface2/no_%d", i));
    }

    for (int w = 1; w < SOF_WEAP_COUNT; w++) {
        const sof_weapon_def_t *def = SoF_GetWeaponDef((sof_weapon_id_t)w);
        if (def && def->icon && def->icon[0])
            sof_hud.weapon_pics[w] = SoF_RegOptionalPic(def->icon);
    }

    for (int it = 1; it < SOF_ITEM_COUNT; it++) {
        const char *icon = SoF_ItemIcon((sof_item_id_t)it);
        if (icon && icon[0])
            sof_hud.item_pics[it] = SoF_RegOptionalPic(icon);
    }

    sof_hud.loaded = true;
}

static void SoF_DrawText(int x, int y, int flags, const char *text, color_t color)
{
    qhandle_t font = sof_hud.font ? sof_hud.font : scr.font_pic;
    if (!font || !text || !text[0])
        return;

    size_t len = strlen(text);
    if ((flags & UI_CENTER) == UI_CENTER)
        x -= (int)(len * CONCHAR_WIDTH) / 2;
    else if (flags & UI_RIGHT)
        x -= (int)(len * CONCHAR_WIDTH);

    R_DrawString(x, y, flags & ~(UI_LEFT | UI_RIGHT), len, text, color, font);
}

static void SoF_DrawDigits(int right_x, int y, int value, int digit_h, color_t tint)
{
    if (value < 0)
        value = 0;
    if (value > 9999)
        value = 9999;

    char buf[16];
    int len = Q_snprintf(buf, sizeof(buf), "%d", value);
    int step = (digit_h * 3) / 4;
    int x = right_x - len * step;

    for (int i = 0; i < len; i++) {
        int d = buf[i] - '0';
        if (d >= 0 && d <= 9 && sof_hud.digits[d]) {
            R_DrawStretchPic(x, y, digit_h, digit_h, tint, sof_hud.digits[d]);
        } else {
            char ch[2] = { buf[i], '\0' };
            SoF_DrawText(x + 2, y + (digit_h - CONCHAR_HEIGHT) / 2, UI_DROPSHADOW, ch, tint);
        }
        x += step;
    }
}

static void SoF_DrawTacticalCrosshair(vrect_t r, bool scoped, bool reloading)
{
    int cx = r.x + r.width / 2;
    int cy = r.y + r.height / 2;

    if (scoped) {
        /* Darken outer frame and draw crisp sniper reticle */
        color_t dark = COLOR_RGBA(0, 0, 0, 175);
        int margin_x = r.width / 6;
        int margin_y = r.height / 8;
        R_DrawFill32(r.x, r.y, margin_x, r.height, dark);
        R_DrawFill32(r.x + r.width - margin_x, r.y, margin_x, r.height, dark);
        R_DrawFill32(r.x + margin_x, r.y, r.width - margin_x * 2, margin_y, dark);
        R_DrawFill32(r.x + margin_x, r.y + r.height - margin_y, r.width - margin_x * 2, margin_y, dark);

        color_t line = COLOR_RGBA(20, 22, 20, 230);
        R_DrawFill32(r.x + margin_x, cy, r.width - margin_x * 2, 1, line);
        R_DrawFill32(cx, r.y + margin_y, 1, r.height - margin_y * 2, line);

        /* Mil-dot tick marks */
        for (int t = 1; t <= 4; t++) {
            int d = t * 18;
            R_DrawFill32(cx - d, cy - 3, 1, 7, line);
            R_DrawFill32(cx + d, cy - 3, 1, 7, line);
            R_DrawFill32(cx - 3, cy - d, 7, 1, line);
            R_DrawFill32(cx - 3, cy + d, 7, 1, line);
        }
        R_DrawFill32(cx - 1, cy - 1, 3, 3, COLOR_RGBA(220, 45, 35, 255));
        return;
    }

    static cvar_t *cv_xh = NULL;
    if (!cv_xh) cv_xh = Cvar_FindVar("crosshair");
    if (cv_xh && !cv_xh->integer)
        return;

    static cvar_t *cv_scale = NULL;
    static cvar_t *cv_x     = NULL;
    static cvar_t *cv_y     = NULL;
    static cvar_t *cv_alpha = NULL;
    if (!cv_scale) cv_scale = Cvar_FindVar("ch_scale");
    if (!cv_x)     cv_x     = Cvar_FindVar("ch_x");
    if (!cv_y)     cv_y     = Cvar_FindVar("ch_y");
    if (!cv_alpha) cv_alpha = Cvar_FindVar("ch_alpha");

    float scale = cv_scale ? Q_clipf(cv_scale->value, 0.1f, 9.0f) : 1.0f;
    float alpha = cv_alpha ? Q_clipf(cv_alpha->value, 0.0f, 1.0f) : 1.0f;
    if (cv_x)
        cx += cv_x->integer;
    if (cv_y)
        cy += cv_y->integer;

    color_t ch = reloading ? COLOR_RGBA(230, 170, 50, (byte)Q_rint(200.0f * alpha))
                           : COLOR_RGBA(180, 235, 165, (byte)Q_rint(210.0f * alpha));
    color_t dot = COLOR_RGBA(240, 255, 220, (byte)Q_rint(230.0f * alpha));
    int gap = max(1, Q_rint((reloading ? 7.0f : 4.0f) * scale));
    int len = max(2, Q_rint(6.0f * scale));
    int thick = max(1, Q_rint(scale));
    int half = thick / 2;
    R_DrawFill32(cx - gap - len, cy - half, len, thick, ch);
    R_DrawFill32(cx + gap + 1, cy - half, len, thick, ch);
    R_DrawFill32(cx - half, cy - gap - len, thick, len, ch);
    R_DrawFill32(cx - half, cy + gap + 1, thick, len, ch);
    R_DrawFill32(cx - half, cy - half, thick, thick, dot);
}

void HUD_DrawSoFOverlaysOnly(vrect_t hud_vrect, const player_state_t *ps)
{
    if (!ps)
        return;
    if (!sof_hud.loaded)
        HUD_TouchSoFPics();

    int left = hud_vrect.x;
    int top  = hud_vrect.y;
    int flags = ps->stats[SOF_STAT_FLAGS];
    bool scoped    = (flags & SOF_HUDFLAG_SCOPE) != 0;
    bool nvg       = (flags & SOF_HUDFLAG_NVG) != 0;
    bool flashed   = (flags & SOF_HUDFLAG_FLASHED) != 0;
    bool reloading = (flags & SOF_HUDFLAG_RELOADING) != 0;

    if (nvg) {
        R_DrawFill32(left, top, hud_vrect.width, hud_vrect.height, COLOR_RGBA(25, 165, 55, 68));
    }
    if (flashed) {
        R_DrawFill32(left, top, hud_vrect.width, hud_vrect.height, COLOR_RGBA(245, 250, 255, 190));
    }

    SoF_DrawTacticalCrosshair(hud_vrect, scoped, reloading);
}

void HUD_DrawSoF(vrect_t hud_vrect, const player_state_t *ps)
{
    if (!ps)
        return;
    if (!sof_hud.loaded)
        HUD_TouchSoFPics();

    int left   = hud_vrect.x;
    int top    = hud_vrect.y;
    int right  = hud_vrect.x + hud_vrect.width;
    int bottom = hud_vrect.y + hud_vrect.height;
    int cx     = hud_vrect.x + hud_vrect.width / 2;

    int health        = ps->stats[SOF_STAT_HEALTH];
    int armor         = ps->stats[SOF_STAT_ARMOR];
    int clip          = ps->stats[SOF_STAT_CLIP];
    int reserve       = ps->stats[SOF_STAT_RESERVE];
    int weap_id       = ps->stats[SOF_STAT_WEAPON];
    int item_id       = ps->stats[SOF_STAT_ITEM];
    int item_count    = ps->stats[SOF_STAT_ITEM_COUNT];
    int noise         = ps->stats[SOF_STAT_NOISE];
    int kills         = ps->stats[SOF_STAT_KILLS];
    int total_enemies = ps->stats[SOF_STAT_TOTAL_ENEMIES];
    int flags         = ps->stats[SOF_STAT_FLAGS];
    int hitzone       = ps->stats[SOF_STAT_HITZONE];

    bool scoped    = (flags & SOF_HUDFLAG_SCOPE) != 0;
    bool nvg       = (flags & SOF_HUDFLAG_NVG) != 0;
    bool flashed   = (flags & SOF_HUDFLAG_FLASHED) != 0;
    bool reloading = (flags & SOF_HUDFLAG_RELOADING) != 0;

    /* Full-screen tactical overlays (NVG / Flashpak) */
    if (nvg) {
        R_DrawFill32(left, top, hud_vrect.width, hud_vrect.height, COLOR_RGBA(25, 165, 55, 68));
    }
    if (flashed) {
        R_DrawFill32(left, top, hud_vrect.width, hud_vrect.height, COLOR_RGBA(245, 250, 255, 190));
    }

    /* Tactical crosshair / Sniper scope */
    SoF_DrawTacticalCrosshair(hud_vrect, scoped, reloading);

    /* ------------------------------------------------------------------
     * Bottom-Left: Health & Kevlar Armor panel (pics/interface2/frame_health)
     * ------------------------------------------------------------------ */
    const int pad = 8;
    int hl_x = left + pad;
    int hl_w = 186;
    int hl_h = 44;
    int hl_y = bottom - pad - hl_h;

    R_DrawFill32(hl_x, hl_y, hl_w, hl_h, COLOR_RGBA(12, 16, 14, 175));
    if (sof_hud.frame_health) {
        R_DrawStretchPic(hl_x, hl_y, hl_w, 22, COLOR_RGBA(255, 255, 255, 220), sof_hud.frame_health);
    }

    /* Health bar + readout */
    float hp_frac = Q_clipf((float)health / 100.0f, 0.0f, 1.0f);
    int bar_x = hl_x + 8;
    int bar_w = 112;
    R_DrawFill32(bar_x, hl_y + 7, bar_w, 10, COLOR_RGBA(40, 14, 14, 210));
    if (hp_frac > 0.0f) {
        int fill_w = (int)(bar_w * hp_frac);
        if (sof_hud.health_bar) {
            R_DrawStretchSubPic(bar_x, hl_y + 7, fill_w, 10, 0.0f, 0.0f, hp_frac, 1.0f,
                                COLOR_WHITE, sof_hud.health_bar);
        } else {
            R_DrawFill32(bar_x, hl_y + 7, fill_w, 10, COLOR_RGBA(210, 42, 34, 240));
        }
    }
    color_t hp_col = health <= 25 ? COLOR_RGBA(255, 80, 65, 255) : COLOR_RGBA(230, 240, 215, 255);
    SoF_DrawDigits(hl_x + hl_w - 6, hl_y + 3, health, 18, hp_col);

    /* Armor bar + readout */
    float ar_frac = Q_clipf((float)armor / 100.0f, 0.0f, 1.0f);
    R_DrawFill32(bar_x, hl_y + 25, bar_w, 10, COLOR_RGBA(14, 24, 38, 210));
    if (ar_frac > 0.0f) {
        int fill_w = (int)(bar_w * ar_frac);
        R_DrawFill32(bar_x, hl_y + 25, fill_w, 10, COLOR_RGBA(55, 155, 225, 235));
        if (sof_hud.armor_bar) {
            R_DrawStretchSubPic(bar_x, hl_y + 25, fill_w, 10, 0.0f, 0.0f, ar_frac, 0.5f,
                                COLOR_RGBA(255, 255, 255, 190), sof_hud.armor_bar);
        }
    }
    SoF_DrawDigits(hl_x + hl_w - 8, hl_y + 21, armor, 18, COLOR_RGBA(165, 215, 245, 255));

    /* ------------------------------------------------------------------
     * Top-Left: Stealth / Noise Meter (pics/interface2/frame_stealth + eye)
     * ------------------------------------------------------------------ */
    int st_x = left + pad;
    int st_y = top + pad;
    int st_w = 148;
    int st_h = 22;
    R_DrawFill32(st_x, st_y, st_w, st_h, COLOR_RGBA(12, 16, 14, 155));
    if (sof_hud.frame_stealth) {
        R_DrawStretchPic(st_x, st_y, st_w, st_h, COLOR_RGBA(255, 255, 255, 200), sof_hud.frame_stealth);
    }
    if (sof_hud.eye_icon) {
        color_t eye_tint = noise > 60 ? COLOR_RGBA(255, 95, 65, 245) : COLOR_RGBA(175, 235, 165, 225);
        R_DrawStretchPic(st_x + 4, st_y + 2, 18, 18, eye_tint, sof_hud.eye_icon);
    }
    float noise_frac = Q_clipf((float)noise / 100.0f, 0.0f, 1.0f);
    int nb_x = st_x + 28;
    int nb_w = st_w - 36;
    R_DrawFill32(nb_x, st_y + 7, nb_w, 8, COLOR_RGBA(22, 28, 22, 200));
    if (noise_frac > 0.0f) {
        color_t n_col = noise > 65 ? COLOR_RGBA(235, 70, 45, 235) :
                        noise > 30 ? COLOR_RGBA(235, 190, 55, 235) :
                                     COLOR_RGBA(95, 215, 110, 235);
        R_DrawFill32(nb_x, st_y + 7, (int)(nb_w * noise_frac), 8, n_col);
    }

    /* ------------------------------------------------------------------
     * Bottom-Right: Weapon Icon, Magazine Clip & Reserve Ammo
     * ------------------------------------------------------------------ */
    const sof_weapon_def_t *wdef = SoF_GetWeaponDef((sof_weapon_id_t)weap_id);
    int wp_w = 192;
    int wp_h = 56;
    int wp_x = right - pad - wp_w;
    int wp_y = bottom - pad - wp_h;

    R_DrawFill32(wp_x, wp_y, wp_w, wp_h, COLOR_RGBA(12, 16, 14, 175));
    if (sof_hud.frame_bottom) {
        R_DrawStretchPic(wp_x, wp_y, wp_w, wp_h, COLOR_RGBA(255, 255, 255, 215), sof_hud.frame_bottom);
    }

    if (weap_id > 0 && weap_id < SOF_WEAP_COUNT && sof_hud.weapon_pics[weap_id]) {
        R_DrawStretchPic(wp_x + 8, wp_y + 6, 84, 34, COLOR_WHITE, sof_hud.weapon_pics[weap_id]);
    }
    if (wdef && wdef->short_name) {
        SoF_DrawText(wp_x + 10, wp_y + wp_h - 12, UI_DROPSHADOW, wdef->short_name,
                     COLOR_RGBA(195, 215, 180, 235));
    }

    if (wdef && wdef->uses_ammo) {
        color_t clip_col = (clip == 0) ? COLOR_RGBA(255, 75, 55, 255) : COLOR_RGBA(140, 255, 120, 255);
        SoF_DrawDigits(wp_x + wp_w - 14, wp_y + 10, clip, 20, clip_col);
        char res_buf[24];
        Q_snprintf(res_buf, sizeof(res_buf), "/ %d", reserve);
        SoF_DrawText(wp_x + wp_w - 14, wp_y + 38, UI_RIGHT | UI_DROPSHADOW, res_buf,
                     COLOR_RGBA(185, 210, 185, 240));
    } else if (weap_id == SOF_WEAP_KNIFE) {
        char kbuf[24];
        Q_snprintf(kbuf, sizeof(kbuf), "BLADES: %d", reserve);
        SoF_DrawText(wp_x + wp_w - 10, wp_y + 22, UI_RIGHT | UI_DROPSHADOW, kbuf,
                     COLOR_RGBA(225, 235, 215, 240));
    }

    if (reloading) {
        SoF_DrawText(cx, bottom - 76, UI_CENTER | UI_DROPSHADOW, "RELOADING...",
                     COLOR_RGBA(245, 200, 75, 255));
    }

    /* ------------------------------------------------------------------
     * Top-Right: Tactical Equipment Slot (Medkit / Grenade / C4 / Flashpak / NVG)
     * ------------------------------------------------------------------ */
    if (item_id > 0 && item_id < SOF_ITEM_COUNT) {
        int eq_w = 112;
        int eq_h = 44;
        int eq_x = right - pad - eq_w;
        int eq_y = top + pad;
        R_DrawFill32(eq_x, eq_y, eq_w, eq_h, COLOR_RGBA(12, 16, 14, 165));
        if (sof_hud.frame_top) {
            R_DrawStretchPic(eq_x, eq_y, eq_w, eq_h, COLOR_RGBA(255, 255, 255, 205), sof_hud.frame_top);
        }
        if (sof_hud.item_pics[item_id]) {
            R_DrawStretchPic(eq_x + 6, eq_y + 6, 52, 26, COLOR_WHITE, sof_hud.item_pics[item_id]);
        }
        SoF_DrawDigits(eq_x + eq_w - 6, eq_y + 10, item_count, 18, COLOR_RGBA(230, 240, 215, 245));
        SoF_DrawText(eq_x + 6, eq_y + eq_h - 11, UI_DROPSHADOW, SoF_ItemName((sof_item_id_t)item_id),
                     COLOR_RGBA(175, 205, 175, 230));
    }

    /* Regional Hit-Zone Confirmation Badge */
    if (hitzone > SOF_HITZONE_NONE && hitzone <= SOF_HITZONE_LEG) {
        const char *hz = SoF_HitZoneName((sof_hitzone_t)hitzone);
        if (hz && hz[0]) {
            color_t hz_col = (hitzone == SOF_HITZONE_HEAD || hitzone == SOF_HITZONE_NECK)
                ? COLOR_RGBA(255, 70, 55, 245) : COLOR_RGBA(245, 215, 95, 235);
            SoF_DrawText(cx, top + 28, UI_CENTER | UI_DROPSHADOW, hz, hz_col);
        }
    }

    /* Mission Objectives / Status Overlay */
    if (flags & SOF_HUDFLAG_OBJECTIVES) {
        int ow = 280;
        int oh = 88;
        int ox = cx - ow / 2;
        int oy = top + 52;
        R_DrawFill32(ox, oy, ow, oh, COLOR_RGBA(10, 15, 12, 215));
        R_DrawFill32(ox, oy, ow, 2, COLOR_RGBA(195, 160, 65, 235));
        SoF_DrawText(cx, oy + 8, UI_CENTER | UI_DROPSHADOW, "MISSION OBJECTIVES",
                     COLOR_RGBA(235, 205, 110, 255));
        const char *map_title = cl.configstrings[CS_NAME][0] ? cl.configstrings[CS_NAME] : "Operation Active";
        SoF_DrawText(ox + 12, oy + 26, UI_DROPSHADOW, map_title, COLOR_WHITE);
        SoF_DrawText(ox + 12, oy + 44, UI_DROPSHADOW,
                     va("HOSTILES NEUTRALIZED: %d / %d", kills, total_enemies),
                     COLOR_RGBA(185, 235, 175, 245));
        SoF_DrawText(ox + 12, oy + 62, UI_DROPSHADOW,
                     va("WEAPON: %s   ITEM: %s (%d)",
                        wdef ? wdef->name : "None",
                        SoF_ItemName((sof_item_id_t)item_id), item_count),
                     COLOR_RGBA(190, 205, 195, 235));
    }

    /* Deathmatch / Scoreboard Overlay */
    if (flags & SOF_HUDFLAG_SCOREBOARD) {
        int sw = 240;
        int sh = 64;
        int sx = cx - sw / 2;
        int sy = top + 64;
        R_DrawFill32(sx, sy, sw, sh, COLOR_RGBA(10, 14, 18, 215));
        R_DrawFill32(sx, sy, sw, 2, COLOR_RGBA(180, 65, 45, 235));
        SoF_DrawText(cx, sy + 8, UI_CENTER | UI_DROPSHADOW, "SOLDIER OF FORTUNE - SCOREBOARD",
                     COLOR_RGBA(240, 195, 115, 255));
        SoF_DrawText(sx + 12, sy + 28, UI_DROPSHADOW,
                     va("SCORE: %d   KILLS: %d", ps->stats[SOF_STAT_FRAGS], kills),
                     COLOR_WHITE);
        SoF_DrawText(sx + 12, sy + 44, UI_DROPSHADOW,
                     va("HEALTH: %d   ARMOR: %d", health, armor),
                     COLOR_RGBA(175, 215, 195, 240));
    }
}
