/*
===========================================================================
Copyright (C) 1997-1998 Raven Software Corp.
Copyright (C) 2026 fnTech2 contributors

This file is part of fnTech2.

fnTech2 is free software; you can redistribute it and/or modify it under the
terms of the GNU General Public License as published by the Free Software
Foundation; either version 2 of the License, or (at your option) any later
version.
===========================================================================
*/

#include "q1/h2_defs.h"
#include "q1/hw_defs.h"
#include "q1/q1_client.h"
#include "q1/q1_wad.h"
#include "client/client.h"
#include "client/sound/sound.h"
#include "common/cmd.h"
#include "common/common.h"
#include "common/cvar.h"
#include "common/game_profile.h"
#include "refresh/refresh.h"

#include <stdio.h>
#include <string.h>

static int      h2_inv_cur_item;
static double   h2_inv_show_time;
static bool     h2_show_extra_info;
static bool     h2_show_info_plaque;
static bool     h2_sbar_inited;

/* Cached Hexen II status bar .lmp pictures (0 if missing in minimal/synthetic fixture) */
static qhandle_t h2_pic_topbar1;
static qhandle_t h2_pic_topbar2;
static qhandle_t h2_pic_topbumpl;
static qhandle_t h2_pic_topbumpm;
static qhandle_t h2_pic_topbumpr;
static qhandle_t h2_pic_btmbar1;
static qhandle_t h2_pic_btmbar2;
static qhandle_t h2_pic_hpchain;
static qhandle_t h2_pic_hpgem;
static qhandle_t h2_pic_chnlcov;
static qhandle_t h2_pic_chnrcov;
static qhandle_t h2_pic_bmana;
static qhandle_t h2_pic_bmanacov;
static qhandle_t h2_pic_gmana;
static qhandle_t h2_pic_gmanacov;
static qhandle_t h2_pic_bmmana;
static qhandle_t h2_pic_gmmana;
static qhandle_t h2_pic_artisel;
static qhandle_t h2_pic_arti[H2_NUM_ARTIFACTS];
static qhandle_t h2_pic_armor[4];
static qhandle_t h2_pic_cport[H2_NUM_CLASSES];
static qhandle_t h2_pic_num[10];
static qhandle_t h2_pic_minus;

static void H2_InvLeft_f(void)
{
    h2_inv_show_time = q1_cl.time;
    S_StartLocalSound("misc/invmove.wav");
    for (int tries = 0; tries < H2_NUM_ARTIFACTS; tries++) {
        h2_inv_cur_item--;
        if (h2_inv_cur_item < 0) h2_inv_cur_item = H2_NUM_ARTIFACTS - 1;
        if (q1_cl.stats[H2_STAT_CNT_FIRST + h2_inv_cur_item] > 0) {
            break;
        }
    }
    if (Com_GameIsHexenWorld()) {
        HW_CL_SelectInventory(h2_inv_cur_item + 1);
    }
}

static void H2_InvRight_f(void)
{
    h2_inv_show_time = q1_cl.time;
    S_StartLocalSound("misc/invmove.wav");
    for (int tries = 0; tries < H2_NUM_ARTIFACTS; tries++) {
        h2_inv_cur_item++;
        if (h2_inv_cur_item >= H2_NUM_ARTIFACTS) h2_inv_cur_item = 0;
        if (q1_cl.stats[H2_STAT_CNT_FIRST + h2_inv_cur_item] > 0) {
            break;
        }
    }
    if (Com_GameIsHexenWorld()) {
        HW_CL_SelectInventory(h2_inv_cur_item + 1);
    }
}

static void H2_InvUse_f(void)
{
    if (q1_cl.stats[H2_STAT_CNT_FIRST + h2_inv_cur_item] > 0) {
        Cbuf_AddText(&cmd_buffer, va("impulse %d\n", 100 + h2_inv_cur_item));
    }
}

static void H2_ShowInfo_Down_f(void)  { h2_show_extra_info = true; }
static void H2_ShowInfo_Up_f(void)    { h2_show_extra_info = false; }
static void H2_InfoPlaque_Down_f(void) { h2_show_info_plaque = true; }
static void H2_InfoPlaque_Up_f(void)   { h2_show_info_plaque = false; }

static void H2_WhiteFlash_f(void)
{
    q1_cl.cshifts[Q1_CSHIFT_BONUS].destcolor[0] = 255;
    q1_cl.cshifts[Q1_CSHIFT_BONUS].destcolor[1] = 255;
    q1_cl.cshifts[Q1_CSHIFT_BONUS].destcolor[2] = 255;
    q1_cl.cshifts[Q1_CSHIFT_BONUS].percent = 180;
}

void H2_Sbar_ToggleBar(void)
{
    q1_cl.h2_statbar_hidden = !q1_cl.h2_statbar_hidden;
}

void H2_Sbar_SetPlaque(const char *text)
{
    if (!text || !text[0]) {
        q1_cl.h2_plaque_text[0] = '\0';
        q1_cl.h2_plaque_time = 0.0;
        return;
    }
    Q_strlcpy(q1_cl.h2_plaque_text, text, sizeof(q1_cl.h2_plaque_text));
    q1_cl.h2_plaque_time = q1_cl.time + 5.0;
}

void H2_Sbar_RegisterMedia(void)
{
    h2_pic_topbar1  = Q1_RegisterLmpPic("gfx/topbar1.lmp", true);
    h2_pic_topbar2  = Q1_RegisterLmpPic("gfx/topbar2.lmp", true);
    h2_pic_topbumpl = Q1_RegisterLmpPic("gfx/topbumpl.lmp", true);
    h2_pic_topbumpm = Q1_RegisterLmpPic("gfx/topbumpm.lmp", true);
    h2_pic_topbumpr = Q1_RegisterLmpPic("gfx/topbumpr.lmp", true);
    h2_pic_btmbar1  = Q1_RegisterLmpPic("gfx/btmbar1.lmp", true);
    h2_pic_btmbar2  = Q1_RegisterLmpPic("gfx/btmbar2.lmp", true);
    h2_pic_hpchain  = Q1_RegisterLmpPic("gfx/hpchain.lmp", true);
    h2_pic_hpgem    = Q1_RegisterLmpPic("gfx/hpgem.lmp", true);
    h2_pic_chnlcov  = Q1_RegisterLmpPic("gfx/chnlcov.lmp", true);
    h2_pic_chnrcov  = Q1_RegisterLmpPic("gfx/chnrcov.lmp", true);
    h2_pic_bmana    = Q1_RegisterLmpPic("gfx/bmana.lmp", true);
    h2_pic_bmanacov = Q1_RegisterLmpPic("gfx/bmanacov.lmp", true);
    h2_pic_gmana    = Q1_RegisterLmpPic("gfx/gmana.lmp", true);
    h2_pic_gmanacov = Q1_RegisterLmpPic("gfx/gmanacov.lmp", true);
    h2_pic_bmmana   = Q1_RegisterLmpPic("gfx/bmmana.lmp", true);
    h2_pic_gmmana   = Q1_RegisterLmpPic("gfx/gmmana.lmp", true);
    h2_pic_artisel  = Q1_RegisterLmpPic("gfx/artisel.lmp", true);

    for (int i = 0; i < H2_NUM_ARTIFACTS; i++) {
        h2_pic_arti[i] = Q1_RegisterLmpPic(va("gfx/arti%02d.lmp", i), true);
    }
    for (int i = 0; i < 4; i++) {
        h2_pic_armor[i] = Q1_RegisterLmpPic(va("gfx/armor%d.lmp", i + 1), true);
    }
    for (int i = 0; i < H2_NUM_CLASSES; i++) {
        h2_pic_cport[i] = Q1_RegisterLmpPic(va("gfx/cport%d.lmp", i + 1), true);
    }
    for (int i = 0; i < 10; i++) {
        h2_pic_num[i] = Q1_RegisterLmpPic(va("gfx/num_%d.lmp", i), true);
    }
    h2_pic_minus = Q1_RegisterLmpPic("gfx/num_minus.lmp", true);
}

void H2_Sbar_Init(void)
{
    if (h2_sbar_inited) {
        return;
    }
    h2_sbar_inited = true;
    Cmd_AddCommand("invleft", H2_InvLeft_f);
    Cmd_AddCommand("invright", H2_InvRight_f);
    Cmd_AddCommand("invuse", H2_InvUse_f);
    Cmd_AddCommand("+showinfo", H2_ShowInfo_Down_f);
    Cmd_AddCommand("-showinfo", H2_ShowInfo_Up_f);
    Cmd_AddCommand("+infoplaque", H2_InfoPlaque_Down_f);
    Cmd_AddCommand("-infoplaque", H2_InfoPlaque_Up_f);
    Cmd_AddCommand("wf", H2_WhiteFlash_f);
    Cbuf_AddText(&cmd_buffer, "alias +crouch \"impulse 22\"\nalias -crouch \"impulse 22\"\n");
}

static void H2_DrawScaledPic(int vx, int vy, int vw, int vh, qhandle_t pic,
                             int base_x, int base_y, float scale)
{
    if (!pic) return;
    int x = base_x + (int)(vx * scale);
    int y = base_y + (int)(vy * scale);
    int w = (int)(vw * scale + 0.5f);
    int h = (int)(vh * scale + 0.5f);
    R_DrawStretchPic(x, y, w, h, COLOR_WHITE, pic);
}

static void H2_DrawStringScaled(int x, int y, int sc, const char *text, color_t col)
{
    qhandle_t font = Q1_GetConcharsFont();
    if (!font || !text) return;
    if (sc < 1) sc = 1;
    int ch = 8 * sc;
    int px = x;
    while (*text) {
        unsigned char c = (unsigned char)*text++;
        R_DrawStretchChar(px, y, ch, ch, 0, c, col, font);
        px += ch;
    }
}

static void H2_DrawStringAt(int x, int y, const char *text, color_t col)
{
    H2_DrawStringScaled(x, y, max(1, r_config.width / 640), text, col);
}

static void H2_DrawNum(int vx, int vy, int num, int digits,
                       int base_x, int base_y, float scale)
{
    char str[16];
    Q_snprintf(str, sizeof(str), "%d", num);
    int l = (int)strlen(str);
    if (l > digits) l = digits;

    if (h2_pic_num[0]) {
        int x = vx;
        if (l < digits) {
            x += ((digits - l) * 13) / 2;
        }
        for (int i = 0; str[i]; i++) {
            qhandle_t p = (str[i] == '-') ? h2_pic_minus
                          : (str[i] >= '0' && str[i] <= '9') ? h2_pic_num[str[i] - '0'] : 0;
            if (p) {
                H2_DrawScaledPic(x, vy, 12, 16, p, base_x, base_y, scale);
            }
            x += 13;
        }
    } else {
        H2_DrawStringAt(base_x + (int)(vx * scale), base_y + (int)(vy * scale),
                        str, COLOR_RGBA(245, 220, 140, 255));
    }
}

static void HW_Sbar_DrawSiegeOverlay(int sw, float scale)
{
    const hw_siege_state_t *siege = HW_CL_GetSiegeState();
    if (!siege || !siege->active) {
        return;
    }

    int tsc = max(1, (int)(scale + 0.5f));
    double match_t = q1_cl.time + siege->server_time_offset;
    if (match_t < 0.0) match_t = 0.0;
    int disp_sec = (siege->timelimit_sec > 0)
                       ? max(0, siege->timelimit_sec - (int)match_t)
                       : (int)match_t;
    int mins = disp_sec / 60;
    int secs = disp_sec % 60;

    char line1[160];
    if (siege->fraglimit > 0) {
        Q_snprintf(line1, sizeof(line1),
                   "SIEGE  TIME %02d:%02d   DEF LOSS:%d/%d   ATT LOSS:%d/%d",
                   mins, secs, siege->def_losses, siege->fraglimit,
                   siege->att_losses, siege->fraglimit);
    } else {
        Q_snprintf(line1, sizeof(line1),
                   "SIEGE  TIME %02d:%02d   DEF LOSS:%d   ATT LOSS:%d",
                   mins, secs, siege->def_losses, siege->att_losses);
    }

    char line2[160];
    line2[0] = '\0';
    if (siege->keyholder >= 0 && siege->keyholder < HW_MAX_CLIENTS) {
        const hw_player_info_t *kh = HW_CL_GetPlayerInfo(siege->keyholder);
        if (kh && kh->name[0]) {
            Q_strlcat(line2, va("KEYHOLDER: %s   ", kh->name), sizeof(line2));
        }
    }
    if (siege->doc >= 0 && siege->doc < HW_MAX_CLIENTS) {
        const hw_player_info_t *dc = HW_CL_GetPlayerInfo(siege->doc);
        if (dc && dc->name[0]) {
            Q_strlcat(line2, va("CROWN DEFENDER: %s", dc->name), sizeof(line2));
        }
    }

    int cols = max((int)strlen(line1), (int)strlen(line2));
    int bw = min(sw - 16, (cols + 4) * 8 * tsc);
    int bh = (line2[0] ? 32 : 20) * tsc;
    int bx = (sw - bw) / 2;
    int by = 20 * tsc;

    R_DrawFill32(bx, by, bw, bh, COLOR_RGBA(22, 14, 16, 224));
    R_DrawFill32(bx, by, bw, 2 * tsc, COLOR_RGBA(205, 160, 62, 255));
    R_DrawFill32(bx, by + bh - 2 * tsc, bw, 2 * tsc, COLOR_RGBA(140, 102, 38, 255));

    int x1 = bx + (bw - (int)strlen(line1) * 8 * tsc) / 2;
    H2_DrawStringScaled(x1, by + 6 * tsc, tsc, line1, COLOR_RGBA(250, 226, 152, 255));
    if (line2[0]) {
        int x2 = bx + (bw - (int)strlen(line2) * 8 * tsc) / 2;
        H2_DrawStringScaled(x2, by + 18 * tsc, tsc, line2, COLOR_RGBA(168, 224, 255, 255));
    }
}

static void HW_Sbar_DrawScoreboard(int sw, int sh, float scale)
{
    int tsc = max(1, (int)(scale + 0.5f));
    const hw_siege_state_t *siege = HW_CL_GetSiegeState();
    bool is_siege = siege && siege->active;

    int order[HW_MAX_CLIENTS];
    int count = 0;
    for (int i = 0; i < HW_MAX_CLIENTS; i++) {
        const hw_player_info_t *pi = HW_CL_GetPlayerInfo(i);
        if (pi && pi->name[0]) {
            order[count++] = i;
        }
    }
    for (int i = 0; i < count; i++) {
        for (int j = i + 1; j < count; j++) {
            const hw_player_info_t *a = HW_CL_GetPlayerInfo(order[i]);
            const hw_player_info_t *b = HW_CL_GetPlayerInfo(order[j]);
            if (a && b && b->frags > a->frags) {
                int tmp = order[i];
                order[i] = order[j];
                order[j] = tmp;
            }
        }
    }

    int max_rows = min(count, 16);
    int panel_cols = 54;
    int pw = min(sw - 24, panel_cols * 8 * tsc);
    int ph = min(sh - 48, (54 + max(1, max_rows) * 12) * tsc);
    int px = (sw - pw) / 2;
    int py = (sh - ph) / 2 - 12 * tsc;
    if (py < 42 * tsc) py = 42 * tsc;

    R_DrawFill32(px, py, pw, ph, COLOR_RGBA(18, 11, 13, 232));
    R_DrawFill32(px, py, pw, 2 * tsc, COLOR_RGBA(212, 168, 66, 255));
    R_DrawFill32(px, py + ph - 2 * tsc, pw, 2 * tsc, COLOR_RGBA(146, 106, 40, 255));
    R_DrawFill32(px, py, 2 * tsc, ph, COLOR_RGBA(146, 106, 40, 255));
    R_DrawFill32(px + pw - 2 * tsc, py, 2 * tsc, ph, COLOR_RGBA(146, 106, 40, 255));

    const char *map_val = HW_CL_GetServerInfoValue("map");
    char title[96];
    Q_snprintf(title, sizeof(title), "HEXENWORLD RANKINGS - %s (%s)",
               (map_val && map_val[0]) ? map_val : (q1_cl.levelname[0] ? q1_cl.levelname : "arena"),
               is_siege ? "SIEGE" : "DEATHMATCH");
    int tx = px + (pw - (int)strlen(title) * 8 * tsc) / 2;
    H2_DrawStringScaled(tx, py + 8 * tsc, tsc, title, COLOR_RGBA(252, 220, 112, 255));

    const char *hdr = "  PING TIME FRAGS CLASS       TEAM  NAME";
    H2_DrawStringScaled(px + 10 * tsc, py + 24 * tsc, tsc, hdr, COLOR_RGBA(184, 168, 132, 255));
    R_DrawFill32(px + 8 * tsc, py + 34 * tsc, pw - 16 * tsc, max(1, tsc), COLOR_RGBA(140, 102, 38, 220));

    double now = HW_CL_GetRealTime();
    int y = py + 40 * tsc;
    for (int r = 0; r < max_rows; r++) {
        int slot = order[r];
        const hw_player_info_t *pi = HW_CL_GetPlayerInfo(slot);
        if (!pi) continue;
        int mins = max(0, (int)((now - pi->entertime) / 60.0));
        const char *team_str = pi->spectator ? "SPEC"
                             : (is_siege ? (pi->siege_team == 1 ? "DEF" : (pi->siege_team == 2 ? "ATT" : "-"))
                                         : (pi->team[0] ? pi->team : "-"));
        bool is_me = (slot == q1_cl.viewentity - 1);

        char row[96];
        Q_snprintf(row, sizeof(row), "%c %4d %4d %5d %-11s %-5.5s %.16s",
                   is_me ? '>' : ' ',
                   Q_clip(pi->ping, 0, 9999),
                   Q_clip(mins, 0, 9999),
                   pi->frags,
                   H2_ClassName(pi->playerclass),
                   team_str,
                   pi->name);

        color_t col = is_me ? COLOR_RGBA(255, 232, 128, 255)
                            : (pi->spectator ? COLOR_RGBA(156, 164, 178, 255)
                                             : (pi->siege_team == 1 ? COLOR_RGBA(158, 214, 255, 255)
                                                                    : (pi->siege_team == 2 ? COLOR_RGBA(255, 168, 142, 255)
                                                                                           : COLOR_RGBA(232, 220, 194, 255))));
        H2_DrawStringScaled(px + 10 * tsc, y, tsc, row, col);
        y += 12 * tsc;
    }
}

void H2_Sbar_Draw(void)
{
    if (!q1_cl.worldmodel) {
        return;
    }

    int sw = r_config.width;
    int sh = r_config.height;
    if (sw <= 0 || sh <= 0) return;

    float scale = (float)sw / 640.0f;
    if (scale < 1.0f) scale = 1.0f;
    if (scale > 4.0f) scale = 4.0f;

    if (Com_GameIsHexenWorld()) {
        HW_Sbar_DrawSiegeOverlay(sw, scale);
    }

    if (q1_cl.intermission) {
        if (Com_GameIsHexenWorld()) {
            HW_Sbar_DrawScoreboard(sw, sh, scale);
        }
        return;
    }

    int bar_w = (int)(320.0f * scale);
    int bar_h = (int)(46.0f * scale);
    int extra_h = h2_show_extra_info ? (int)(98.0f * scale) : 0;
    int base_x = (sw - bar_w) / 2;
    int base_y = sh - bar_h - extra_h;

    int health    = q1_cl.stats[Q1_STAT_HEALTH];
    int maxhealth = q1_cl.stats[H2_STAT_MAXHEALTH];
    if (maxhealth <= 0) maxhealth = 100;
    int bluemana  = q1_cl.stats[H2_STAT_BLUEMANA];
    int greenmana = q1_cl.stats[H2_STAT_GREENMANA];
    int maxmana   = q1_cl.stats[H2_STAT_MAXMANA];
    if (maxmana <= 0) maxmana = 100;
    int pclass    = q1_cl.stats[H2_STAT_PLAYERCLASS];
    int max_cls   = Com_GameIsHexenWorld() ? HW_MAX_PLAYER_CLASS : H2_NUM_CLASSES;
    if (pclass < 1 || pclass > max_cls) pclass = 1;
    int armors[4] = {
        q1_cl.stats[H2_STAT_ARMOUR1],
        q1_cl.stats[H2_STAT_ARMOUR2],
        q1_cl.stats[H2_STAT_ARMOUR3],
        q1_cl.stats[H2_STAT_ARMOUR4]
    };
    int ac = H2_CalcArmorValue(pclass, armors);

    /* Ensure an owned artifact is selected if any exist */
    for (int i = 0; i < H2_NUM_ARTIFACTS; i++) {
        int idx = (h2_inv_cur_item + i) % H2_NUM_ARTIFACTS;
        if (q1_cl.stats[H2_STAT_CNT_FIRST + idx] > 0) {
            h2_inv_cur_item = idx;
            break;
        }
    }

    if (!q1_cl.h2_statbar_hidden) {
        if (h2_pic_topbar1 && h2_pic_topbar2) {
            H2_DrawScaledPic(0,   0, 160, 46, h2_pic_topbar1,  base_x, base_y, scale);
            H2_DrawScaledPic(160, 0, 160, 46, h2_pic_topbar2,  base_x, base_y, scale);
            H2_DrawScaledPic(0, -23,  51, 23, h2_pic_topbumpl, base_x, base_y, scale);
            H2_DrawScaledPic(138, -8, 39,  8, h2_pic_topbumpm, base_x, base_y, scale);
            H2_DrawScaledPic(269, -23, 51, 23, h2_pic_topbumpr, base_x, base_y, scale);

            if (bluemana > 0 && h2_pic_bmana) {
                int bh = (int)((Q_clip(bluemana, 0, maxmana) * 18.0f) / (float)maxmana + 0.5f);
                H2_DrawScaledPic(190, 26 - bh, 3, 19, h2_pic_bmana, base_x, base_y, scale);
                H2_DrawScaledPic(190, 27, 3, 19, h2_pic_bmanacov, base_x, base_y, scale);
            }
            if (greenmana > 0 && h2_pic_gmana) {
                int gh = (int)((Q_clip(greenmana, 0, maxmana) * 18.0f) / (float)maxmana + 0.5f);
                H2_DrawScaledPic(232, 26 - gh, 3, 19, h2_pic_gmana, base_x, base_y, scale);
                H2_DrawScaledPic(232, 27, 3, 19, h2_pic_gmanacov, base_x, base_y, scale);
            }

            H2_DrawNum(58, 14, Q_clip(health, -99, 999), 3, base_x, base_y, scale);
            H2_DrawNum(105, 14, ac, 2, base_x, base_y, scale);

            int chainpos = (int)((195.0f * (float)Q_clip(health, 0, maxhealth)) / (float)maxhealth);
            H2_DrawScaledPic(45 + (chainpos & 7), 38, 222, 5, h2_pic_hpchain, base_x, base_y, scale);
            H2_DrawScaledPic(45 + chainpos, 36, 35, 9, h2_pic_hpgem, base_x, base_y, scale);
            H2_DrawScaledPic(43, 36, 10, 10, h2_pic_chnlcov, base_x, base_y, scale);
            H2_DrawScaledPic(267, 36, 10, 10, h2_pic_chnrcov, base_x, base_y, scale);

            if (q1_cl.stats[H2_STAT_CNT_FIRST + h2_inv_cur_item] > 0 && h2_pic_arti[h2_inv_cur_item]) {
                H2_DrawScaledPic(144, 3, 32, 32, h2_pic_arti[h2_inv_cur_item], base_x, base_y, scale);
            }
        } else {
            /* Clean gothic dark-stone procedural Hexen II HUD panel when retail LMPs are absent */
            int tsc = max(1, (int)(scale + 0.5f));
            char hudline[128];
            Q_snprintf(hudline, sizeof(hudline),
                       "%s  HP:%d  AC:%d  BM:%d  GM:%d  LV:%d",
                       H2_ClassName(pclass), health, ac,
                       bluemana, greenmana,
                       q1_cl.stats[H2_STAT_LEVEL] > 0 ? q1_cl.stats[H2_STAT_LEVEL] : 1);
            int min_w = ((int)strlen(hudline) + 3) * 8 * tsc;
            if (bar_w < min_w) {
                bar_w = min(sw - 16, min_w);
                base_x = (sw - bar_w) / 2;
            }
            R_DrawFill32(base_x, base_y, bar_w, bar_h, COLOR_RGBA(24, 15, 16, 224));
            R_DrawFill32(base_x, base_y, bar_w, 2 * tsc, COLOR_RGBA(198, 152, 60, 255));
            R_DrawFill32(base_x, base_y + bar_h - 2 * tsc, bar_w, 2 * tsc, COLOR_RGBA(128, 92, 36, 255));

            /* Health / Blue Mana / Green Mana gothic jewel bars */
            int hp_w = (int)((bar_w - 24) * Q_clipf((float)health / (float)maxhealth, 0.0f, 1.0f));
            R_DrawFill32(base_x + 12, base_y + bar_h - 10 * tsc, bar_w - 24, 5 * tsc, COLOR_RGBA(48, 12, 14, 255));
            R_DrawFill32(base_x + 12, base_y + bar_h - 10 * tsc, hp_w, 5 * tsc, COLOR_RGBA(192, 34, 42, 255));

            H2_DrawStringScaled(base_x + 12 * tsc, base_y + 10 * tsc, tsc, hudline,
                                COLOR_RGBA(248, 226, 158, 255));
        }

        /* Expanded character sheet drawer (+showinfo / Tab) */
        if (h2_show_extra_info) {
            if (h2_pic_btmbar1 && h2_pic_btmbar2) {
                H2_DrawScaledPic(0,   46, 160, 98, h2_pic_btmbar1, base_x, base_y, scale);
                H2_DrawScaledPic(160, 46, 160, 98, h2_pic_btmbar2, base_x, base_y, scale);
                if (pclass >= 1 && pclass <= H2_NUM_CLASSES && h2_pic_cport[pclass - 1]) {
                    H2_DrawScaledPic(134, 50, 49, 56, h2_pic_cport[pclass - 1], base_x, base_y, scale);
                }
                for (int i = 0; i < 4; i++) {
                    if (armors[i] > 0 && h2_pic_armor[i]) {
                        H2_DrawScaledPic(164 + i * 40, 115, 28, 19, h2_pic_armor[i], base_x, base_y, scale);
                    }
                }
            } else {
                R_DrawFill32(base_x, base_y + bar_h, bar_w, extra_h, COLOR_RGBA(18, 12, 14, 225));
                R_DrawFill32(base_x, base_y + bar_h, bar_w, 1, COLOR_RGBA(160, 120, 48, 255));
            }
            int tsc = max(1, (int)(scale + 0.5f));
            char stats_buf[128];
            Q_snprintf(stats_buf, sizeof(stats_buf),
                       "STR:%02d INT:%02d WIS:%02d DEX:%02d XP:%d",
                       q1_cl.stats[H2_STAT_STRENGTH],
                       q1_cl.stats[H2_STAT_INTELLIGENCE],
                       q1_cl.stats[H2_STAT_WISDOM],
                       q1_cl.stats[H2_STAT_DEXTERITY],
                       q1_cl.stats[H2_STAT_EXPERIENCE]);
            H2_DrawStringScaled(base_x + 10 * tsc, base_y + bar_h + 10 * tsc, tsc, stats_buf,
                                COLOR_RGBA(236, 214, 158, 255));

            /* List carried puzzle pieces */
            int py = base_y + bar_h + 28 * tsc;
            for (int i = 0; i < 8; i++) {
                if (q1_cl.h2_puzzles[i][0]) {
                    H2_DrawStringScaled(base_x + 10 * tsc, py, tsc,
                                        va("PUZZLE: %s", H2_Puzzles_GetDisplayName(q1_cl.h2_puzzles[i])),
                                        COLOR_RGBA(165, 222, 255, 255));
                    py += 14 * tsc;
                }
            }
        }
    }

    /* Timed artifact inventory bar when cycling invleft/invright */
    if (h2_inv_show_time + 3.0 > q1_cl.time &&
        q1_cl.stats[H2_STAT_CNT_FIRST + h2_inv_cur_item] > 0) {
        int ix = base_x + (int)(46.0f * scale);
        int iy = base_y - (int)(38.0f * scale);
        for (int i = 0; i < H2_NUM_ARTIFACTS; i++) {
            int cnt = q1_cl.stats[H2_STAT_CNT_FIRST + i];
            if (cnt <= 0) continue;
            if (i == h2_inv_cur_item) {
                if (h2_pic_artisel) {
                    R_DrawStretchPic(ix + 8, iy - 12, 12, 12, COLOR_WHITE, h2_pic_artisel);
                } else {
                    R_DrawFill32(ix - 2, iy - 2, 34, 34, COLOR_RGBA(220, 175, 64, 220));
                }
            }
            if (h2_pic_arti[i]) {
                R_DrawStretchPic(ix, iy, 30, 30, COLOR_WHITE, h2_pic_arti[i]);
            } else {
                R_DrawFill32(ix, iy, 30, 30, COLOR_RGBA(40, 28, 28, 220));
            }
            H2_DrawStringAt(ix + 16, iy + 20, va("%d", cnt), COLOR_WHITE);
            ix += 34;
        }
    }

    /* Info plaque overlay (svc_plaque or +infoplaque objectives) */
    if (q1_cl.h2_plaque_text[0] && q1_cl.time < q1_cl.h2_plaque_time) {
        int pw = min(sw - 64, 480);
        int ph = 100;
        int px = (sw - pw) / 2;
        int py = (sh - ph) / 3;
        R_DrawFill32(px, py, pw, ph, COLOR_RGBA(20, 12, 12, 230));
        R_DrawFill32(px, py, pw, 2, COLOR_RGBA(205, 160, 68, 255));
        R_DrawFill32(px, py + ph - 2, pw, 2, COLOR_RGBA(205, 160, 68, 255));
        H2_DrawStringAt(px + 16, py + 16, q1_cl.h2_plaque_text, COLOR_RGBA(250, 234, 180, 255));
    } else if (h2_show_info_plaque) {
        int tsc = max(1, (int)(scale + 0.5f));
        int pw = min(sw - 64, 340 * tsc);
        int ph = 90 * tsc;
        int px = (sw - pw) / 2;
        int py = (sh - ph) / 4;
        R_DrawFill32(px, py, pw, ph, COLOR_RGBA(20, 12, 12, 232));
        R_DrawFill32(px, py, pw, 2 * tsc, COLOR_RGBA(205, 160, 68, 255));
        R_DrawFill32(px, py + ph - 2 * tsc, pw, 2 * tsc, COLOR_RGBA(205, 160, 68, 255));
        H2_DrawStringScaled(px + 12 * tsc, py + 10 * tsc, tsc, "OBJECTIVES", COLOR_RGBA(240, 196, 86, 255));
        int ly = py + 28 * tsc;
        uint32_t obj[2] = {
            (uint32_t)q1_cl.stats[H2_STAT_OBJECTIVE1],
            (uint32_t)q1_cl.stats[H2_STAT_OBJECTIVE2]
        };
        int shown = 0;
        for (int b = 0; b < 64 && ly + 12 * tsc < py + ph; b++) {
            if (obj[b >> 5] & (1u << (b & 31))) {
                const char *line = H2_InfoList_Get(b);
                if (line && line[0]) {
                    H2_DrawStringScaled(px + 12 * tsc, ly, tsc, line, COLOR_RGBA(235, 220, 180, 255));
                    ly += 14 * tsc;
                    shown++;
                }
            }
        }
        if (!shown) {
            H2_DrawStringScaled(px + 12 * tsc, ly, tsc, "No active objectives.", COLOR_RGBA(180, 170, 150, 255));
        }
    }

    if (Com_GameIsHexenWorld() && (q1_cl.showscores || health <= 0)) {
        HW_Sbar_DrawScoreboard(sw, sh, scale);
    }
}
