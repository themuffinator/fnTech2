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
#include "q1/qw_defs.h"
#include "q1/q1_client.h"
#include "q1/q1_loc.h"
#include "q1/q1_server.h"
#include "common/aspect.h"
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

/* Full-screen / overlay LMP graphics & optional Q1RE KFont */
static qhandle_t pic_pause;
static qhandle_t pic_loading;
static qhandle_t pic_complete;
static qhandle_t pic_inter;
static qhandle_t pic_finale;
static qhandle_t pic_ranking;
static kfont_t   q1_kfont;

static struct {
    cvar_t *sbarscale;
    cvar_t *sbaralpha;
    cvar_t *usekfont;
    cvar_t *skill;
    cvar_t *hud_aspect;
    cvar_t *showfps;
    cvar_t *showframetime;
    cvar_t *showtimer;
    cvar_t *showspeed;
    cvar_t *showkills;
    cvar_t *showstats;
    cvar_t *showmapname;
    cvar_t *r_speeds;
    cvar_t *demobar;
    cvar_t *viewsize;
    cvar_t *sbarstyle;
    cvar_t *intermission_mapname;
    cvar_t *showloading;
} q1_sbar_cvars;

static inline cvar_t *q1_sbar_cvar(cvar_t **slot, const char *name)
{
    if (!*slot)
        *slot = Cvar_FindVar(name);
    return *slot;
}

void Q1_Sbar_Init(void)
{
    /* Registration occurs via Q1_Sbar_RegisterMedia once renderer is ready */
    memset(&q1_sbar_cvars, 0, sizeof(q1_sbar_cvars));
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

    memset(&q1_kfont, 0, sizeof(q1_kfont));
    SCR_LoadKFont(&q1_kfont, "fonts/qconfont.kfont");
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

    cvar_t *sc = q1_sbar_cvar(&q1_sbar_cvars.sbarscale, "scr_sbarscale");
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
    cvar_t *sba = q1_sbar_cvar(&q1_sbar_cvars.sbaralpha, "scr_sbaralpha");
    if (sba && sba->value < 0.999f) {
        col.a = (byte)Q_clipf(sba->value * 255.0f + 0.5f, 0.0f, 255.0f);
    }
    int x0 = base_x + Q1_Sbar_Px((float)x, scale);
    int y0 = base_y + Q1_Sbar_Px((float)y, scale);
    int x1 = base_x + Q1_Sbar_Px((float)(x + w), scale);
    int y1 = base_y + Q1_Sbar_Px((float)(y + h), scale);
    R_DrawStretchPic(x0, y0, max(1, x1 - x0), max(1, y1 - y0), col, pic);
}

static bool Q1_Sbar_UseKFont(bool alt)
{
    if (alt || !q1_kfont.pic || q1_kfont.line_height == 0) {
        return false;
    }
    cvar_t *uk = q1_sbar_cvar(&q1_sbar_cvars.usekfont, "scr_usekfont");
    return uk && uk->integer != 0;
}

static int Q1_Sbar_MeasureKFontLen(const char *s, int len, int kscale)
{
    int w = 0;
    for (int i = 0; i < len && s[i]; i++) {
        unsigned char c = (unsigned char)s[i];
        if (c == ' ') {
            w += 5 * kscale;
            continue;
        }
        const kfont_char_t *ch = SCR_KFontLookup(&q1_kfont, c);
        if (ch && ch->w > 0) {
            w += (int)ch->w * kscale;
        } else {
            w += 8 * kscale;
        }
    }
    return w;
}

static void Q1_DrawScaledStringLen(int base_x, int base_y, int x, int y, float scale,
                                   const char *s, int max_len, bool alt)
{
    if (!s || max_len <= 0) return;
    int y0 = base_y + Q1_Sbar_Px((float)y, scale);
    int y1 = base_y + Q1_Sbar_Px((float)(y + 8), scale);
    int ch_h = max(1, y1 - y0);

    if (Q1_Sbar_UseKFont(alt)) {
        int kscale = max(1, (int)floorf((float)ch_h / (float)max(1, (int)q1_kfont.line_height) + 0.5f));
        int px = base_x + Q1_Sbar_Px((float)x, scale);
        int py = y0 + (ch_h - (int)q1_kfont.line_height * kscale) / 2;
        for (int i = 0; i < max_len && s[i]; i++) {
            unsigned char c = (unsigned char)s[i];
            if (c == ' ') {
                px += 5 * kscale;
            } else {
                px += R_DrawKFontChar(px, py, kscale, 0, c, COLOR_WHITE, &q1_kfont);
            }
        }
        return;
    }

    qhandle_t font = Q1_GetConcharsFont();
    if (!font) return;
    for (int col = 0; col < max_len && s[col]; col++) {
        unsigned char c = (unsigned char)s[col];
        if (alt) c |= 128;
        int x0 = base_x + Q1_Sbar_Px((float)(x + col * 8), scale);
        int x1 = base_x + Q1_Sbar_Px((float)(x + (col + 1) * 8), scale);
        R_DrawStretchChar(x0, y0, max(1, x1 - x0), ch_h, 0, c, COLOR_WHITE, font);
    }
}

static void Q1_DrawScaledString(int base_x, int base_y, int x, int y, float scale, const char *s, bool alt)
{
    if (!s) return;
    Q1_DrawScaledStringLen(base_x, base_y, x, y, scale, s, (int)strlen(s), alt);
}

static void Q1_DrawNum(int base_x, int base_y, int x, int y, float scale, int num, int digits, int color)
{
    char str[16];
    Q_snprintf(str, sizeof(str), "%d", num);
    int len = (int)strlen(str);
    if (len < digits) x += (digits - len) * 24;

    for (int i = 0; i < len; i++) {
        int frame = (str[i] == '-') ? Q1_STAT_MINUS : (str[i] - '0');
        if (frame >= 0 && frame <= 10) {
            Q1_DrawScaledPic(base_x, base_y, x, y, scale, sb_nums[color ? 1 : 0][frame]);
        }
        x += 24;
    }
}

static void Q1_DrawNumLeft(int base_x, int base_y, int x, int y, float scale, int num, int color)
{
    char str[16];
    Q_snprintf(str, sizeof(str), "%d", num);
    int len = (int)strlen(str);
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
    char mon_str[48];
    char sec_str[48];
    char time_str[32];
    char name_str[48];

    Q1_DrawScaledPic(base_x, base_y, 0, 0, scale, sb_scorebar);

    int mon_cur = q1_cl.stats[Q1_STAT_MONSTERS];
    int mon_tot = q1_cl.stats[Q1_STAT_TOTALMONSTERS];
    if (mon_cur >= 1000 || mon_tot >= 1000) {
        Q_snprintf(mon_str, sizeof(mon_str), "Monsters:%d/%d", mon_cur, mon_tot);
    } else {
        Q_snprintf(mon_str, sizeof(mon_str), "Monsters:%3d /%3d", mon_cur, mon_tot);
    }
    Q1_DrawScaledString(base_x, base_y, 8, 4, scale, mon_str, false);

    int sec_cur = q1_cl.stats[Q1_STAT_SECRETS];
    int sec_tot = q1_cl.stats[Q1_STAT_TOTALSECRETS];
    if (sec_cur >= 1000 || sec_tot >= 1000) {
        Q_snprintf(sec_str, sizeof(sec_str), "Secrets :%d/%d", sec_cur, sec_tot);
    } else {
        Q_snprintf(sec_str, sizeof(sec_str), "Secrets :%3d /%3d", sec_cur, sec_tot);
    }
    Q1_DrawScaledString(base_x, base_y, 8, 12, scale, sec_str, false);

    int minutes = (int)(q1_cl.time / 60.0);
    int seconds = (int)q1_cl.time - 60 * minutes;
    int tens = seconds / 10;
    int units = seconds - 10 * tens;
    Q_snprintf(time_str, sizeof(time_str), "Time :%3d:%d%d", minutes, tens, units);
    int time_x = max(184, 8 + (int)strlen(mon_str) * 8 + 8);
    if (time_x + (int)strlen(time_str) * 8 > 316) {
        time_x = max(8, 316 - (int)strlen(time_str) * 8);
    }
    Q1_DrawScaledString(base_x, base_y, time_x, 4, scale, time_str, false);

    int sec_end_x = 8 + (int)strlen(sec_str) * 8 + 8;
    int avail_w = 316 - sec_end_x;
    int max_name_chars = avail_w / 8;
    if (max_name_chars > 0) {
        Q1_FormatScoreboardMapName(q1_cl.levelname, max_name_chars, name_str, sizeof(name_str));
        int l = (int)strlen(name_str);
        int name_x = 232 - l * 4;
        if (name_x < sec_end_x) {
            name_x = sec_end_x;
        }
        if (name_x + l * 8 > 316) {
            name_x = max(sec_end_x, 316 - l * 8);
        }
        Q1_DrawScaledString(base_x, base_y, name_x, 12, scale, name_str, false);
    }

    /* Named skill level strip directly above solo scoreboard (#98) */
    {
        cvar_t *sk = q1_sbar_cvar(&q1_sbar_cvars.skill, "skill");
        int skill_val = sk ? sk->integer : 1;
        char skill_str[32];
        Q_snprintf(skill_str, sizeof(skill_str), "Skill: %s", Q1_SkillName(skill_val));
        int slen = (int)strlen(skill_str);
        int sx = (320 - slen * 8) / 2;
        R_DrawFill32(base_x + Q1_Sbar_Px((float)(sx - 4), scale),
                     base_y - Q1_Sbar_Px(11.0f, scale),
                     max(1, Q1_Sbar_Px((float)(slen * 8 + 8), scale)),
                     max(1, Q1_Sbar_Px(10.0f, scale)),
                     COLOR_RGBA(0, 0, 0, 160));
        Q1_DrawScaledString(base_x, base_y, sx, -10, scale, skill_str, true);
    }
}

static void QW_DrawDeathmatchOverlay(float scale)
{
    int base_x = (r_config.width - Q1_Sbar_Px(320.0f, scale)) / 2;
    int base_y = (r_config.height - Q1_Sbar_Px(200.0f, scale)) / 2;

    if (pic_ranking) {
        int w = 0, h = 0;
        R_GetPicSize(&w, &h, pic_ranking);
        Q1_DrawScaledPic(base_x, base_y, (320 - w) / 2, 8, scale, pic_ranking);
    }

    /* Darkened scoreboard backdrop for high legibility on both GL and Vulkan */
    R_DrawFill32(base_x + Q1_Sbar_Px(4.0f, scale),
                 base_y + Q1_Sbar_Px(28.0f, scale),
                 max(1, Q1_Sbar_Px(312.0f, scale)),
                 max(1, Q1_Sbar_Px(164.0f, scale)),
                 COLOR_RGBA(0, 0, 0, 165));

    const char *teamplay_str = QW_CL_GetServerInfoValue("teamplay");
    bool show_team = (teamplay_str && atoi(teamplay_str) != 0);

    if (show_team) {
        Q1_DrawScaledString(base_x, base_y, 8, 32, scale, "ping pl time frags team name", true);
        Q1_DrawScaledString(base_x, base_y, 8, 40, scale, "---- -- ---- ----- ---- ----", false);
    } else {
        Q1_DrawScaledString(base_x, base_y, 8, 32, scale, "ping pl time frags  name", true);
        Q1_DrawScaledString(base_x, base_y, 8, 40, scale, "---- -- ---- -----  ----", false);
    }

    int order[QW_MAX_CLIENTS];
    int count = 0;
    int maxp = QW_CL_GetMaxPlayers();
    for (int i = 0; i < maxp && i < QW_MAX_CLIENTS; i++) {
        const qw_player_info_t *pi = QW_CL_GetPlayerInfo(i);
        if (pi && pi->name[0]) {
            order[count++] = i;
        }
    }
    for (int i = 0; i < count; i++) {
        for (int j = i + 1; j < count; j++) {
            const qw_player_info_t *a = QW_CL_GetPlayerInfo(order[i]);
            const qw_player_info_t *b = QW_CL_GetPlayerInfo(order[j]);
            int sa = a->spectator ? -99999 : a->frags;
            int sb = b->spectator ? -99999 : b->frags;
            if (sb > sa) {
                int tmp = order[i];
                order[i] = order[j];
                order[j] = tmp;
            }
        }
    }

    int y = 50;
    const uint32_t *pal = Q1_Palette_RGBA_Opaque();
    double now = QW_CL_GetRealTime();
    for (int i = 0; i < count && y <= 180; i++) {
        const qw_player_info_t *pi = QW_CL_GetPlayerInfo(order[i]);
        int mins = (pi->entertime > 0.0 && now >= pi->entertime)
                       ? (int)((now - pi->entertime) / 60.0)
                       : 0;
        char left[32];
        Q_snprintf(left, sizeof(left), "%4d %2d %4d", Q_clip(pi->ping, 0, 9999), Q_clip(pi->pl, 0, 99), Q_clip(mins, 0, 9999));
        Q1_DrawScaledString(base_x, base_y, 8, y, scale, left, false);

        if (pi->spectator) {
            Q1_DrawScaledString(base_x, base_y, 112, y, scale, "(spec)", true);
            Q1_DrawScaledString(base_x, base_y, show_team ? 200 : 168, y, scale, pi->name, false);
        } else {
            int top = Q_clip(pi->topcolor, 0, 13) * 16 + 8;
            int bot = Q_clip(pi->bottomcolor, 0, 13) * 16 + 8;
            color_t ctop = { .u32 = pal[top] };
            color_t cbot = { .u32 = pal[bot] };
            int bar_x = base_x + Q1_Sbar_Px(112.0f, scale);
            int bar_w = max(1, Q1_Sbar_Px(40.0f, scale));
            int bar_y0 = base_y + Q1_Sbar_Px((float)y, scale);
            int bar_y1 = base_y + Q1_Sbar_Px((float)(y + 4), scale);
            int bar_y2 = base_y + Q1_Sbar_Px((float)(y + 8), scale);
            R_DrawFill32(bar_x, bar_y0, bar_w, max(1, bar_y1 - bar_y0), ctop);
            R_DrawFill32(bar_x, bar_y1, bar_w, max(1, bar_y2 - bar_y1), cbot);

            char fnum[16];
            Q_snprintf(fnum, sizeof(fnum), "%3d", pi->frags);
            Q1_DrawScaledString(base_x, base_y, 120, y, scale, fnum, false);
            if (order[i] == q1_cl.viewentity - 1) {
                Q1_DrawScaledString(base_x, base_y, 104, y, scale, "\x10", false);
                Q1_DrawScaledString(base_x, base_y, 152, y, scale, "\x11", false);
            }
            if (show_team) {
                char tbuf[8];
                Q_snprintf(tbuf, sizeof(tbuf), "%-4.4s", pi->team);
                Q1_DrawScaledString(base_x, base_y, 160, y, scale, tbuf, true);
                Q1_DrawScaledString(base_x, base_y, 200, y, scale, pi->name, false);
            } else {
                Q1_DrawScaledString(base_x, base_y, 168, y, scale, pi->name, false);
            }
        }
        y += 10;
    }
}

static void Q1_DrawDeathmatchOverlay(float scale)
{
    if (Com_GameIsQW()) {
        QW_DrawDeathmatchOverlay(scale);
        return;
    }
    int base_x = (r_config.width - Q1_Sbar_Px(320.0f, scale)) / 2;
    int base_y = (r_config.height - Q1_Sbar_Px(200.0f, scale)) / 2;

    if (pic_ranking) {
        int w = 0, h = 0;
        R_GetPicSize(&w, &h, pic_ranking);
        Q1_DrawScaledPic(base_x, base_y, (320 - w) / 2, 8, scale, pic_ranking);
    }

    /* Match clock below ranking banner (#98) */
    {
        double t = q1_cl.time > 0.0 ? q1_cl.time : 0.0;
        int mins = (int)(t / 60.0);
        int secs = (int)t - mins * 60;
        char clock_str[32];
        Q_snprintf(clock_str, sizeof(clock_str), "Time %d:%02d", mins, secs);
        int cx = (320 - (int)strlen(clock_str) * 8) / 2;
        Q1_DrawScaledString(base_x, base_y, cx, 30, scale, clock_str, true);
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

    int y = 42;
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

static void Q1_Sbar_DrawCenteredWrappedLine(int y, float scale, const char *s, int len);

void Q1_Sbar_DrawSpeedrunOverlays(void)
{
    float scale = Q1_Sbar_Scale();
    cvar_t *hud_aspect   = q1_sbar_cvar(&q1_sbar_cvars.hud_aspect, "scr_hud_aspect");
    aspect_crop_rect_t hr = Aspect_CalcHudViewportRect(
        r_config.width, r_config.height, hud_aspect ? hud_aspect->string : "auto");
    int right_edge = hr.x + hr.width;

    cvar_t *show_fps     = q1_sbar_cvar(&q1_sbar_cvars.showfps, "scr_showfps");
    cvar_t *show_ft      = q1_sbar_cvar(&q1_sbar_cvars.showframetime, "scr_showframetime");
    cvar_t *show_timer   = q1_sbar_cvar(&q1_sbar_cvars.showtimer, "scr_showtimer");
    cvar_t *show_speed   = q1_sbar_cvar(&q1_sbar_cvars.showspeed, "scr_showspeed");
    cvar_t *show_kills   = q1_sbar_cvar(&q1_sbar_cvars.showkills, "scr_showkills");
    cvar_t *show_stats   = q1_sbar_cvar(&q1_sbar_cvars.showstats, "scr_showstats");
    cvar_t *show_mapname = q1_sbar_cvar(&q1_sbar_cvars.showmapname, "scr_showmapname");
    cvar_t *r_speeds_cv  = q1_sbar_cvar(&q1_sbar_cvars.r_speeds, "r_speeds");
    int top_y = Q1_Sbar_Px(8.0f, scale);
    int line_step = max(1, Q1_Sbar_Px(10.0f, scale));

    if ((show_fps && show_fps->integer) || (show_ft && show_ft->integer)) {
        float ft_ms = q1_cl.last_frametime_ms > 0.01f ? q1_cl.last_frametime_ms : 16.6f;
        int fps = Q_rint(1000.0f / ft_ms);
        char fbuf[48];
        if ((show_fps && show_fps->integer) && (show_ft && show_ft->integer))
            Q_snprintf(fbuf, sizeof(fbuf), "%4d FPS %.1fms", fps, ft_ms);
        else if (show_fps && show_fps->integer)
            Q_snprintf(fbuf, sizeof(fbuf), "%4d FPS", fps);
        else
            Q_snprintf(fbuf, sizeof(fbuf), "%.2f ms", ft_ms);
        int x = right_edge - Q1_Sbar_Px((float)((int)strlen(fbuf) * 8 + 8), scale);
        Q1_DrawScaledString(x, top_y, 0, 0, scale, fbuf, true);
        top_y += line_step;
    }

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
        int x = right_edge - Q1_Sbar_Px((float)((int)strlen(tbuf) * 8 + 8), scale);
        Q1_DrawScaledString(x, top_y, 0, 0, scale, tbuf, false);
        top_y += line_step;
    }

    if (show_speed && show_speed->integer) {
        float hspeed = sqrtf(q1_cl.velocity[0] * q1_cl.velocity[0] +
                             q1_cl.velocity[1] * q1_cl.velocity[1]);
        char sbuf[32];
        Q_snprintf(sbuf, sizeof(sbuf), "%4.0f ups", hspeed);
        int x = right_edge - Q1_Sbar_Px((float)((int)strlen(sbuf) * 8 + 8), scale);
        Q1_DrawScaledString(x, top_y, 0, 0, scale, sbuf, true);
        top_y += line_step;
    }

    /* Persistent kills/secrets/time HUD overlay (scr_showstats / scr_showkills; #98) */
    if ((show_stats && show_stats->integer) || (show_kills && show_kills->integer)) {
        double t = q1_cl.time > 0.0 ? q1_cl.time : 0.0;
        int mins = (int)(t / 60.0);
        int secs = (int)t - mins * 60;
        char stbuf[64];
        if (show_stats && show_stats->integer) {
            Q_snprintf(stbuf, sizeof(stbuf), "K:%d/%d S:%d/%d %d:%02d",
                       q1_cl.stats[Q1_STAT_MONSTERS], q1_cl.stats[Q1_STAT_TOTALMONSTERS],
                       q1_cl.stats[Q1_STAT_SECRETS], q1_cl.stats[Q1_STAT_TOTALSECRETS],
                       mins, secs);
        } else {
            Q_snprintf(stbuf, sizeof(stbuf), "K:%d/%d S:%d/%d",
                       q1_cl.stats[Q1_STAT_MONSTERS], q1_cl.stats[Q1_STAT_TOTALMONSTERS],
                       q1_cl.stats[Q1_STAT_SECRETS], q1_cl.stats[Q1_STAT_TOTALSECRETS]);
        }
        int x = right_edge - Q1_Sbar_Px((float)((int)strlen(stbuf) * 8 + 8), scale);
        Q1_DrawScaledString(x, top_y, 0, 0, scale, stbuf, false);
        top_y += line_step;
    }

    /* Mapper performance readout (r_speeds; #98) */
    if (r_speeds_cv && r_speeds_cv->integer) {
        char rbuf[96];
        Q_snprintf(rbuf, sizeof(rbuf), "%4.1fms %4d wpoly %4d epoly %2d dl",
                   q1_cl.last_frametime_ms, q1_cl.last_wpoly,
                   q1_cl.last_epoly, q1_cl.last_dlights);
        int x = hr.x + Q1_Sbar_Px(8.0f, scale);
        int y = Q1_Sbar_Px(8.0f, scale);
        Q1_DrawScaledString(x, y, 0, 0, scale, rbuf, false);
    }

    /* Optional level-entry map title banner (scr_showmapname; #98) */
    if (show_mapname && show_mapname->integer &&
        q1_cl.mapname_banner_time > 0.0 && q1_cl.levelname[0]) {
        int banner_y = Q1_Sbar_Px(24.0f, scale);
        Q1_Sbar_DrawCenteredWrappedLine(banner_y, scale,
                                        q1_cl.levelname, (int)strlen(q1_cl.levelname));
    }

    cvar_t *demobar = q1_sbar_cvar(&q1_sbar_cvars.demobar, "scr_demobar");
    if (q1_cls.demoplayback && !(demobar && demobar->integer) &&
        (q1_cls.demo_paused || fabsf((float)q1_cls.demo_speed - 1.0f) > 0.01f)) {
        char dbuf[32];
        if (q1_cls.demo_paused) {
            Q_strlcpy(dbuf, "DEMO PAUSED", sizeof(dbuf));
        } else {
            Q_snprintf(dbuf, sizeof(dbuf), "DEMO %.2fx", q1_cls.demo_speed);
        }
        int x = right_edge - Q1_Sbar_Px((float)((int)strlen(dbuf) * 8 + 8), scale);
        Q1_DrawScaledString(x, top_y, 0, 0, scale, dbuf, true);
    }
}

static void Q1_Sbar_DrawModernWidescreen(float scale)
{
    cvar_t *hud_aspect = q1_sbar_cvar(&q1_sbar_cvars.hud_aspect, "scr_hud_aspect");
    aspect_crop_rect_t hr = Aspect_CalcHudViewportRect(
        r_config.width, r_config.height, hud_aspect ? hud_aspect->string : "auto");
    int pad = Q1_Sbar_Px(12.0f, scale);
    int lx = hr.x + pad;
    int y = r_config.height - Q1_Sbar_Px(28.0f, scale);

    /* Bottom-left: Health + Armor (left-aligned digits immediately beside icons; #98) */
    R_DrawFill32(lx - Q1_Sbar_Px(4.0f, scale), y - Q1_Sbar_Px(4.0f, scale),
                 max(1, Q1_Sbar_Px(196.0f, scale)), max(1, Q1_Sbar_Px(30.0f, scale)),
                 COLOR_RGBA(0, 0, 0, 128));
    Q1_DrawFace(lx - Q1_Sbar_Px(112.0f, scale), y, scale);
    Q1_DrawNumLeft(lx, y, 26, 0, scale, q1_cl.stats[Q1_STAT_HEALTH],
                   q1_cl.stats[Q1_STAT_HEALTH] <= 25);

    if (q1_cl.items & Q1_IT_INVULNERABILITY) {
        Q1_DrawScaledPic(lx, y, 102, 0, scale, sb_face_invuln);
        Q1_DrawNumLeft(lx, y, 128, 0, scale, 666, 1);
    } else if (q1_cl.stats[Q1_STAT_ARMOR] > 0) {
        if (q1_cl.items & Q1_IT_ARMOR3)      Q1_DrawScaledPic(lx, y, 102, 0, scale, sb_armor[2]);
        else if (q1_cl.items & Q1_IT_ARMOR2) Q1_DrawScaledPic(lx, y, 102, 0, scale, sb_armor[1]);
        else if (q1_cl.items & Q1_IT_ARMOR1) Q1_DrawScaledPic(lx, y, 102, 0, scale, sb_armor[0]);
        Q1_DrawNumLeft(lx, y, 128, 0, scale, q1_cl.stats[Q1_STAT_ARMOR],
                       q1_cl.stats[Q1_STAT_ARMOR] <= 25);
    }

    /* Bottom-right: Ammo + Keys/Powerups */
    int rx = hr.x + hr.width - pad - Q1_Sbar_Px(104.0f, scale);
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
    if (Com_GameIsHexen2Family()) {
        H2_Sbar_Draw();
        return;
    }
    float scale = Q1_Sbar_Scale();

    cvar_t *vs = q1_sbar_cvar(&q1_sbar_cvars.viewsize, "viewsize");
    int viewsize = vs ? vs->integer : 100;
    if (viewsize >= 120) return;

    cvar_t *style = q1_sbar_cvar(&q1_sbar_cvars.sbarstyle, "scr_sbarstyle");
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

static void Q1_Sbar_DrawCenteredWrappedLine(int y, float scale, const char *s, int len)
{
    if (!s || len <= 0) return;
    int row_h = max(1, Q1_Sbar_Px(8.0f, scale));
    if (Q1_Sbar_UseKFont(false)) {
        int kscale = max(1, (int)floorf((float)row_h / (float)max(1, (int)q1_kfont.line_height) + 0.5f));
        int line_w = Q1_Sbar_MeasureKFontLen(s, len, kscale);
        int x = (r_config.width - line_w) / 2;
        int py = y + (row_h - (int)q1_kfont.line_height * kscale) / 2;
        for (int i = 0; i < len; i++) {
            unsigned char c = (unsigned char)s[i];
            if (c == ' ') {
                x += 5 * kscale;
            } else {
                x += R_DrawKFontChar(x, py, kscale, 0, c, COLOR_WHITE, &q1_kfont);
            }
        }
        return;
    }

    qhandle_t font = Q1_GetConcharsFont();
    if (!font) return;
    int x = (r_config.width - Q1_Sbar_Px((float)(len * 8), scale)) / 2;
    for (int i = 0; i < len; i++) {
        int cx0 = x + Q1_Sbar_Px((float)(i * 8), scale);
        int cx1 = x + Q1_Sbar_Px((float)((i + 1) * 8), scale);
        R_DrawStretchChar(cx0, y, max(1, cx1 - cx0), row_h, 0,
                          (unsigned char)s[i], COLOR_WHITE, font);
    }
}

void Q1_Sbar_DrawCenterPrint(void)
{
    if (q1_cl.centertime_off <= 0.0 || !q1_cl.centerstring[0]) return;
    if (!Q1_GetConcharsFont() && !Q1_Sbar_UseKFont(false)) return;

    float scale = Q1_Sbar_Scale();
    char expanded[Q1_CENTERSTRING_SIZE];
    Q1_Loc_Expand(q1_cl.centerstring, expanded, sizeof(expanded));

    int max_cols = Q_clip((int)((float)r_config.width / max(scale * 8.0f, 1.0f)) - 2, 20, 40);
    q1_wrapped_line_t lines[96];
    int line_count = Q1_WrapTextLines(expanded, max_cols, lines, (int)q_countof(lines));
    if (line_count <= 0) return;

    int row_h = max(1, Q1_Sbar_Px(8.0f, scale));
    int total_h = line_count * row_h;
    int margin = max(4, Q1_Sbar_Px(8.0f, scale));
    int y = (line_count <= 4)
                ? (int)(r_config.height * 0.35f)
                : (r_config.height - total_h) / 2;
    if (y + total_h > r_config.height - margin) {
        y = r_config.height - margin - total_h;
    }
    if (y < margin) {
        y = margin;
    }

    for (int i = 0; i < line_count; i++) {
        if (y + row_h > r_config.height) break;
        Q1_Sbar_DrawCenteredWrappedLine(y, scale, lines[i].start, lines[i].len);
        y += row_h;
    }
}

static void Q1_Sbar_DrawIntermissionPair(int base_x, int base_y, int y, float scale,
                                         int cur_val, int tot_val)
{
    int cur_d = max(3, Q1_CountDecimalChars(cur_val));
    int tot_d = max(3, Q1_CountDecimalChars(tot_val));
    if (cur_d == 3 && tot_d == 3) {
        Q1_DrawNum(base_x, base_y, 160, y, scale, cur_val, 3, 0);
        Q1_DrawScaledPic(base_x, base_y, 232, y, scale, sb_slash);
        Q1_DrawNum(base_x, base_y, 240, y, scale, tot_val, 3, 0);
        return;
    }

    /* Dynamically shift left/right when counts reach 4+ digits so all digits stay visible */
    int num_x = 160 - (cur_d - 3) * 12;
    int slash_x = num_x + cur_d * 24;
    int tot_x = slash_x + 16;
    int right_edge = tot_x + tot_d * 24;
    if (right_edge > 320) {
        int shift = right_edge - 320;
        num_x -= shift;
        slash_x -= shift;
        tot_x -= shift;
    }
    Q1_DrawNum(base_x, base_y, num_x, y, scale, cur_val, cur_d, 0);
    Q1_DrawScaledPic(base_x, base_y, slash_x, y, scale, sb_slash);
    Q1_DrawNum(base_x, base_y, tot_x, y, scale, tot_val, tot_d, 0);
}

void Q1_Sbar_DrawIntermission(void)
{
    float scale = Q1_Sbar_Scale();
    int base_x = (r_config.width - Q1_Sbar_Px(320.0f, scale)) / 2;
    int base_y = (r_config.height - Q1_Sbar_Px(200.0f, scale)) / 2;

    cvar_t *inter_title = q1_sbar_cvar(&q1_sbar_cvars.intermission_mapname, "scr_intermission_mapname");
    if (inter_title && inter_title->integer && q1_cl.levelname[0]) {
        Q1_Sbar_DrawCenteredWrappedLine(base_y + Q1_Sbar_Px(8.0f, scale), scale,
                                        q1_cl.levelname, (int)strlen(q1_cl.levelname));
    }

    Q1_DrawScaledPic(base_x, base_y, 64, 24, scale, pic_complete);
    Q1_DrawScaledPic(base_x, base_y, 0, 56, scale, pic_inter);

    int dig = (int)(q1_cl.completed_time / 60.0);
    int min_d = max(3, Q1_CountDecimalChars(dig));
    int min_x = 160 - (min_d - 3) * 24;
    Q1_DrawNum(base_x, base_y, min_x, 64, scale, dig, min_d, 0);
    int num = (int)q1_cl.completed_time - dig * 60;
    Q1_DrawScaledPic(base_x, base_y, 234, 64, scale, sb_colon);
    Q1_DrawScaledPic(base_x, base_y, 246, 64, scale, sb_nums[0][Q_clip(num / 10, 0, 9)]);
    Q1_DrawScaledPic(base_x, base_y, 266, 64, scale, sb_nums[0][Q_clip(num % 10, 0, 9)]);

    Q1_Sbar_DrawIntermissionPair(base_x, base_y, 104, scale,
                                 q1_cl.stats[Q1_STAT_SECRETS], q1_cl.stats[Q1_STAT_TOTALSECRETS]);
    Q1_Sbar_DrawIntermissionPair(base_x, base_y, 144, scale,
                                 q1_cl.stats[Q1_STAT_MONSTERS], q1_cl.stats[Q1_STAT_TOTALMONSTERS]);
}

void Q1_Sbar_DrawFinale(void)
{
    float scale = Q1_Sbar_Scale();
    int base_x = (r_config.width - Q1_Sbar_Px(320.0f, scale)) / 2;
    int base_y = (r_config.height - Q1_Sbar_Px(200.0f, scale)) / 2;

    int header_bottom = base_y + Q1_Sbar_Px(16.0f, scale);
    if (pic_finale) {
        int w = 0, h = 0;
        R_GetPicSize(&w, &h, pic_finale);
        Q1_DrawScaledPic(base_x, base_y, (320 - w) / 2, 16, scale, pic_finale);
        header_bottom = base_y + Q1_Sbar_Px((float)(16 + h), scale);
    }

    /* Typewriter reveal of word-wrapped finale text, fitting tall finales cleanly */
    if (!Q1_GetConcharsFont() && !Q1_Sbar_UseKFont(false)) return;
    int remaining = (int)((q1_cl.time - q1_cl.completed_time) * 20.0);
    if (remaining < 0) remaining = 0;

    char expanded[Q1_CENTERSTRING_SIZE];
    Q1_Loc_Expand(q1_cl.centerstring, expanded, sizeof(expanded));

    int max_cols = Q_clip((int)((float)r_config.width / max(scale * 8.0f, 1.0f)) - 2, 24, 40);
    q1_wrapped_line_t lines[128];
    int line_count = Q1_WrapTextLines(expanded, max_cols, lines, (int)q_countof(lines));
    if (line_count <= 0) return;

    int y = 0;
    float text_scale = scale;
    Q1_CalcFinaleVerticalLayout(r_config.height, base_y, scale, line_count,
                                header_bottom, &y, &text_scale);
    int row_h = max(1, Q1_Sbar_Px(8.0f, text_scale));

    for (int i = 0; i < line_count && remaining > 0; i++) {
        int draw_len = min(lines[i].len, remaining);
        if (draw_len > 0) {
            Q1_Sbar_DrawCenteredWrappedLine(y, text_scale, lines[i].start, draw_len);
            remaining -= draw_len;
        }
        y += row_h;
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
    if (!q1_sbar_cvars.showloading)
        q1_sbar_cvars.showloading = Cvar_FindVar("scr_showloading");
    if (q1_sbar_cvars.showloading && !q1_sbar_cvars.showloading->integer) return;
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
