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

You should have received a copy of the GNU General Public License along
with this program; if not, write to the Free Software Foundation, Inc.,
51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.
*/

#include "shared/shared.h"
#include "cgame_classic.h"
#include "daikatana/dk_game.h"

#include <stdio.h>
#include <string.h>

#define DK_CHAR_W       8
#define DK_CHAR_H       8
#define DK_UI_DROPSHADOW BIT(4)

static const char *const dk_rnums[10] = {
    "statusbar/rnum0.bmp",
    "statusbar/rnum1.bmp",
    "statusbar/rnum2.bmp",
    "statusbar/rnum3.bmp",
    "statusbar/rnum4.bmp",
    "statusbar/rnum5.bmp",
    "statusbar/rnum6.bmp",
    "statusbar/rnum7.bmp",
    "statusbar/rnum8.bmp",
    "statusbar/rnum9.bmp",
};

static void DK_HudDrawString(const cgame_q2pro_extended_support_ext_t *cgix,
                             int x, int y, const char *s, color_t color)
{
    if (!cgix || !cgix->DrawCharEx || !s)
        return;
    while (*s) {
        cgix->DrawCharEx(x, y, DK_UI_DROPSHADOW, (unsigned char)*s++, color);
        x += DK_CHAR_W;
    }
}

static void DK_HudDrawNumber(const cgame_import_t *cgi,
                             const cgame_q2pro_extended_support_ext_t *cgix,
                             int right_x, int y, int value, int digit_w, int digit_h,
                             color_t fallback_color)
{
    char buf[16];
    Q_snprintf(buf, sizeof(buf), "%d", value);
    int len = (int)strlen(buf);
    int x = right_x - len * digit_w;

    int pw = 0, ph = 0;
    cgi->Draw_GetPicSize(&pw, &ph, dk_rnums[0]);
    bool use_rnums = (pw > 0 && ph > 0);

    for (int i = 0; i < len; i++) {
        char c = buf[i];
        if (use_rnums && c >= '0' && c <= '9') {
            cgi->SCR_DrawPic(x, y, digit_w, digit_h, dk_rnums[c - '0']);
        } else {
            cgix->DrawCharEx(x, y + (digit_h - DK_CHAR_H) / 2, DK_UI_DROPSHADOW,
                             (unsigned char)c, fallback_color);
        }
        x += digit_w;
    }
}

static void DK_HudDrawPicScaled(const cgame_import_t *cgi, int x, int y, int w, int h,
                                const char *pic)
{
    int pw = 0, ph = 0;
    cgi->Draw_GetPicSize(&pw, &ph, pic);
    if (pw > 0 && ph > 0)
        cgi->SCR_DrawPic(x, y, w, h, pic);
}

void DK_TouchHudPics(const cgame_import_t *cgi)
{
    if (!cgi)
        return;
    for (int i = 0; i < 10; i++)
        cgi->Draw_RegisterPic(dk_rnums[i]);

    cgi->Draw_RegisterPic("statusbar/bottom_1.tga");
    cgi->Draw_RegisterPic("statusbar/bottom_2_0a.tga");
    cgi->Draw_RegisterPic("statusbar/bottom_3.tga");
    cgi->Draw_RegisterPic("statusbar/healthicon.bmp");
    cgi->Draw_RegisterPic("statusbar/armoricon.bmp");
    cgi->Draw_RegisterPic("statusbar/ammoicon.bmp");
    cgi->Draw_RegisterPic("statusbar/explevicon.bmp");
    cgi->Draw_RegisterPic("statusbar/fragicon.bmp");
    cgi->Draw_RegisterPic("statusbar/hiro.tga");
    cgi->Draw_RegisterPic("statusbar/superfly.tga");
    cgi->Draw_RegisterPic("statusbar/mikiko.tga");
    cgi->Draw_RegisterPic("statusbar/weapn_win.tga");
    cgi->Draw_RegisterPic("statusbar/skill_window.tga");
    cgi->Draw_RegisterPic("statusbar/command_window.tga");
}

void DK_DrawHud(const cgame_import_t *cgi,
                const cgame_q2pro_extended_support_ext_t *cgix,
                vrect_t hud_vrect, const player_state_t *ps)
{
    if (!cgi || !cgix || !ps)
        return;

    const int left   = hud_vrect.x;
    const int top    = hud_vrect.y;
    const int right  = hud_vrect.x + hud_vrect.width;
    const int bottom = hud_vrect.y + hud_vrect.height;
    const int cx     = left + hud_vrect.width / 2;

    const int health       = ps->stats[STAT_HEALTH];
    const int armor        = ps->stats[STAT_ARMOR];
    const int ammo         = ps->stats[STAT_AMMO];
    const int frags        = ps->stats[STAT_FRAGS];
    const int episode      = Q_clip(ps->stats[DK_STAT_EPISODE], 1, 4);
    const int weap_id      = ps->stats[DK_STAT_WEAPON_ID];
    const int weap_slot    = ps->stats[DK_STAT_WEAPON_SLOT];
    const uint32_t owned   = ((uint32_t)(uint16_t)ps->stats[DK_STAT_WEAPONS_LO]) |
                             (((uint32_t)(uint16_t)ps->stats[DK_STAT_WEAPONS_HI]) << 16);
    const int xp           = ps->stats[DK_STAT_XP];
    const int xp_level     = ps->stats[DK_STAT_XP_LEVEL];
    const int boost_pts    = ps->stats[DK_STAT_BOOST_POINTS];
    const int savegems     = ps->stats[DK_STAT_SAVEGEMS];
    const int sf_hp        = ps->stats[DK_STAT_SUPERFLY_HP];
    const int mk_hp        = ps->stats[DK_STAT_MIKIKO_HP];
    const int sk_cmd       = ps->stats[DK_STAT_SIDEKICK_CMD];
    const bool is_dm       = ps->stats[DK_STAT_DEATHMATCH] != 0;

    const color_t c_gold   = COLOR_RGBA(240, 205, 110, 255);
    const color_t c_emerald = COLOR_RGBA(110, 230, 155, 255);
    const color_t c_steel  = COLOR_RGBA(190, 205, 220, 255);
    const color_t c_dim    = COLOR_RGBA(130, 140, 150, 220);
    const color_t c_red    = COLOR_RGBA(240, 95, 85, 255);

    /* ---- Bottom-Center Daikatana Status Bar (3x 128x128 tiles -> 4 glass windows + center medallion) ---- */
    const int tile_w  = 104;
    const int tile_h  = 64;
    const int bar_w   = tile_w * 3;
    const int bar_x   = cx - bar_w / 2;
    const int bar_y   = bottom - tile_h - 4;

    DK_HudDrawPicScaled(cgi, bar_x + tile_w * 0, bar_y, tile_w, tile_h, "statusbar/bottom_1.tga");
    DK_HudDrawPicScaled(cgi, bar_x + tile_w * 1, bar_y, tile_w, tile_h, "statusbar/bottom_2_0a.tga");
    DK_HudDrawPicScaled(cgi, bar_x + tile_w * 2, bar_y, tile_w, tile_h, "statusbar/bottom_3.tga");

    /* Hiro portrait tucked beside the left edge of the status bar */
    const int portrait_sz = 44;
    if (bar_x >= left + portrait_sz + 8) {
        DK_HudDrawPicScaled(cgi, bar_x - portrait_sz - 8, bottom - portrait_sz - 6,
                            portrait_sz, portrait_sz, "statusbar/hiro.tga");
    }

    const int num_y   = bar_y + 44;
    const int icon_y  = bar_y + 44;
    const int lbl_y   = bar_y + 18;

    /* Window 1 (far-left): Armor */
    DK_HudDrawPicScaled(cgi, bar_x + 8, icon_y, 13, 13, "statusbar/armoricon.bmp");
    DK_HudDrawNumber(cgi, cgix, bar_x + 62, num_y, armor, 9, 13, c_steel);
    DK_HudDrawString(cgix, bar_x + 14, lbl_y, "ARMOR", c_dim);

    /* Window 2 (mid-left): Health */
    DK_HudDrawPicScaled(cgi, bar_x + 74, icon_y, 13, 13, "statusbar/healthicon.bmp");
    DK_HudDrawNumber(cgi, cgix, bar_x + 128, num_y, health, 9, 13,
                     health <= 25 ? c_red : c_emerald);
    DK_HudDrawString(cgix, bar_x + 76, lbl_y, "HEALTH", c_dim);

    /* Window 3 (mid-right): Ammo (or Melee indicator) */
    const dk_weapon_static_t *winfo = DK_GetStaticWeaponInfo(weap_id);
    DK_HudDrawPicScaled(cgi, bar_x + 182, icon_y, 13, 13, "statusbar/ammoicon.bmp");
    if (winfo && winfo->ammo_classname) {
        DK_HudDrawNumber(cgi, cgix, bar_x + 236, num_y, ammo, 9, 13, c_gold);
    } else {
        DK_HudDrawString(cgix, bar_x + 206, num_y + 3, "INF", c_emerald);
    }
    DK_HudDrawString(cgix, bar_x + 190, lbl_y, "AMMO", c_dim);

    /* Window 4 (far-right): Level / XP (or Frags in Deathmatch) */
    if (is_dm) {
        DK_HudDrawPicScaled(cgi, bar_x + 248, icon_y, 13, 13, "statusbar/fragicon.bmp");
        DK_HudDrawNumber(cgi, cgix, bar_x + 300, num_y, frags, 9, 13, c_gold);
        DK_HudDrawString(cgix, bar_x + 252, lbl_y, "FRAGS", c_dim);
    } else {
        DK_HudDrawPicScaled(cgi, bar_x + 248, icon_y, 13, 13, "statusbar/explevicon.bmp");
        DK_HudDrawNumber(cgi, cgix, bar_x + 300, num_y, xp_level, 9, 13, c_gold);
        DK_HudDrawString(cgix, bar_x + 252, lbl_y,
                         va("XP:%d", xp), c_dim);
    }

    /* Active weapon label & 7-slot weapon strip just above status bar */
    if (winfo && winfo->display_name && winfo->display_name[0]) {
        int nlen = (int)strlen(winfo->display_name) * DK_CHAR_W;
        DK_HudDrawString(cgix, cx - nlen / 2, bar_y + 2, winfo->display_name, c_gold);
    }

    {
        char strip[64];
        int sx = cx - 7 * 14;
        int sy = bar_y - 10;
        for (int s = 0; s < 7; s++) {
            int wid = DK_FindWeaponForEpisodeSlot(episode, s);
            bool has = (wid != DK_WEAP_NONE) && ((owned & BIT(wid)) != 0);
            bool active = (s == weap_slot);
            if (s == 6)
                Q_snprintf(strip, sizeof(strip), active ? "[DK]" : " DK ");
            else
                Q_snprintf(strip, sizeof(strip), active ? "[%d]" : " %d ", s + 1);
            color_t col = active ? c_gold : (has ? c_emerald : c_dim);
            DK_HudDrawString(cgix, sx + s * 28, sy, strip, col);
        }
    }

    /* Save Gems & Boost Points badge (bottom-right) */
    if (!is_dm) {
        int rx = right - 124;
        int ry = bottom - 28;
        DK_HudDrawString(cgix, rx, ry, va("GEMS: %d", savegems), c_emerald);
        if (boost_pts > 0) {
            DK_HudDrawString(cgix, rx, ry - 12, va("BOOST +%d", boost_pts), c_gold);
        } else {
            DK_HudDrawString(cgix, rx, ry - 12, va("EPISODE %d", episode), c_steel);
        }
    }

    /* Sidekick status portraits (left, below console notify area) when active */
    int sky = top + 48;
    const char *cmd_label = (sk_cmd == 1) ? "STAY" : (sk_cmd == 2) ? "ATTACK" : "FOLLOW";
    if (sf_hp > 0) {
        DK_HudDrawPicScaled(cgi, left + 8, sky, 32, 32, "statusbar/superfly.tga");
        DK_HudDrawString(cgix, left + 44, sky + 4, va("SUPERFLY %d", sf_hp), c_gold);
        DK_HudDrawString(cgix, left + 44, sky + 16, cmd_label, c_emerald);
        sky += 38;
    }
    if (mk_hp > 0) {
        DK_HudDrawPicScaled(cgi, left + 8, sky, 32, 32, "statusbar/mikiko.tga");
        DK_HudDrawString(cgix, left + 44, sky + 4, va("MIKIKO %d", mk_hp), c_gold);
        DK_HudDrawString(cgix, left + 44, sky + 16, cmd_label, c_emerald);
    }

    /* Scoreboard / Character Sheet overlay when TAB/inven toggled */
    if (ps->stats[STAT_LAYOUTS] & 1) {
        int bx = cx - 120;
        int by = top + 48;
        const char *map_title = cgi->get_configstring(CS_NAME);
        DK_HudDrawPicScaled(cgi, bx - 8, by - 8, 256, 128, "statusbar/weapn_win.tga");
        DK_HudDrawString(cgix, bx + 4, by,
                         va("DAIKATANA - EPISODE %d", episode), c_gold);
        if (map_title && *map_title)
            DK_HudDrawString(cgix, bx + 4, by + 12, map_title, c_steel);
        DK_HudDrawString(cgix, bx + 4, by + 28,
                         va("KILLS: %d/%d   SECRETS: %d/%d",
                            ps->stats[DK_STAT_MONSTERS_KILLED],
                            ps->stats[DK_STAT_MONSTERS_TOTAL],
                            ps->stats[DK_STAT_SECRETS_FOUND],
                            ps->stats[DK_STAT_SECRETS_TOTAL]), c_emerald);
        DK_HudDrawString(cgix, bx + 4, by + 42,
                         va("LEVEL: %d   XP: %d   BOOST PTS: %d",
                            xp_level, xp, boost_pts), c_gold);
        DK_HudDrawString(cgix, bx + 4, by + 56,
                         va("PWR:%d ATK:%d SPD:%d ACR:%d VIT:%d",
                            ps->stats[DK_STAT_BOOST_POWER],
                            ps->stats[DK_STAT_BOOST_ATTACK],
                            ps->stats[DK_STAT_BOOST_SPEED],
                            ps->stats[DK_STAT_BOOST_ACRO],
                            ps->stats[DK_STAT_BOOST_VITALITY]), c_steel);
        DK_HudDrawString(cgix, bx + 4, by + 72,
                         va("SAVE GEMS: %d", savegems), c_emerald);
    }
}
