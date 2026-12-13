/*
===========================================================================
Copyright (C) 1996-1997 Id Software, Inc.
Copyright (C) 2026 fnTech2 contributors

This file is part of fnTech2.

fnTech2 is free software; you can redistribute it and/or modify it under the
terms of the GNU General Public License as published by the Free Software
Foundation; either version 2 of the License, or (at your option) any later
version.
===========================================================================
*/

#include "q1/h2_defs.h"
#include "q1/q1_client.h"
#include "q1/q1_loc.h"
#include "q1/q1_server.h"
#include "common/common.h"
#include "common/cvar.h"
#include "common/game_profile.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define Q1_STAT_MINUS 10

static qhandle_t sb_nums[2][11];
static qhandle_t sb_colon;
static qhandle_t sb_slash;
static qhandle_t sb_sbar;
static qhandle_t sb_ibar;
static qhandle_t sb_scorebar;

static qhandle_t sb_weapons[7][7];
static qhandle_t sb_ammo[4];
static qhandle_t sb_armor[3];
static qhandle_t sb_items[6];
static qhandle_t sb_sigil[4];
static qhandle_t sb_faces[5][2];
static qhandle_t sb_face_invis;
static qhandle_t sb_face_quad;
static qhandle_t sb_face_invuln;
static qhandle_t sb_face_invis_invuln;

/* Hipnotic (Scourge of Armagon) */
static qhandle_t hsb_weapons[7][5];
static qhandle_t hsb_items[2];

/* Rogue (Dissolution of Eternity) */
static qhandle_t rsb_invbar[2];
static qhandle_t rsb_weapons[5];
static qhandle_t rsb_items[2];
static qhandle_t rsb_ammo[3];
static qhandle_t rsb_teambord;

/* Full-screen / overlay LMP graphics */
static qhandle_t pic_pause;
static qhandle_t pic_loading;
static qhandle_t pic_complete;
static qhandle_t pic_inter;
static qhandle_t pic_finale;
static qhandle_t pic_ranking;

void Q1_Sbar_Init(void)
{
    /* Registration occurs via Q1_Sbar_RegisterMedia once renderer is ready */
}

void Q1_Sbar_RegisterMedia(void)
{
    char name[32];

    for (int i = 0; i < 10; i++) {
        Q_snprintf(name, sizeof(name), "num_%d", i);
        sb_nums[0][i] = Q1_RegisterWadPic(name, true);
        Q_snprintf(name, sizeof(name), "anum_%d", i);
        sb_nums[1][i] = Q1_RegisterWadPic(name, true);
    }
    sb_nums[0][Q1_STAT_MINUS] = Q1_RegisterWadPic("num_minus", true);
    sb_nums[1][Q1_STAT_MINUS] = Q1_RegisterWadPic("anum_minus", true);
    sb_colon = Q1_RegisterWadPic("num_colon", true);
    sb_slash = Q1_RegisterWadPic("num_slash", true);

    static const char *const wep_names[7] = {
        "shotgun", "sshotgun", "nailgun", "snailgun", "rlaunch", "srlaunch", "lightng"
    };
    for (int w = 0; w < 7; w++) {
        Q_snprintf(name, sizeof(name), "inv_%s", wep_names[w]);
        sb_weapons[0][w] = Q1_RegisterWadPic(name, true);
        Q_snprintf(name, sizeof(name), "inv2_%s", wep_names[w]);
        sb_weapons[1][w] = Q1_RegisterWadPic(name, true);
        for (int f = 0; f < 5; f++) {
            Q_snprintf(name, sizeof(name), "inva%d_%s", f + 1, wep_names[w]);
            sb_weapons[2 + f][w] = Q1_RegisterWadPic(name, true);
        }
    }

    sb_ammo[0] = Q1_RegisterWadPic("sb_shells", true);
    sb_ammo[1] = Q1_RegisterWadPic("sb_nails", true);
    sb_ammo[2] = Q1_RegisterWadPic("sb_rocket", true);
    sb_ammo[3] = Q1_RegisterWadPic("sb_cells", true);

    sb_armor[0] = Q1_RegisterWadPic("sb_armor1", true);
    sb_armor[1] = Q1_RegisterWadPic("sb_armor2", true);
    sb_armor[2] = Q1_RegisterWadPic("sb_armor3", true);

    sb_items[0] = Q1_RegisterWadPic("sb_key1", true);
    sb_items[1] = Q1_RegisterWadPic("sb_key2", true);
    sb_items[2] = Q1_RegisterWadPic("sb_invis", true);
    sb_items[3] = Q1_RegisterWadPic("sb_invuln", true);
    sb_items[4] = Q1_RegisterWadPic("sb_suit", true);
    sb_items[5] = Q1_RegisterWadPic("sb_quad", true);

    sb_sigil[0] = Q1_RegisterWadPic("sb_sigil1", true);
    sb_sigil[1] = Q1_RegisterWadPic("sb_sigil2", true);
    sb_sigil[2] = Q1_RegisterWadPic("sb_sigil3", true);
    sb_sigil[3] = Q1_RegisterWadPic("sb_sigil4", true);

    for (int i = 0; i < 5; i++) {
        Q_snprintf(name, sizeof(name), "face%d", 5 - i);
        sb_faces[i][0] = Q1_RegisterWadPic(name, true);
        Q_snprintf(name, sizeof(name), "face_p%d", 5 - i);
        sb_faces[i][1] = Q1_RegisterWadPic(name, true);
    }
    sb_face_invis        = Q1_RegisterWadPic("face_invis", true);
    sb_face_invuln       = Q1_RegisterWadPic("face_invul2", true);
    sb_face_invis_invuln = Q1_RegisterWadPic("face_inv2", true);
    sb_face_quad         = Q1_RegisterWadPic("face_quad", true);

    sb_sbar     = Q1_RegisterWadPic("sbar", true);
    sb_ibar     = Q1_RegisterWadPic("ibar", true);
    sb_scorebar = Q1_RegisterWadPic("scorebar", true);

    if (Q1_IsHipnotic()) {
        static const char *const hw[5] = { "laser", "mjolnir", "gren_prox", "prox_gren", "prox" };
        for (int w = 0; w < 5; w++) {
            Q_snprintf(name, sizeof(name), "inv_%s", hw[w]);
            hsb_weapons[0][w] = Q1_RegisterWadPic(name, true);
            Q_snprintf(name, sizeof(name), "inv2_%s", hw[w]);
            hsb_weapons[1][w] = Q1_RegisterWadPic(name, true);
            for (int f = 0; f < 5; f++) {
                Q_snprintf(name, sizeof(name), "inva%d_%s", f + 1, hw[w]);
                hsb_weapons[2 + f][w] = Q1_RegisterWadPic(name, true);
            }
        }
        hsb_items[0] = Q1_RegisterWadPic("sb_wsuit", true);
        hsb_items[1] = Q1_RegisterWadPic("sb_eshld", true);
    }

    if (Q1_IsRogue()) {
        rsb_invbar[0]  = Q1_RegisterWadPic("r_invbar1", true);
        rsb_invbar[1]  = Q1_RegisterWadPic("r_invbar2", true);
        rsb_weapons[0] = Q1_RegisterWadPic("r_lava", true);
        rsb_weapons[1] = Q1_RegisterWadPic("r_superlava", true);
        rsb_weapons[2] = Q1_RegisterWadPic("r_gren", true);
        rsb_weapons[3] = Q1_RegisterWadPic("r_multirock", true);
        rsb_weapons[4] = Q1_RegisterWadPic("r_plasma", true);
        rsb_items[0]   = Q1_RegisterWadPic("r_shield1", true);
        rsb_items[1]   = Q1_RegisterWadPic("r_agrav1", true);
        rsb_teambord   = Q1_RegisterWadPic("r_teambord", true);
        rsb_ammo[0]    = Q1_RegisterWadPic("r_ammolava", true);
        rsb_ammo[1]    = Q1_RegisterWadPic("r_ammomulti", true);
        rsb_ammo[2]    = Q1_RegisterWadPic("r_ammoplasma", true);
    }

    pic_pause    = Q1_RegisterLmpPic("gfx/pause.lmp", true);
    pic_loading  = Q1_RegisterLmpPic("gfx/loading.lmp", true);
    pic_complete = Q1_RegisterLmpPic("gfx/complete.lmp", true);
    pic_inter    = Q1_RegisterLmpPic("gfx/inter.lmp", true);
    pic_finale   = Q1_RegisterLmpPic("gfx/finale.lmp", true);
    pic_ranking  = Q1_RegisterLmpPic("gfx/ranking.lmp", true);
}

/* =========================================================================
 * Scaled 320x200 virtual HUD drawing helpers
 * ========================================================================= */

static inline int Q1_Sbar_Px(float v, float scale)
{
    return (int)floorf(v * scale + 0.5f);
}

static float Q1_Sbar_Scale(void)
{
    float max_fit = min((float)r_config.width / 320.0f,
                        (float)r_config.height / 200.0f);
    if (max_fit < 0.5f) {
        max_fit = 0.5f;
    }

    cvar_t *sc = Cvar_FindVar("scr_sbarscale");
    if (sc && sc->value > 0.0f) {
        return Q_clipf(sc->value, 0.5f, min(6.0f, max(max_fit, 0.5f)));
    }
    int sx = r_config.width / 320;
    int sy = r_config.height / 240;
    int s = (sx < sy) ? sx : sy;
    if (s < 1) s = 1;
    return (float)s;
}

static void Q1_DrawScaledPic(int base_x, int base_y, int x, int y, float scale, qhandle_t pic)
{
    if (!pic) return;
    int w = 0, h = 0;
    R_GetPicSize(&w, &h, pic);
    if (w <= 0 || h <= 0) return;
    color_t col = COLOR_WHITE;
    cvar_t *sba = Cvar_FindVar("scr_sbaralpha");
    if (sba && sba->value < 0.999f) {
        col.a = (byte)Q_clipf(sba->value * 255.0f + 0.5f, 0.0f, 255.0f);
    }
    int x0 = base_x + Q1_Sbar_Px((float)x, scale);
    int y0 = base_y + Q1_Sbar_Px((float)y, scale);
    int x1 = base_x + Q1_Sbar_Px((float)(x + w), scale);
    int y1 = base_y + Q1_Sbar_Px((float)(y + h), scale);
    R_DrawStretchPic(x0, y0, max(1, x1 - x0), max(1, y1 - y0), col, pic);
}

static void Q1_DrawScaledString(int base_x, int base_y, int x, int y, float scale, const char *s, bool alt)
{
    qhandle_t font = Q1_GetConcharsFont();
    if (!font || !s) return;
    int y0 = base_y + Q1_Sbar_Px((float)y, scale);
    int y1 = base_y + Q1_Sbar_Px((float)(y + 8), scale);
    int ch_h = max(1, y1 - y0);
    int col = 0;
    while (*s) {
        unsigned char c = (unsigned char)*s++;
        if (alt) c |= 128;
        int x0 = base_x + Q1_Sbar_Px((float)(x + col * 8), scale);
        int x1 = base_x + Q1_Sbar_Px((float)(x + (col + 1) * 8), scale);
        R_DrawStretchChar(x0, y0, max(1, x1 - x0), ch_h, 0, c, COLOR_WHITE, font);
        col++;
    }
}

static void Q1_DrawNum(int base_x, int base_y, int x, int y, float scale, int num, int digits, int color)
{
    char str[16];
    Q_snprintf(str, sizeof(str), "%d", num);
    int len = (int)strlen(str);
    if (len > digits) len = digits;
    if (len < digits) x += (digits - len) * 24;

    for (int i = 0; i < len; i++) {
        int frame = (str[i] == '-') ? Q1_STAT_MINUS : (str[i] - '0');
        if (frame >= 0 && frame <= 10) {
            Q1_DrawScaledPic(base_x, base_y, x, y, scale, sb_nums[color ? 1 : 0][frame]);
        }
        x += 24;
    }
}

static void Q1_DrawSmallAmmoNum(int base_x, int base_y, int x, int y, float scale, int val)
{
    char str[16];
    Q_snprintf(str, sizeof(str), "%3d", Q_clip(val, 0, 999));
    qhandle_t font = Q1_GetConcharsFont();
    if (!font) return;
    int y0 = base_y + Q1_Sbar_Px((float)y, scale);
    int y1 = base_y + Q1_Sbar_Px((float)(y + 8), scale);
    int ch_h = max(1, y1 - y0);
    for (int i = 0; i < 3; i++) {
        if (str[i] != ' ') {
            /* Q1 gold small digits live at conchars indices 18..27 */
            int ch = 18 + (str[i] - '0');
            int x0 = base_x + Q1_Sbar_Px((float)(x + i * 8), scale);
            int x1 = base_x + Q1_Sbar_Px((float)(x + (i + 1) * 8), scale);
            R_DrawStretchChar(x0, y0, max(1, x1 - x0), ch_h, 0, ch, COLOR_WHITE, font);
        }
    }
}

static void Q1_DrawFace(int base_x, int base_y, float scale)
{
    if ((q1_cl.items & (Q1_IT_INVISIBILITY | Q1_IT_INVULNERABILITY)) ==
        (Q1_IT_INVISIBILITY | Q1_IT_INVULNERABILITY)) {
        Q1_DrawScaledPic(base_x, base_y, 112, 0, scale, sb_face_invis_invuln);
        return;
    }
    if (q1_cl.items & Q1_IT_QUAD) {
        Q1_DrawScaledPic(base_x, base_y, 112, 0, scale, sb_face_quad);
        return;
    }
    if (q1_cl.items & Q1_IT_INVISIBILITY) {
        Q1_DrawScaledPic(base_x, base_y, 112, 0, scale, sb_face_invis);
        return;
    }
    if (q1_cl.items & Q1_IT_INVULNERABILITY) {
        Q1_DrawScaledPic(base_x, base_y, 112, 0, scale, sb_face_invuln);
        return;
    }

    int f;
    if (q1_cl.stats[Q1_STAT_HEALTH] >= 100) f = 4;
    else f = Q_clip(q1_cl.stats[Q1_STAT_HEALTH] / 20, 0, 4);

    int anim = (q1_cl.time <= q1_cl.faceanimtime) ? 1 : 0;
    Q1_DrawScaledPic(base_x, base_y, 112, 0, scale, sb_faces[f][anim]);
}

static void Q1_DrawSoloScoreboard(int base_x, int base_y, float scale)
{
    char str[80];
    Q1_DrawScaledPic(base_x, base_y, 0, 0, scale, sb_scorebar);

    Q_snprintf(str, sizeof(str), "Monsters:%3d /%3d",
               q1_cl.stats[Q1_STAT_MONSTERS], q1_cl.stats[Q1_STAT_TOTALMONSTERS]);
    Q1_DrawScaledString(base_x, base_y, 8, 4, scale, str, false);

    Q_snprintf(str, sizeof(str), "Secrets :%3d /%3d",
               q1_cl.stats[Q1_STAT_SECRETS], q1_cl.stats[Q1_STAT_TOTALSECRETS]);
    Q1_DrawScaledString(base_x, base_y, 8, 12, scale, str, false);

    int minutes = (int)(q1_cl.time / 60.0);
    int seconds = (int)q1_cl.time - 60 * minutes;
    int tens = seconds / 10;
    int units = seconds - 10 * tens;
    Q_snprintf(str, sizeof(str), "Time :%3d:%d%d", minutes, tens, units);
    Q1_DrawScaledString(base_x, base_y, 184, 4, scale, str, false);

    int l = (int)strlen(q1_cl.levelname);
    Q1_DrawScaledString(base_x, base_y, 232 - l * 4, 12, scale, q1_cl.levelname, false);
}

static void Q1_DrawDeathmatchOverlay(float scale)
{
    int base_x = (r_config.width - Q1_Sbar_Px(320.0f, scale)) / 2;
    int base_y = (r_config.height - Q1_Sbar_Px(200.0f, scale)) / 2;

    if (pic_ranking) {
        int w = 0, h = 0;
        R_GetPicSize(&w, &h, pic_ranking);
        Q1_DrawScaledPic(base_x, base_y, (320 - w) / 2, 8, scale, pic_ranking);
    }

    int order[Q1_MAX_SCOREBOARD];
    int count = 0;
    for (int i = 0; i < q1_cl.maxclients; i++) {
        if (q1_cl.scores[i].name[0]) order[count++] = i;
    }
    for (int i = 0; i < count; i++) {
        for (int j = i + 1; j < count; j++) {
            if (q1_cl.scores[order[j]].frags > q1_cl.scores[order[i]].frags) {
                int tmp = order[i];
                order[i] = order[j];
                order[j] = tmp;
            }
        }
    }

    int y = 40;
    const uint32_t *pal = Q1_Palette_RGBA_Opaque();
    for (int i = 0; i < count; i++) {
        const q1_scoreboard_t *sc = &q1_cl.scores[order[i]];
        int top = ((sc->colors >> 4) & 15) * 16 + 8;
        int bot = (sc->colors & 15) * 16 + 8;
        color_t ctop = { .u32 = pal[Q_clip(top, 0, 255)] };
        color_t cbot = { .u32 = pal[Q_clip(bot, 0, 255)] };
        int bar_x = base_x + Q1_Sbar_Px(80.0f, scale);
        int bar_w = max(1, Q1_Sbar_Px(40.0f, scale));
        int bar_y0 = base_y + Q1_Sbar_Px((float)y, scale);
        int bar_y1 = base_y + Q1_Sbar_Px((float)(y + 4), scale);
        int bar_y2 = base_y + Q1_Sbar_Px((float)(y + 8), scale);
        R_DrawFill32(bar_x, bar_y0, bar_w, max(1, bar_y1 - bar_y0), ctop);
        R_DrawFill32(bar_x, bar_y1, bar_w, max(1, bar_y2 - bar_y1), cbot);

        char num[16];
        Q_snprintf(num, sizeof(num), "%3d", sc->frags);
        Q1_DrawScaledString(base_x, base_y, 88, y, scale, num, false);
        if (order[i] == q1_cl.viewentity - 1) {
            Q1_DrawScaledString(base_x, base_y, 72, y, scale, "\x10", false);
        }
        Q1_DrawScaledString(base_x, base_y, 136, y, scale, sc->name, false);
        y += 10;
    }
}

void Q1_Sbar_DrawSpeedrunOverlays(void)
{
    float scale = Q1_Sbar_Scale();
    cvar_t *show_timer = Cvar_FindVar("scr_showtimer");
    cvar_t *show_speed = Cvar_FindVar("scr_showspeed");
    int top_y = Q1_Sbar_Px(8.0f, scale);
    int line_step = max(1, Q1_Sbar_Px(10.0f, scale));

    if (show_timer && show_timer->integer) {
        double t = q1_cl.time;
        if (t < 0.0) t = 0.0;
        int mins = (int)(t / 60.0);
        double rem = t - (double)mins * 60.0;
        int secs = (int)rem;
        int ms = (int)((rem - (double)secs) * 1000.0 + 0.5);
        if (ms >= 1000) { ms -= 1000; secs++; }
        if (secs >= 60) { secs -= 60; mins++; }
        char tbuf[32];
        Q_snprintf(tbuf, sizeof(tbuf), "%02d:%02d.%03d", mins, secs, ms);
        int x = r_config.width - Q1_Sbar_Px((float)((int)strlen(tbuf) * 8 + 8), scale);
        Q1_DrawScaledString(x, top_y, 0, 0, scale, tbuf, false);
        top_y += line_step;
    }

    if (show_speed && show_speed->integer) {
        float hspeed = sqrtf(q1_cl.velocity[0] * q1_cl.velocity[0] +
                             q1_cl.velocity[1] * q1_cl.velocity[1]);
        char sbuf[32];
        Q_snprintf(sbuf, sizeof(sbuf), "%4.0f ups", hspeed);
        int x = r_config.width - Q1_Sbar_Px((float)((int)strlen(sbuf) * 8 + 8), scale);
        Q1_DrawScaledString(x, top_y, 0, 0, scale, sbuf, true);
        top_y += line_step;
    }

    if (q1_cls.demoplayback && (q1_cls.demo_paused || fabsf((float)q1_cls.demo_speed - 1.0f) > 0.01f)) {
        char dbuf[32];
        if (q1_cls.demo_paused) {
            Q_strlcpy(dbuf, "DEMO PAUSED", sizeof(dbuf));
        } else {
            Q_snprintf(dbuf, sizeof(dbuf), "DEMO %.2fx", q1_cls.demo_speed);
        }
        int x = r_config.width - Q1_Sbar_Px((float)((int)strlen(dbuf) * 8 + 8), scale);
        Q1_DrawScaledString(x, top_y, 0, 0, scale, dbuf, true);
    }
}

static void Q1_Sbar_DrawModernWidescreen(float scale)
{
    int pad = Q1_Sbar_Px(12.0f, scale);
    int y = r_config.height - Q1_Sbar_Px(28.0f, scale);

    /* Bottom-left: Health + Armor */
    R_DrawFill32(pad - Q1_Sbar_Px(4.0f, scale), y - Q1_Sbar_Px(4.0f, scale),
                 max(1, Q1_Sbar_Px(196.0f, scale)), max(1, Q1_Sbar_Px(30.0f, scale)),
                 COLOR_RGBA(0, 0, 0, 128));
    Q1_DrawFace(pad - Q1_Sbar_Px(112.0f, scale), y, scale);
    Q1_DrawNum(pad, y, 26, 0, scale, q1_cl.stats[Q1_STAT_HEALTH], 3,
               q1_cl.stats[Q1_STAT_HEALTH] <= 25);

    if (q1_cl.items & Q1_IT_INVULNERABILITY) {
        Q1_DrawScaledPic(pad, y, 102, 0, scale, sb_face_invuln);
        Q1_DrawNum(pad, y, 126, 0, scale, 666, 3, 1);
    } else if (q1_cl.stats[Q1_STAT_ARMOR] > 0) {
        if (q1_cl.items & Q1_IT_ARMOR3)      Q1_DrawScaledPic(pad, y, 102, 0, scale, sb_armor[2]);
        else if (q1_cl.items & Q1_IT_ARMOR2) Q1_DrawScaledPic(pad, y, 102, 0, scale, sb_armor[1]);
        else if (q1_cl.items & Q1_IT_ARMOR1) Q1_DrawScaledPic(pad, y, 102, 0, scale, sb_armor[0]);
        Q1_DrawNum(pad, y, 126, 0, scale, q1_cl.stats[Q1_STAT_ARMOR], 3,
                   q1_cl.stats[Q1_STAT_ARMOR] <= 25);
    }

    /* Bottom-right: Ammo + Keys/Powerups */
    int rx = r_config.width - pad - Q1_Sbar_Px(104.0f, scale);
    R_DrawFill32(rx - Q1_Sbar_Px(4.0f, scale), y - Q1_Sbar_Px(4.0f, scale),
                 max(1, Q1_Sbar_Px(108.0f, scale)), max(1, Q1_Sbar_Px(30.0f, scale)),
                 COLOR_RGBA(0, 0, 0, 128));
    if (q1_cl.items & Q1_IT_SHELLS)       Q1_DrawScaledPic(rx, y, 0, 0, scale, sb_ammo[0]);
    else if (q1_cl.items & Q1_IT_NAILS)   Q1_DrawScaledPic(rx, y, 0, 0, scale, sb_ammo[1]);
    else if (q1_cl.items & Q1_IT_ROCKETS) Q1_DrawScaledPic(rx, y, 0, 0, scale, sb_ammo[2]);
    else if (q1_cl.items & Q1_IT_CELLS)   Q1_DrawScaledPic(rx, y, 0, 0, scale, sb_ammo[3]);
    Q1_DrawNum(rx, y, 26, 0, scale, q1_cl.stats[Q1_STAT_AMMO], 3,
               q1_cl.stats[Q1_STAT_AMMO] <= 10);

    int kx = rx - Q1_Sbar_Px(20.0f, scale);
    int kstep = Q1_Sbar_Px(18.0f, scale);
    for (int i = 0; i < 6; i++) {
        if (q1_cl.items & (1 << (17 + i))) {
            Q1_DrawScaledPic(kx, y + Q1_Sbar_Px(4.0f, scale), 0, 0, scale, sb_items[i]);
            kx -= kstep;
        }
    }
}

void Q1_Sbar_Draw(void)
{
    if (Com_GameIsHexen2()) {
        H2_Sbar_Draw();
        return;
    }
    float scale = Q1_Sbar_Scale();

    cvar_t *vs = Cvar_FindVar("viewsize");
    int viewsize = vs ? vs->integer : 100;
    if (viewsize >= 120) return;

    cvar_t *style = Cvar_FindVar("scr_sbarstyle");
    if (style && style->integer == 1 && !q1_cl.showscores && q1_cl.stats[Q1_STAT_HEALTH] > 0) {
        Q1_Sbar_DrawModernWidescreen(scale);
        return;
    }

    int sbar_x = (r_config.width - Q1_Sbar_Px(320.0f, scale)) / 2;
    int sbar_y = r_config.height - Q1_Sbar_Px(24.0f, scale);
    int ibar_y = r_config.height - Q1_Sbar_Px(48.0f, scale);

    bool hipnotic = Q1_IsHipnotic();
    bool rogue = Q1_IsRogue();

    /* Inventory bar (when viewsize <= 100) */
    if (viewsize <= 100) {
        if (rogue) {
            int rbar = (q1_cl.stats[Q1_STAT_ACTIVEWEAPON] >= Q1_RIT_LAVA_NAILGUN) ? 0 : 1;
            Q1_DrawScaledPic(sbar_x, ibar_y, 0, 0, scale, rsb_invbar[rbar] ? rsb_invbar[rbar] : sb_ibar);
        } else {
            Q1_DrawScaledPic(sbar_x, ibar_y, 0, 0, scale, sb_ibar);
        }

        /* Standard 7 weapons */
        for (int i = 0; i < 7; i++) {
            if (q1_cl.items & (Q1_IT_SHOTGUN << i)) {
                double elapsed = q1_cl.time - q1_cl.item_gettime[i];
                int flashon = (int)(elapsed * 10.0);
                if (flashon >= 10) {
                    flashon = (q1_cl.stats[Q1_STAT_ACTIVEWEAPON] == (Q1_IT_SHOTGUN << i)) ? 1 : 0;
                } else {
                    flashon = (flashon % 5) + 2;
                }
                if (flashon >= 0 && flashon < 7) {
                    Q1_DrawScaledPic(sbar_x, ibar_y, i * 24, 8, scale, sb_weapons[flashon][i]);
                }
            }
        }

        /* Hipnotic bonus weapons */
        if (hipnotic) {
            if (q1_cl.items & Q1_HIT_LASER_CANNON) {
                int fl = (q1_cl.stats[Q1_STAT_ACTIVEWEAPON] == Q1_HIT_LASER_CANNON) ? 1 : 0;
                Q1_DrawScaledPic(sbar_x, ibar_y, 176, 8, scale, hsb_weapons[fl][0]);
            }
            if (q1_cl.items & Q1_HIT_MJOLNIR) {
                int fl = (q1_cl.stats[Q1_STAT_ACTIVEWEAPON] == Q1_HIT_MJOLNIR) ? 1 : 0;
                Q1_DrawScaledPic(sbar_x, ibar_y, 192, 8, scale, hsb_weapons[fl][1]);
            }
        }

        /* Rogue alternate weapons */
        if (rogue) {
            int aw = q1_cl.stats[Q1_STAT_ACTIVEWEAPON];
            if (aw >= Q1_RIT_LAVA_NAILGUN) {
                for (int i = 0; i < 5; i++) {
                    if (aw == (Q1_RIT_LAVA_NAILGUN << i)) {
                        Q1_DrawScaledPic(sbar_x, ibar_y, (i + 2) * 24, 8, scale, rsb_weapons[i]);
                    }
                }
            }
        }

        /* Small ammo counters */
        for (int i = 0; i < 4; i++) {
            Q1_DrawSmallAmmoNum(sbar_x, ibar_y, (6 * i + 1) * 8 - 2, 0, scale,
                                q1_cl.stats[Q1_STAT_SHELLS + i]);
        }

        /* Keys & powerups */
        for (int i = 0; i < 6; i++) {
            if (q1_cl.items & (1 << (17 + i))) {
                Q1_DrawScaledPic(sbar_x, ibar_y, 192 + i * 16, 8, scale, sb_items[i]);
            }
        }
        if (hipnotic) {
            if (q1_cl.items & Q1_HIT_WETSUIT)        Q1_DrawScaledPic(sbar_x, ibar_y, 288, 8, scale, hsb_items[0]);
            if (q1_cl.items & Q1_HIT_EMPATHY_SHIELDS) Q1_DrawScaledPic(sbar_x, ibar_y, 304, 8, scale, hsb_items[1]);
        } else if (rogue) {
            if (q1_cl.items & Q1_RIT_SHIELD)   Q1_DrawScaledPic(sbar_x, ibar_y, 288, 8, scale, rsb_items[0]);
            if (q1_cl.items & Q1_RIT_ANTIGRAV) Q1_DrawScaledPic(sbar_x, ibar_y, 304, 8, scale, rsb_items[1]);
        } else {
            /* Episode runes (sigils 1..4) */
            for (int i = 0; i < 4; i++) {
                if (q1_cl.items & (1 << (28 + i))) {
                    Q1_DrawScaledPic(sbar_x, ibar_y, 288 + i * 8, 8, scale, sb_sigil[i]);
                }
            }
        }
    }

    /* Main bottom status bar (armor / face+health / ammo) or solo scoreboard */
    if (q1_cl.showscores || q1_cl.stats[Q1_STAT_HEALTH] <= 0) {
        if (q1_cl.gametype == Q1_GAME_DEATHMATCH && q1_cl.maxclients > 1) {
            Q1_DrawDeathmatchOverlay(scale);
        } else {
            Q1_DrawSoloScoreboard(sbar_x, sbar_y, scale);
            return;
        }
    }

    Q1_DrawScaledPic(sbar_x, sbar_y, 0, 0, scale, sb_sbar);

    /* Armor icon & value */
    if (q1_cl.items & Q1_IT_INVULNERABILITY) {
        Q1_DrawNum(sbar_x, sbar_y, 24, 0, scale, 666, 3, 1);
        Q1_DrawScaledPic(sbar_x, sbar_y, 0, 0, scale, sb_face_invuln);
    } else {
        Q1_DrawNum(sbar_x, sbar_y, 24, 0, scale, q1_cl.stats[Q1_STAT_ARMOR], 3,
                   q1_cl.stats[Q1_STAT_ARMOR] <= 25);
        if (q1_cl.items & Q1_IT_ARMOR3)      Q1_DrawScaledPic(sbar_x, sbar_y, 0, 0, scale, sb_armor[2]);
        else if (q1_cl.items & Q1_IT_ARMOR2) Q1_DrawScaledPic(sbar_x, sbar_y, 0, 0, scale, sb_armor[1]);
        else if (q1_cl.items & Q1_IT_ARMOR1) Q1_DrawScaledPic(sbar_x, sbar_y, 0, 0, scale, sb_armor[0]);
    }

    /* Face & health */
    Q1_DrawFace(sbar_x, sbar_y, scale);
    Q1_DrawNum(sbar_x, sbar_y, 136, 0, scale, q1_cl.stats[Q1_STAT_HEALTH], 3,
               q1_cl.stats[Q1_STAT_HEALTH] <= 25);

    /* Active ammo icon & count */
    if (rogue && (q1_cl.items & (Q1_RIT_LAVA_NAILS | Q1_RIT_PLASMA_AMMO | Q1_RIT_MULTI_ROCKETS))) {
        if (q1_cl.items & Q1_RIT_LAVA_NAILS)         Q1_DrawScaledPic(sbar_x, sbar_y, 224, 0, scale, rsb_ammo[0]);
        else if (q1_cl.items & Q1_RIT_MULTI_ROCKETS) Q1_DrawScaledPic(sbar_x, sbar_y, 224, 0, scale, rsb_ammo[1]);
        else if (q1_cl.items & Q1_RIT_PLASMA_AMMO)   Q1_DrawScaledPic(sbar_x, sbar_y, 224, 0, scale, rsb_ammo[2]);
    } else {
        if (q1_cl.items & Q1_IT_SHELLS)       Q1_DrawScaledPic(sbar_x, sbar_y, 224, 0, scale, sb_ammo[0]);
        else if (q1_cl.items & Q1_IT_NAILS)   Q1_DrawScaledPic(sbar_x, sbar_y, 224, 0, scale, sb_ammo[1]);
        else if (q1_cl.items & Q1_IT_ROCKETS) Q1_DrawScaledPic(sbar_x, sbar_y, 224, 0, scale, sb_ammo[2]);
        else if (q1_cl.items & Q1_IT_CELLS)   Q1_DrawScaledPic(sbar_x, sbar_y, 224, 0, scale, sb_ammo[3]);
    }

    Q1_DrawNum(sbar_x, sbar_y, 248, 0, scale, q1_cl.stats[Q1_STAT_AMMO], 3,
               q1_cl.stats[Q1_STAT_AMMO] <= 10);
    (void)rsb_teambord;
}

void Q1_Sbar_DrawCenterPrint(void)
{
    if (q1_cl.centertime_off <= 0.0 || !q1_cl.centerstring[0]) return;
    qhandle_t font = Q1_GetConcharsFont();
    if (!font) return;

    float scale = Q1_Sbar_Scale();
    int row_h = max(1, Q1_Sbar_Px(8.0f, scale));
    int y = (q1_cl.center_lines <= 4)
                ? (int)(r_config.height * 0.35f)
                : (r_config.height - Q1_Sbar_Px((float)(q1_cl.center_lines * 8), scale)) / 2;

    char expanded[1024];
    Q1_Loc_Expand(q1_cl.centerstring, expanded, sizeof(expanded));
    const char *start = expanded;
    while (*start) {
        int len = 0;
        while (start[len] && start[len] != '\n' && len < 40) len++;
        int x = (r_config.width - Q1_Sbar_Px((float)(len * 8), scale)) / 2;
        for (int i = 0; i < len; i++) {
            int cx0 = x + Q1_Sbar_Px((float)(i * 8), scale);
            int cx1 = x + Q1_Sbar_Px((float)((i + 1) * 8), scale);
            R_DrawStretchChar(cx0, y, max(1, cx1 - cx0), row_h, 0,
                              (unsigned char)start[i], COLOR_WHITE, font);
        }
        y += row_h;
        start += len;
        if (*start == '\n') start++;
    }
}

void Q1_Sbar_DrawIntermission(void)
{
    float scale = Q1_Sbar_Scale();
    int base_x = (r_config.width - Q1_Sbar_Px(320.0f, scale)) / 2;
    int base_y = (r_config.height - Q1_Sbar_Px(200.0f, scale)) / 2;

    Q1_DrawScaledPic(base_x, base_y, 64, 24, scale, pic_complete);
    Q1_DrawScaledPic(base_x, base_y, 0, 56, scale, pic_inter);

    int dig = (int)(q1_cl.completed_time / 60.0);
    Q1_DrawNum(base_x, base_y, 160, 64, scale, dig, 3, 0);
    int num = (int)q1_cl.completed_time - dig * 60;
    Q1_DrawScaledPic(base_x, base_y, 234, 64, scale, sb_colon);
    Q1_DrawScaledPic(base_x, base_y, 246, 64, scale, sb_nums[0][Q_clip(num / 10, 0, 9)]);
    Q1_DrawScaledPic(base_x, base_y, 266, 64, scale, sb_nums[0][Q_clip(num % 10, 0, 9)]);

    Q1_DrawNum(base_x, base_y, 160, 104, scale, q1_cl.stats[Q1_STAT_SECRETS], 3, 0);
    Q1_DrawScaledPic(base_x, base_y, 232, 104, scale, sb_slash);
    Q1_DrawNum(base_x, base_y, 240, 104, scale, q1_cl.stats[Q1_STAT_TOTALSECRETS], 3, 0);

    Q1_DrawNum(base_x, base_y, 160, 144, scale, q1_cl.stats[Q1_STAT_MONSTERS], 3, 0);
    Q1_DrawScaledPic(base_x, base_y, 232, 144, scale, sb_slash);
    Q1_DrawNum(base_x, base_y, 240, 144, scale, q1_cl.stats[Q1_STAT_TOTALMONSTERS], 3, 0);
}

void Q1_Sbar_DrawFinale(void)
{
    float scale = Q1_Sbar_Scale();
    int base_x = (r_config.width - Q1_Sbar_Px(320.0f, scale)) / 2;
    int base_y = (r_config.height - Q1_Sbar_Px(200.0f, scale)) / 2;

    if (pic_finale) {
        int w = 0, h = 0;
        R_GetPicSize(&w, &h, pic_finale);
        Q1_DrawScaledPic(base_x, base_y, (320 - w) / 2, 16, scale, pic_finale);
    }

    /* Typewriter reveal of finale text */
    qhandle_t font = Q1_GetConcharsFont();
    if (!font) return;
    int remaining = (int)((q1_cl.time - q1_cl.completed_time) * 20.0);
    if (remaining < 0) remaining = 0;

    int row_h = max(1, Q1_Sbar_Px(8.0f, scale));
    int y = base_y + Q1_Sbar_Px(56.0f, scale);
    char expanded[1024];
    Q1_Loc_Expand(q1_cl.centerstring, expanded, sizeof(expanded));
    const char *start = expanded;
    while (*start && remaining > 0) {
        int len = 0;
        while (start[len] && start[len] != '\n' && len < 40) len++;
        int x = (r_config.width - Q1_Sbar_Px((float)(len * 8), scale)) / 2;
        for (int i = 0; i < len && remaining > 0; i++, remaining--) {
            int cx0 = x + Q1_Sbar_Px((float)(i * 8), scale);
            int cx1 = x + Q1_Sbar_Px((float)((i + 1) * 8), scale);
            R_DrawStretchChar(cx0, y, max(1, cx1 - cx0), row_h, 0,
                              (unsigned char)start[i], COLOR_WHITE, font);
        }
        y += row_h;
        start += len;
        if (*start == '\n') start++;
    }
}

void Q1_Sbar_DrawPause(void)
{
    if (!pic_pause) return;
    float scale = Q1_Sbar_Scale();
    int w = 0, h = 0;
    R_GetPicSize(&w, &h, pic_pause);
    int sw = max(1, Q1_Sbar_Px((float)w, scale));
    int sh = max(1, Q1_Sbar_Px((float)h, scale));
    int x = (r_config.width - sw) / 2;
    int y = (r_config.height - sh) / 2;
    R_DrawStretchPic(x, y, sw, sh, COLOR_WHITE, pic_pause);
}

void Q1_Sbar_DrawLoading(void)
{
    if (!pic_loading) return;
    float scale = Q1_Sbar_Scale();
    int w = 0, h = 0;
    R_GetPicSize(&w, &h, pic_loading);
    int sw = max(1, Q1_Sbar_Px((float)w, scale));
    int sh = max(1, Q1_Sbar_Px((float)h, scale));
    int x = (r_config.width - sw) / 2;
    int y = (r_config.height - sh) / 2;
    R_DrawStretchPic(x, y, sw, sh, COLOR_WHITE, pic_loading);
}
