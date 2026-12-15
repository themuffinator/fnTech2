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

#include "client.h"
#include "anachronox/anox_game.h"
#include "common/game_profile.h"

#include <stdio.h>
#include <string.h>

typedef struct {
    qhandle_t plaque[ANOX_CHAR_COUNT];
    qhandle_t portrait[ANOX_CHAR_COUNT];
    qhandle_t bar_bg;
    qhandle_t bar_hi;
    qhandle_t icon_beat;
    qhandle_t icon_mystech;
    qhandle_t icon_shield;
    qhandle_t icon_aux;
    qhandle_t border;
    bool      loaded;
} anox_hud_pics_t;

static anox_hud_pics_t anox_hud;

static const char *const anox_char_names[ANOX_CHAR_COUNT] = {
    "Boots", "PAL-18", "Stiletto", "Grumpos", "Rho", "Democratus", "Paco"
};

static const char *const anox_mystech_labels[4] = {
    "Heal Aura", "Firebolt", "Cryo Shard", "Ion Surge"
};

void Anox_TouchHudPics(void)
{
    memset(&anox_hud, 0, sizeof(anox_hud));

    static const char *const plaque_paths[ANOX_CHAR_COUNT] = {
        "graphics/interface/battle/character_boots_plaque_norm.tga",
        "graphics/interface/battle/character_pal_plaque_norm.tga",
        "graphics/interface/battle/character_stiletto_plaque_norm.tga",
        "graphics/interface/battle/character_grumpos_plaque_norm.tga",
        "graphics/interface/battle/character_rho_plaque_norm.tga",
        "graphics/interface/battle/character_democratus_plaque_norm.tga",
        "graphics/interface/battle/character_paco_plaque_norm.tga"
    };

    static const char *const port_paths[ANOX_CHAR_COUNT] = {
        "graphics/interface/status/boots_port.tga",
        "graphics/interface/status/pal_port.tga",
        "graphics/interface/status/stiletto_port.tga",
        "graphics/interface/status/grumpos_port.tga",
        "graphics/interface/status/rho_port.tga",
        "graphics/interface/status/democratus_port.tga",
        "graphics/interface/status/paco_port.tga"
    };

    for (int i = 0; i < ANOX_CHAR_COUNT; i++) {
        anox_hud.plaque[i]   = R_RegisterImage(plaque_paths[i], IT_PIC, IF_PERMANENT | IF_OPTIONAL);
        anox_hud.portrait[i] = R_RegisterImage(port_paths[i], IT_PIC, IF_PERMANENT | IF_OPTIONAL);
    }

    anox_hud.bar_bg       = R_RegisterImage("graphics/interface/fatstat/fs_bar.tga", IT_PIC, IF_PERMANENT | IF_OPTIONAL);
    anox_hud.bar_hi       = R_RegisterImage("graphics/interface/fatstat/fs_barhi.tga", IT_PIC, IF_PERMANENT | IF_OPTIONAL);
    anox_hud.icon_beat    = R_RegisterImage("graphics/interface/status/status_beaticon.tga", IT_PIC, IF_PERMANENT | IF_OPTIONAL);
    anox_hud.icon_mystech = R_RegisterImage("graphics/interface/status/status_mystechicon.tga", IT_PIC, IF_PERMANENT | IF_OPTIONAL);
    anox_hud.icon_shield  = R_RegisterImage("graphics/interface/status/status_shieldicon.tga", IT_PIC, IF_PERMANENT | IF_OPTIONAL);
    anox_hud.icon_aux     = R_RegisterImage("graphics/interface/status/status_auxicon.tga", IT_PIC, IF_PERMANENT | IF_OPTIONAL);
    anox_hud.border       = R_RegisterImage("graphics/interface/windows/battle_border2.tga", IT_PIC, IF_PERMANENT | IF_OPTIONAL);
    anox_hud.loaded       = true;
}

static void anox_draw_frame_box(int x, int y, int w, int h, color_t bg, color_t edge)
{
    R_DrawFill32(x, y, w, h, bg);
    R_DrawFill32(x, y, w, 1, edge);
    R_DrawFill32(x, y + h - 1, w, 1, edge);
    R_DrawFill32(x, y, 1, h, edge);
    R_DrawFill32(x + w - 1, y, 1, h, edge);
}

static void anox_draw_gauge(int x, int y, int w, int h, int val, int maxv, color_t fill_col)
{
    if (maxv < 1) maxv = 1;
    int clamped = Q_clip(val, 0, maxv);
    int fill_w = (w * clamped) / maxv;

    if (anox_hud.bar_bg) {
        R_DrawStretchPic(x, y, w, h, COLOR_RGBA(120, 140, 160, 210), anox_hud.bar_bg);
    } else {
        R_DrawFill32(x, y, w, h, COLOR_RGBA(18, 24, 34, 210));
    }

    if (fill_w > 0) {
        if (anox_hud.bar_hi) {
            R_DrawStretchPic(x, y, fill_w, h, fill_col, anox_hud.bar_hi);
        } else {
            R_DrawFill32(x + 1, y + 1, max(1, fill_w - 2), max(1, h - 2), fill_col);
        }
    }
}

void Anox_HandleConfigString(int index, const char *val)
{
    if (!Com_GameIsAnachronox() || !val)
        return;

    int fog_idx = cl.csr.general + ANOX_CS_FOG;
    if (index == fog_idx) {
        float d = 0.0f, r = 0.0f, g = 0.0f, b = 0.0f;
        if (sscanf(val, "%f %f %f %f", &d, &r, &g, &b) >= 4) {
            cl_fog_params_t params;
            memset(&params, 0, sizeof(params));
            params.linear.density = Q_clipf(d, 0.0f, 1.0f);
            params.linear.sky_factor = (params.linear.density > 0.0f) ? 0.25f : 0.0f;
            params.linear.color[0] = Q_clipf(r, 0.0f, 1.0f);
            params.linear.color[1] = Q_clipf(g, 0.0f, 1.0f);
            params.linear.color[2] = Q_clipf(b, 0.0f, 1.0f);
            V_FogParamsChanged(Q2P_FOG_DENSITY_SKYFACTOR, BIT(0) | BIT(1) | BIT(2),
                               0, 0, &params, 0);
        }
    }
}

void Anox_DrawHud(vrect_t hud_vrect, const player_state_t *ps, const cs_remap_t *csr,
                  const char *(*get_cs)(int))
{
    if (!ps || !csr || !get_cs)
        return;

    if (!anox_hud.loaded)
        Anox_TouchHudPics();

    const int vx = hud_vrect.x;
    const int vy = hud_vrect.y;
    const int vw = hud_vrect.width;
    const int vh = hud_vrect.height;

    const color_t col_bg      = COLOR_RGBA(10, 16, 28, 195);
    const color_t col_border  = COLOR_RGBA(64, 178, 224, 215);
    const color_t col_gold    = COLOR_RGBA(244, 204, 96, 255);
    const color_t col_cyan    = COLOR_RGBA(96, 224, 255, 255);
    const color_t col_white   = COLOR_RGBA(240, 246, 255, 255);
    const color_t col_muted   = COLOR_RGBA(168, 192, 214, 240);

    const char *location  = get_cs(csr->general + ANOX_CS_LOCATION);
    const char *objective = get_cs(csr->general + ANOX_CS_OBJECTIVE);
    const char *prompt    = get_cs(csr->general + ANOX_CS_PROMPT);
    const char *dlg_spk   = get_cs(csr->general + ANOX_CS_DLG_SPEAKER);
    const char *dlg_l1    = get_cs(csr->general + ANOX_CS_DLG_LINE1);
    const char *dlg_l2    = get_cs(csr->general + ANOX_CS_DLG_LINE2);
    const char *enemy_nm  = get_cs(csr->general + ANOX_CS_ENEMY_NAME);

    /* 1. Top-left location banner */
    if (location && location[0]) {
        int bw = max(180, (int)strlen(location) * 8 + 24);
        if (bw > vw - 24) bw = vw - 24;
        anox_draw_frame_box(vx + 8, vy + 8, bw, 22, col_bg, col_border);
        SCR_DrawString(vx + 16, vy + 15, UI_LEFT | UI_DROPSHADOW, col_gold, location);
    }

    /* 2. Top-right Money / MysTech / Potions strip */
    {
        int money   = ps->stats[ANOX_STAT_MONEY];
        int potions = ps->stats[ANOX_STAT_POTIONS];
        int mystech = ps->stats[ANOX_STAT_MYSTECH] & 3;
        int rw = 196;
        int rx = vx + vw - rw - 8;
        int ry = vy + 8;
        anox_draw_frame_box(rx, ry, rw, 26, col_bg, col_border);
        if (anox_hud.icon_mystech)
            R_DrawStretchPic(rx + 6, ry + 5, 16, 16, COLOR_WHITE, anox_hud.icon_mystech);
        SCR_DrawString(rx + 26, ry + 5, UI_LEFT | UI_DROPSHADOW, col_cyan, anox_mystech_labels[mystech]);
        SCR_DrawString(rx + 26, ry + 15, UI_LEFT | UI_DROPSHADOW, col_gold,
                       va("$%d  HPx%d", money, potions));
    }

    /* 3. Top-center enemy health gauge when targeting/battling a monster */
    if (ps->stats[ANOX_STAT_IN_COMBAT] && enemy_nm && enemy_nm[0]) {
        int ehp = ps->stats[ANOX_STAT_ENEMY_HP];
        int emax = max(1, (int)ps->stats[ANOX_STAT_ENEMY_MAXHP]);
        int ew = min(220, vw - 40);
        int ex = vx + (vw - ew) / 2;
        int ey = vy + 36;
        anox_draw_frame_box(ex, ey, ew, 28, COLOR_RGBA(32, 10, 14, 210), COLOR_RGBA(230, 86, 68, 235));
        SCR_DrawString(ex + ew / 2, ey + 4, UI_CENTER | UI_DROPSHADOW, COLOR_RGBA(255, 180, 140, 255), enemy_nm);
        anox_draw_gauge(ex + 8, ey + 16, ew - 16, 8, ehp, emax, COLOR_RGBA(235, 68, 56, 255));
        SCR_DrawString(ex + ew - 10, ey + 15, UI_RIGHT | UI_DROPSHADOW, col_white, va("%d/%d", ehp, emax));
    }

    /* 4. Bottom party plaques (up to 3 party members) */
    int pcount = Q_clip(ps->stats[ANOX_STAT_PARTY_COUNT], 1, 3);
    int leader_id = ps->stats[ANOX_STAT_LEADER_ID];
    int card_w = min(158, (vw - 24 - (pcount - 1) * 6) / pcount);
    int card_h = 46;
    int total_w = pcount * card_w + (pcount - 1) * 6;
    int start_x = vx + (vw - total_w) / 2;
    int start_y = vy + vh - card_h - 8;

    for (int i = 0; i < pcount; i++) {
        int base = ANOX_STAT_P0_ID + i * 6;
        int cid    = Q_clip(ps->stats[base + 0], 0, ANOX_CHAR_COUNT - 1);
        int hp     = ps->stats[base + 1];
        int max_hp = max(1, (int)ps->stats[base + 2]);
        int nrg    = ps->stats[base + 3];
        int max_n  = max(1, (int)ps->stats[base + 4]);
        int lvl    = max(1, (int)ps->stats[base + 5]);
        bool is_ldr = (cid == leader_id);

        int cx = start_x + i * (card_w + 6);
        int cy = start_y;
        color_t edge = is_ldr ? col_gold : col_border;
        color_t fill = is_ldr ? COLOR_RGBA(18, 28, 48, 220) : col_bg;
        anox_draw_frame_box(cx, cy, card_w, card_h, fill, edge);

        /* Real GRAPHICS.dat plaque or portrait */
        qhandle_t pic = anox_hud.plaque[cid] ? anox_hud.plaque[cid] : anox_hud.portrait[cid];
        if (pic) {
            R_DrawStretchPic(cx + 4, cy + 4, 38, 38, COLOR_WHITE, pic);
        }

        int tx = cx + 46;
        int gw = max(44, card_w - 52);
        SCR_DrawString(tx, cy + 4, UI_LEFT | UI_DROPSHADOW, is_ldr ? col_gold : col_white, anox_char_names[cid]);
        SCR_DrawString(cx + card_w - 5, cy + 4, UI_RIGHT | UI_DROPSHADOW, col_muted, va("L%d", lvl));

        color_t hp_col = (hp * 3 < max_hp) ? COLOR_RGBA(235, 68, 56, 255)
                       : (hp * 2 < max_hp) ? COLOR_RGBA(240, 180, 48, 255)
                                           : COLOR_RGBA(72, 224, 112, 255);
        anox_draw_gauge(tx, cy + 16, gw, 10, hp, max_hp, hp_col);
        SCR_DrawString(tx + gw / 2, cy + 17, UI_CENTER | UI_DROPSHADOW, col_white, va("HP %d/%d", hp, max_hp));

        anox_draw_gauge(tx, cy + 30, gw, 10, nrg, max_n, COLOR_RGBA(64, 184, 245, 255));
        SCR_DrawString(tx + gw / 2, cy + 31, UI_CENTER | UI_DROPSHADOW, col_white, va("NRG %d/%d", nrg, max_n));
    }

    /* 5. Interact prompt badge just above the party plaques */
    int above_y = start_y - 24;
    if (prompt && prompt[0] && !ps->stats[ANOX_STAT_DIALOGUE_ACTIVE]) {
        int pw = min(vw - 24, (int)strlen(prompt) * 8 + 20);
        int px = vx + (vw - pw) / 2;
        anox_draw_frame_box(px, above_y, pw, 18, COLOR_RGBA(12, 26, 44, 220), col_gold);
        SCR_DrawString(vx + vw / 2, above_y + 5, UI_CENTER | UI_DROPSHADOW, col_gold, prompt);
    }

    /* 6. Active Fatima / NPC dialogue panel */
    if (ps->stats[ANOX_STAT_DIALOGUE_ACTIVE] && dlg_l1 && dlg_l1[0]) {
        int max_chars = (int)strlen(dlg_l1);
        if (dlg_l2 && dlg_l2[0])
            max_chars = max(max_chars, (int)strlen(dlg_l2));
        if (dlg_spk && dlg_spk[0])
            max_chars = max(max_chars, (int)strlen(dlg_spk) + 4);
        int dw = min(vw - 24, max(440, max_chars * 8 + 32));
        int dh = (dlg_l2 && dlg_l2[0]) ? 52 : 38;
        int dx = vx + (vw - dw) / 2;
        int dy = start_y - dh - 8;
        anox_draw_frame_box(dx, dy, dw, dh, COLOR_RGBA(8, 14, 26, 232), col_gold);
        if (anox_hud.icon_aux)
            R_DrawStretchPic(dx + 8, dy + 6, 16, 16, COLOR_WHITE, anox_hud.icon_aux);
        SCR_DrawString(dx + 28, dy + 8, UI_LEFT | UI_DROPSHADOW, col_gold,
                       (dlg_spk && dlg_spk[0]) ? dlg_spk : "Fatima");
        SCR_DrawString(dx + 12, dy + 22, UI_LEFT | UI_DROPSHADOW, col_white, dlg_l1);
        if (dlg_l2 && dlg_l2[0])
            SCR_DrawString(dx + 12, dy + 35, UI_LEFT | UI_DROPSHADOW, col_white, dlg_l2);
    }

    /* 7. FatStat party / objective / controls overlay */
    if (ps->stats[ANOX_STAT_FATSTAT_OPEN]) {
        int fw = min(420, vw - 32);
        int fh = 128;
        int fx = vx + (vw - fw) / 2;
        int fy = vy + (vh - fh) / 2 - 16;
        anox_draw_frame_box(fx, fy, fw, fh, COLOR_RGBA(8, 16, 30, 242), col_gold);
        SCR_DrawString(fx + fw / 2, fy + 8, UI_CENTER | UI_DROPSHADOW, col_gold, "FATSTAT - ANACHRONOX PARTY STATUS");
        if (objective && objective[0])
            SCR_DrawString(fx + 14, fy + 26, UI_LEFT | UI_DROPSHADOW, col_cyan, va("Objective: %.44s", objective));
        SCR_DrawString(fx + 14, fy + 44, UI_LEFT | UI_DROPSHADOW, col_white,
                       va("Leader XP: %d   Credits: $%d   Heal Boosters: %d",
                          ps->stats[ANOX_STAT_XP], ps->stats[ANOX_STAT_MONEY], ps->stats[ANOX_STAT_POTIONS]));
        SCR_DrawString(fx + 14, fy + 64, UI_LEFT | UI_DROPSHADOW, col_muted, "Controls:");
        SCR_DrawString(fx + 14, fy + 78, UI_LEFT | UI_DROPSHADOW, col_white, "  SPACE / selectforward : Talk / Open / Interact");
        SCR_DrawString(fx + 14, fy + 90, UI_LEFT | UI_DROPSHADOW, col_white, "  LMB / attack          : Strike Enemy");
        SCR_DrawString(fx + 14, fy + 102, UI_LEFT | UI_DROPSHADOW, col_white, "  TAB / switchparty | castmystech | heal | fatstat");
    }
}
