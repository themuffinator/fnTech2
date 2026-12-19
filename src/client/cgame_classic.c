/*
Copyright (C) 1997-2001 Id Software, Inc.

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
#include "kingpin_client.h"
#include "client/client.h"
#include "client/heretic2_client.h"

#include "common/aspect.h"
#include "common/cvar.h"
#include "common/game_profile.h"
#include "anachronox/anox_game.h"
#include "sof/sof_hud.h"
#include "common/game3_convert.h"
#include "common/game3_pmove.h"
#include "common/utils.h"
#include "shared/kmq2_game.h"
#include "shared/sin_game.h"

#if HAVE_MALLOC_H
#include <malloc.h>
#endif

/* Some definitions copied from client.h
 * This file is deliberately not included to make sure only functions from
 * the cgame_import struct are used */
#define CONCHAR_WIDTH  8
#define CONCHAR_HEIGHT 8

#define UI_LEFT             BIT(0)
#define UI_RIGHT            BIT(1)
#define UI_CENTER           (UI_LEFT | UI_RIGHT)
#define UI_DROPSHADOW       BIT(4)
#define UI_XORCOLOR         BIT(7)

float SCR_FadeAlpha(unsigned startTime, unsigned visTime, unsigned fadeTime);
bool SCR_ParseColor(const char *s, color_t *color);

// ==========================================================================

static cgame_import_t cgi;
static cgame_q2pro_extended_support_ext_t cgix;
static const cs_remap_t *csr;
static int max_stats;

static cvar_t   *scr_centertime;
static cvar_t   *scr_draw2d;
static cvar_t   *cl_hudstyle;
static cvar_t   *cl_hud_squeezedigits;

static cvar_t   *ch_scale;
static cvar_t   *ch_x;
static cvar_t   *ch_y;

static char     scr_centerstring[MAX_STRING_CHARS];
static unsigned scr_centertime_start;   // for slow victory printing
static int      scr_center_lines;

static color_t  ui_color;

static void CGC_Init(void)
{
    /* We don't consider rerelease servers here and assume the appropriate
     * cgame is used in that case */
    csr = Com_GameIsKingpin() ? &cs_remap_kingpin
          : (cgix.IsExtendedServer() ? &cs_remap_q2pro_new : &cs_remap_old);
    max_stats = cgix.GetMaxStats();

    scr_centertime = cgi.cvar("scr_centertime", "2.5", 0);
    scr_draw2d = cgi.cvar("scr_draw2d", "2", 0);
    cl_hudstyle = cgi.cvar("cl_hudstyle", (Com_GameIsPaintball2() || Com_GameIsSiN()) ? "1" : "0", CVAR_ARCHIVE);
    cl_hud_squeezedigits = cgi.cvar("cl_hud_squeezedigits", "1", CVAR_ARCHIVE);

    ch_scale = cgi.cvar("ch_scale", "1", 0);
    ch_x = cgi.cvar("ch_x", "0", 0);
    ch_y = cgi.cvar("ch_y", "0", 0);

    ui_color = COLOR_WHITE;
}

static void CGC_Shutdown(void)
{
    scr_draw2d = NULL;
    cl_hudstyle = NULL;
    cl_hud_squeezedigits = NULL;
    ch_scale = NULL;
    ch_x = NULL;
    ch_y = NULL;
}

static bool CG_IsClassicHudIconName(const char *pic)
{
    if (!pic || !pic[0])
        return false;
    const char *base = pic;
    for (const char *p = pic; *p; ++p) {
        if (*p == '/' || *p == '\\')
            base = p + 1;
    }
    if (!Q_strncasecmp(base, "i_", 2) || !Q_strncasecmp(base, "p_", 2) ||
        !Q_strncasecmp(base, "w_", 2) || !Q_strncasecmp(base, "a_", 2) ||
        !Q_strncasecmp(base, "k_", 2) || !Q_strncasecmp(base, "s_", 2) ||
        !Q_strncasecmp(base, "num_", 4) || !Q_strncasecmp(base, "anum_", 5)) {
        return true;
    }
    return false;
}

static void DrawPic(int x, int y, const char* pic)
{
    int w = 0, h = 0;
    cgi.Draw_GetPicSize(&w, &h, pic);
    if (!w || !h)
        return;
    if (CG_IsClassicHudIconName(pic)) {
        int scaled_w = w, scaled_h = h;
        if (Aspect_CalcHdHudIconSize(w, h, 24, &scaled_w, &scaled_h)) {
            w = scaled_w;
            h = scaled_h;
        }
    }
    cgi.SCR_DrawPic(x, y, w, h, pic);
}

static void CG_DrawString(int x, int y, int flags, size_t maxlen, const char *s, color_t color)
{
    const bool pb2_codes = Com_GameIsPaintball2();
    color_t cur = color;
    size_t i = 0;
    while (i < maxlen && s[i]) {
        if (pb2_codes) {
            byte uc = (byte)s[i];
            if (uc == 136u && (i + 1) < maxlen && s[i + 1]) {
                uint8_t rgb[3];
                if (!(flags & UI_IGNORECOLOR) && SCR_PB2_ColorLookup((byte)s[i + 1], rgb)) {
                    cur = COLOR_RGBA(rgb[0], rgb[1], rgb[2], color.a);
                }
                i += 2;
                continue;
            }
            if (uc == 133u) {
                cur = color;
                i++;
                continue;
            }
            if (uc == 134u || uc == 135u) {
                i++;
                continue;
            }
        }
        if (s[i] == '^' && (i + 1) < maxlen && s[i + 1]) {
            char next = s[i + 1];
            uint8_t rgb[3];
            if (next == '^') {
                cgix.DrawCharEx(x, y, flags, '^', cur);
                x += CONCHAR_WIDTH;
                i += 2;
                continue;
            }
            if (Aspect_ColorCodePalette(next, rgb)) {
                cur = COLOR_RGBA(rgb[0], rgb[1], rgb[2], color.a);
                i += 2;
                continue;
            }
        }
        byte c = (byte)s[i++];
        cgix.DrawCharEx(x, y, flags, c, cur);
        x += CONCHAR_WIDTH;
    }
}

/*
==============
DrawStringEx
==============
*/
static void CG_DrawStringEx(int x, int y, int flags, size_t maxlen, const char *s, color_t color)
{
    size_t len = Aspect_VisibleStringLengthEx(s, maxlen, Com_GameIsPaintball2());

    if ((flags & UI_CENTER) == UI_CENTER) {
        x -= (int)(len * CONCHAR_WIDTH / 2);
    } else if (flags & UI_RIGHT) {
        x -= (int)(len * CONCHAR_WIDTH);
    }

    CG_DrawString(x, y, flags, maxlen, s, color);
}

/*
==============
DrawStringMulti
==============
*/
static void CG_DrawStringMulti(int x, int y, int flags, size_t maxlen, const char *s, color_t color)
{
    size_t  len;

    while (*s && maxlen) {
        const char *p = strchr(s, '\n');
        if (!p) {
            CG_DrawStringEx(x, y, flags, maxlen, s, color);
            break;
        }

        len = p - s;
        if (len > maxlen) {
            len = maxlen;
        }
        CG_DrawStringEx(x, y, flags, len, s, color);
        maxlen -= len;
        if (maxlen)
            maxlen--;

        y += CONCHAR_HEIGHT;
        s = p + 1;
    }
}

#define HUD_DrawString(x, y, string) \
    CG_DrawStringMulti(x, y, 0, MAX_STRING_CHARS, string, ui_color)

#define HUD_DrawAltString(x, y, string) \
    CG_DrawStringMulti(x, y, UI_XORCOLOR, MAX_STRING_CHARS, string, ui_color)

#define HUD_DrawCenterString(x, y, string) \
    CG_DrawStringMulti(x, y, UI_CENTER, MAX_STRING_CHARS, string, ui_color)

#define HUD_DrawAltCenterString(x, y, string) \
    CG_DrawStringMulti(x, y, UI_CENTER | UI_XORCOLOR, MAX_STRING_CHARS, string, ui_color)

#define HUD_DrawRightString(x, y, string) \
    CG_DrawStringMulti(x, y, UI_RIGHT, MAX_STRING_CHARS, string, ui_color)

#define HUD_DrawAltRightString(x, y, string) \
    CG_DrawStringMulti(x, y, UI_RIGHT | UI_XORCOLOR, MAX_STRING_CHARS, string, ui_color)

static const char field_pic[] = "field_3";
static const char inven_pic[] = "inventory";

#define DIGIT_WIDTH 16
#define STAT_PICS       11
#define STAT_MINUS      (STAT_PICS - 1)  // num frame for '-' stats digit

static const char *const sb_nums[2][STAT_PICS] = {
    {
        "num_0", "num_1", "num_2", "num_3", "num_4", "num_5",
        "num_6", "num_7", "num_8", "num_9", "num_minus"
    },
    {
        "anum_0", "anum_1", "anum_2", "anum_3", "anum_4", "anum_5",
        "anum_6", "anum_7", "anum_8", "anum_9", "anum_minus"
    }
};

static void HUD_DrawNumber(int x, int y, int color, int width, int value)
{
    char    num[16], *ptr;
    int     raw_len, draw_count, draw_w, step_x, offset_x;
    int     frame;

    if (width < 1)
        return;

    // draw number string
    if (width > 5)
        width = 5;

    color &= 1;
    if (Com_GameIsPaintball2() || Com_GameIsSiN())
        color = 1; // Paintball 2 and SiN ship anum_0..9 / anum_minus only

    raw_len = Q_scnprintf(num, sizeof(num), "%i", value);
    bool squeeze = (!cl_hud_squeezedigits || cl_hud_squeezedigits->integer != 0);
    Aspect_CalcHudDigitLayout(raw_len, width, DIGIT_WIDTH, squeeze,
                              &draw_count, &draw_w, &step_x, &offset_x);
    x += 2 + offset_x;

    ptr = num;
    while (*ptr && draw_count > 0) {
        if (*ptr == '-')
            frame = STAT_MINUS;
        else
            frame = *ptr - '0';

        const char *pic = sb_nums[color][frame];
        int pw = 0, ph = 0;
        cgi.Draw_GetPicSize(&pw, &ph, pic);
        if (pw > 0 && ph > 0) {
            int sw = pw, sh = ph;
            if (Aspect_CalcHdHudIconSize(pw, ph, 24, &sw, &sh)) {
                pw = sw;
                ph = sh;
            }
            if (draw_w < DIGIT_WIDTH) {
                cgi.SCR_DrawPic(x, y, draw_w, ph > 0 ? ph : 24, pic);
            } else {
                cgi.SCR_DrawPic(x, y, pw, ph, pic);
            }
        }
        x += step_x;
        ptr++;
        draw_count--;
    }
}

static int KMQ2_ReadStatValue(const player_state_t *ps, int raw_idx, int limit, const char *func)
{
    if (Com_GameIsKMQ2()) {
        if (Com_GameIsKMQ2Standard() &&
            raw_idx >= KMQ2_STAT_TIMER_RANGE &&
            raw_idx < KMQ2_STAT_TIMER_RANGE + KMQ2_MAPPED_STAT_COUNT) {
            return ps->stats[KMQ2_MAPPED_STAT_BASE + (raw_idx - KMQ2_STAT_TIMER_RANGE)];
        }
        if (raw_idx < 0 || raw_idx >= MAX_STATS)
            return 0;
        return ps->stats[raw_idx];
    }

    if (raw_idx < 0 || raw_idx >= limit) {
        cgi.Com_Error(va("%s: invalid stat index", func));
    }
    return ps->stats[raw_idx];
}

static int KMQ2_RemapStatConfigstring(int kmq2_index)
{
    if (!csr || kmq2_index < 0)
        return -1;
    if (kmq2_index < KMQ2_CS_AIRACCEL)
        return kmq2_index;
    if (kmq2_index == KMQ2_CS_AIRACCEL)
        return csr->airaccel;
    if (kmq2_index == KMQ2_CS_MAXCLIENTS)
        return csr->maxclients;
    if (kmq2_index == KMQ2_CS_MAPCHECKSUM)
        return csr->mapchecksum;
    if (kmq2_index >= KMQ2_CS_MODELS && kmq2_index < KMQ2_CS_MODELS + KMQ2_MAX_MODELS) {
        int off = kmq2_index - KMQ2_CS_MODELS;
        return (off < csr->max_models) ? (csr->models + off) : -1;
    }
    if (kmq2_index >= KMQ2_CS_SOUNDS && kmq2_index < KMQ2_CS_SOUNDS + KMQ2_MAX_SOUNDS) {
        int off = kmq2_index - KMQ2_CS_SOUNDS;
        return (off < csr->max_sounds) ? (csr->sounds + off) : -1;
    }
    if (kmq2_index >= KMQ2_CS_IMAGES && kmq2_index < KMQ2_CS_IMAGES + KMQ2_MAX_IMAGES) {
        int off = kmq2_index - KMQ2_CS_IMAGES;
        return (off < csr->max_images) ? (csr->images + off) : -1;
    }
    if (kmq2_index >= KMQ2_CS_LIGHTS && kmq2_index < KMQ2_CS_LIGHTS + KMQ2_MAX_LIGHTSTYLES)
        return csr->lights + (kmq2_index - KMQ2_CS_LIGHTS);
    if (kmq2_index >= KMQ2_CS_ITEMS && kmq2_index < KMQ2_CS_ITEMS + KMQ2_MAX_ITEMS)
        return csr->items + (kmq2_index - KMQ2_CS_ITEMS);
    if (kmq2_index >= KMQ2_CS_PLAYERSKINS && kmq2_index < KMQ2_CS_PLAYERSKINS + KMQ2_MAX_CLIENTS)
        return csr->playerskins + (kmq2_index - KMQ2_CS_PLAYERSKINS);
    if (kmq2_index >= KMQ2_CS_GENERAL && kmq2_index < KMQ2_CS_GENERAL + KMQ2_MAX_GENERAL)
        return csr->general + (kmq2_index - KMQ2_CS_GENERAL);
    return -1;
}

static bool is_kmq2_cmp_if_token(const char *token)
{
    return !strcmp(token, "ifeq") || !strcmp(token, "ifneq") ||
           !strcmp(token, "ifgt") || !strcmp(token, "ifge") ||
           !strcmp(token, "iflt") || !strcmp(token, "ifle") ||
           !strcmp(token, "ifbit") || !strcmp(token, "ifnbit");
}

static void SCR_SkipToEndif(const char **s)
{
    int i, skip = 1;
    char *token;

    while (*s) {
        token = COM_Parse(s);
        if (!strcmp(token, "xl") || !strcmp(token, "xr") || !strcmp(token, "xv") ||
            !strcmp(token, "yt") || !strcmp(token, "yb") || !strcmp(token, "yv") ||
            !strcmp(token, "pic") || !strcmp(token, "picn") || !strcmp(token, "color") ||
            strstr(token, "string")) {
            COM_SkipToken(s);
            continue;
        }

        if (!strcmp(token, "client")) {
            for (i = 0; i < 6; i++)
                COM_SkipToken(s);
            continue;
        }

        if (!strcmp(token, "ctf")) {
            for (i = 0; i < 5; i++)
                COM_SkipToken(s);
            continue;
        }

        if (!strcmp(token, "num") || !strcmp(token, "health_bars")) {
            COM_SkipToken(s);
            COM_SkipToken(s);
            continue;
        }

        if (!strcmp(token, "hnum")) continue;
        if (!strcmp(token, "anum")) continue;
        if (!strcmp(token, "rnum")) continue;

        if (!strcmp(token, "if")) {
            COM_SkipToken(s);
            skip++;
            continue;
        }

        if (is_kmq2_cmp_if_token(token)) {
            COM_SkipToken(s);
            COM_SkipToken(s);
            skip++;
            continue;
        }

        if (!strcmp(token, "endif")) {
            if (--skip > 0)
                continue;
            return;
        }
    }
}

static inline int flash_frame(void)
{
    /* Original logic:
     * ((cl.frame.number / CL_FRAMEDIV) >> 2) & 1
     * Which in vanilla works out to a flash lasting 4 frames, or 400 ms */
    return (cgi.CL_ClientTime() / 400) & 1;
}

static void layout_pic(vrect_t hud_vrect, const char **s, const player_state_t *ps, int x, int y)
{
    // draw a pic from a stat number
    char* token = COM_Parse(s);
    int value = KMQ2_ReadStatValue(ps, atoi(token), max_stats, __func__);
    if (value < 0 || value >= csr->max_images) {
        if (Com_GameIsKMQ2())
            return;
        cgi.Com_Error(va("%s: invalid pic index", __func__));
    }
    const char* pic = cgi.get_configstring(csr->images + value);
    if (pic[0]) {
        // hack for action mod scope scaling
        if (x == hud_vrect.x + hud_vrect.width / 2 - 160 &&
            y == hud_vrect.y + hud_vrect.height / 2 - 120 &&
            Com_WildCmp("scope?x", pic))
        {
            int w = 320 * ch_scale->value;
            int h = 240 * ch_scale->value;
            cgi.SCR_DrawPic(hud_vrect.x + (hud_vrect.width - w) / 2 + ch_x->integer,
                            hud_vrect.y + (hud_vrect.height - h) / 2 + ch_y->integer,
                            w, h, pic);
        } else {
            DrawPic(x, y, pic);
        }
    }
}

static void layout_client(vrect_t hud_vrect, const char **s, const player_state_t *ps, int x, int y)
{
    // draw a deathmatch client block
    char    buffer[MAX_QPATH];
    int     score, ping, time;

    char* token = COM_Parse(s);
    x = hud_vrect.x + hud_vrect.width / 2 - 160 + atoi(token);
    token = COM_Parse(s);
    y = hud_vrect.y + hud_vrect.height / 2 - 120 + atoi(token);

    token = COM_Parse(s);
    int value = atoi(token);
    if (value < 0 || value >= MAX_CLIENTS) {
        cgi.Com_Error(va("%s: invalid client index", __func__));
    }

    token = COM_Parse(s);
    score = atoi(token);

    token = COM_Parse(s);
    ping = atoi(token);

    token = COM_Parse(s);
    time = atoi(token);

    HUD_DrawAltString(x + 32, y, cgi.CL_GetClientName(value));
    HUD_DrawString(x + 32, y + CONCHAR_HEIGHT, "Score: ");
    Q_snprintf(buffer, sizeof(buffer), "%i", score);
    HUD_DrawAltString(x + 32 + 7 * CONCHAR_WIDTH, y + CONCHAR_HEIGHT, buffer);
    Q_snprintf(buffer, sizeof(buffer), "Ping:  %i", ping);
    HUD_DrawString(x + 32, y + 2 * CONCHAR_HEIGHT, buffer);
    Q_snprintf(buffer, sizeof(buffer), "Time:  %i", time);
    HUD_DrawString(x + 32, y + 3 * CONCHAR_HEIGHT, buffer);

    DrawPic(x, y, cgi.CL_GetClientPic(value));
}

static void layout_ctf(vrect_t hud_vrect, const char **s, int32_t playernum, const player_state_t *ps, int x, int y)
{
    // draw a ctf client block
    char    buffer[MAX_QPATH];
    int     score, ping;

    char* token = COM_Parse(s);
    x = hud_vrect.x + hud_vrect.width / 2 - 160 + atoi(token);
    token = COM_Parse(s);
    y = hud_vrect.y + hud_vrect.height / 2 - 120 + atoi(token);

    token = COM_Parse(s);
    int value = atoi(token);
    if (value < 0 || value >= MAX_CLIENTS) {
        cgi.Com_Error(va("%s: invalid client index", __func__));
    }

    token = COM_Parse(s);
    score = atoi(token);

    token = COM_Parse(s);
    ping = atoi(token);
    if (ping > 999)
        ping = 999;

    Q_snprintf(buffer, sizeof(buffer), "%3d %3d %-12.12s",
                score, ping, cgi.CL_GetClientName(value));
    if (value == playernum) {
        HUD_DrawAltString(x, y, buffer);
    } else {
        HUD_DrawString(x, y, buffer);
    }
}

static void layout_num(vrect_t hud_vrect, const char **s, const player_state_t *ps, int x, int y)
{
    // draw a number
    char* token = COM_Parse(s);
    int width = atoi(token);
    token = COM_Parse(s);
    int value = KMQ2_ReadStatValue(ps, atoi(token), MAX_STATS, __func__);
    HUD_DrawNumber(x, y, 0, width, value);
}

static void layout_hnum(vrect_t hud_vrect, const char **s, const player_state_t *ps, int x, int y)
{
    // health number
    int     color;

    int width = 3;
    int value = ps->stats[STAT_HEALTH];
    if (value > 25)
        color = 0;  // green
    else if (value > 0)
        color = flash_frame();     // flash
    else
        color = 1;

    if (ps->stats[STAT_FLASHES] & 1)
        DrawPic(x, y, field_pic);

    HUD_DrawNumber(x, y, color, width, value);
}

static void layout_anum(vrect_t hud_vrect, const char **s, const player_state_t *ps, int x, int y)
{
    // ammo number
    int     color;

    int width = 3;
    int value = ps->stats[STAT_AMMO];
    if (value > 5)
        color = 0;  // green
    else if (value >= 0)
        color = flash_frame();     // flash
    else
        return;   // negative number = don't show

    if (ps->stats[STAT_FLASHES] & 4)
        DrawPic(x, y, field_pic);

    HUD_DrawNumber(x, y, color, width, value);
}

static void layout_rnum(vrect_t hud_vrect, const char **s, const player_state_t *ps, int x, int y)
{
    // armor number
    int     color;

    int width = 3;
    int value = ps->stats[STAT_ARMOR];
    if (value < 1)
        return;

    color = 0;  // green

    if (ps->stats[STAT_FLASHES] & 2)
        DrawPic(x, y, field_pic);

    HUD_DrawNumber(x, y, color, width, value);
}

static void layout_stat(const char* token, vrect_t hud_vrect, const char **s, const player_state_t *ps, int x, int y)
{
    bool localize = !strncmp(token, "loc_", 4);
    const char *cmd = token + 5 + (localize ? 4 : 0);
    token = COM_Parse(s);
    int index = KMQ2_ReadStatValue(ps, atoi(token), MAX_STATS, __func__);
    if (Com_GameIsKMQ2()) {
        int mapped = KMQ2_RemapStatConfigstring(index);
        if (mapped < 0 || mapped >= csr->end)
            return;
        index = mapped;
    } else if (index < 0 || index >= csr->end) {
        cgi.Com_Error(va("%s: invalid string index", __func__));
    }
    const char* str = cgi.get_configstring(index);
    if (localize)
        str = cgi.Localize(str, NULL, 0);
    if (!strcmp(cmd, "string"))
        HUD_DrawString(x, y, str);
    else if (!strcmp(cmd, "string2"))
        HUD_DrawAltString(x, y, str);
    else if (!strcmp(cmd, "cstring"))
        HUD_DrawCenterString(x + 320 / 2, y, str);
    else if (!strcmp(cmd, "cstring2"))
        HUD_DrawAltCenterString(x + 320 / 2, y, str);
    else if (!strcmp(cmd, "rstring"))
        HUD_DrawRightString(x, y, str);
    else if (!strcmp(cmd, "rstring2"))
        HUD_DrawAltRightString(x, y, str);
}

static char arg_tokens[MAX_LOCALIZATION_ARGS + 1][MAX_TOKEN_CHARS];
static const char *arg_buffers[MAX_LOCALIZATION_ARGS];

static const char *parse_loc_string(const char** s)
{
    int num_args = atoi(COM_Parse (s));

    if (num_args < 0 || num_args >= MAX_LOCALIZATION_ARGS)
        cgi.Com_Error(va("%s: Bad loc string", __func__));

    // parse base
    char* token = COM_Parse (s);
    Q_strlcpy(arg_tokens[0], token, sizeof(arg_tokens[0]));

    // parse args
    for (int i = 0; i < num_args; i++)
    {
        token = COM_Parse (s);
        Q_strlcpy(arg_tokens[1 + i], token, sizeof(arg_tokens[0]));
        arg_buffers[i] = arg_tokens[1 + i];
    }

    return cgi.Localize(arg_tokens[0], arg_buffers, num_args);
}

static void SCR_DrawHealthBar(vrect_t hud_vrect, int x, int y, int value)
{
    if (!value)
        return;

    const rgba_t rgba_fg = {.r = 239, .g = 0, .b = 0, .a = 255};    // index 240
    const rgba_t rgba_bg = {.r = 63, .g = 63, .b = 63, .a = 255};   // index 4

    int bar_width = Q_clip(hud_vrect.width / 3, 64, 320);
    float percent = (value - 1) / 254.0f;
    int w = bar_width * percent + 0.5f;
    int h = CONCHAR_HEIGHT / 2;

    x -= bar_width / 2;
    cgi.SCR_DrawColorPic(x, y, w, h, "_white", &rgba_fg);
    cgi.SCR_DrawColorPic(x + w, y, bar_width -w, h, "_white", &rgba_bg);
}

static void SCR_ExecuteLayoutString(vrect_t hud_vrect, const char *s, int32_t playernum, const player_state_t *ps)
{
    int     x, y;
    int     value;
    char    *token;

    if (!s[0])
        return;

    x = 0;
    y = 0;

    while (s) {
        token = COM_Parse(&s);
        if (token[2] == 0) {
            if (token[0] == 'x') {
                if (token[1] == 'l') {
                    token = COM_Parse(&s);
                    x = hud_vrect.x + atoi(token);
                    continue;
                }

                if (token[1] == 'r') {
                    token = COM_Parse(&s);
                    x = hud_vrect.x + hud_vrect.width + atoi(token);
                    continue;
                }

                if (token[1] == 'v') {
                    token = COM_Parse(&s);
                    x = hud_vrect.x + hud_vrect.width / 2 - 160 + atoi(token);
                    continue;
                }
            }

            if (token[0] == 'y') {
                if (token[1] == 't') {
                    token = COM_Parse(&s);
                    y = hud_vrect.y + atoi(token);
                    continue;
                }

                if (token[1] == 'b') {
                    token = COM_Parse(&s);
                    y = hud_vrect.y + hud_vrect.height + atoi(token);
                    continue;
                }

                if (token[1] == 'v') {
                    token = COM_Parse(&s);
                    y = hud_vrect.y + hud_vrect.height / 2 - 120 + atoi(token);
                    continue;
                }
            }
        }

        if (!strcmp(token, "pic")) {
            layout_pic(hud_vrect, &s, ps, x, y);
            continue;
        }

        if (!strcmp(token, "client")) {
            layout_client(hud_vrect, &s, ps, x, y);
            continue;
        }

        if (!strcmp(token, "ctf")) {
            layout_ctf(hud_vrect, &s, playernum, ps, x, y);
            continue;
        }

        if (!strcmp(token, "picn")) {
            // draw a pic from a name
            token = COM_Parse(&s);
            DrawPic(x, y, token);
            continue;
        }

        if (!strcmp(token, "picn2")) {
            // Blendo Games fullscreen letterboxed card overlay
            token = COM_Parse(&s);
            const rgba_t backdrop = { .r = 0, .g = 0, .b = 0, .a = 180 };
            cgi.SCR_DrawColorPic(hud_vrect.x, hud_vrect.y, hud_vrect.width, hud_vrect.height, "_white", &backdrop);
            int pw = 0, ph = 0;
            cgi.Draw_GetPicSize(&pw, &ph, token);
            if (pw > 0 && ph > 0) {
                int draw_h = hud_vrect.height;
                int draw_w = (int)((float)pw * ((float)draw_h / (float)ph));
                int draw_x = hud_vrect.x + (hud_vrect.width - draw_w) / 2;
                cgi.SCR_DrawPic(draw_x, hud_vrect.y, draw_w, draw_h, token);
            }
            continue;
        }

        if (!strcmp(token, "num")) {
            layout_num(hud_vrect, &s, ps, x, y);
            continue;
        }

        if (!strcmp(token, "hnum")) {
            layout_hnum(hud_vrect, &s, ps, x, y);
            continue;
        }

        if (!strcmp(token, "anum")) {
            layout_anum(hud_vrect, &s, ps, x, y);
            continue;
        }

        if (!strcmp(token, "rnum")) {
            layout_rnum(hud_vrect, &s, ps, x, y);
            continue;
        }

        if (!strncmp(token, "stat_", 5) || !strncmp(token, "loc_stat_", 9)) {
            layout_stat(token, hud_vrect, &s, ps, x, y);
            continue;
        }

        if (!strcmp(token, "cstring") || !strcmp(token, "loc_cstring")) {
            bool localize = !strncmp(token, "loc_", 4);
            const char* str = localize ? parse_loc_string(&s) : COM_Parse(&s);
            HUD_DrawCenterString(x + 320 / 2, y, str);
            continue;
        }

        if (!strcmp(token, "cstring2") || !strcmp(token, "loc_cstring2")) {
            bool localize = !strncmp(token, "loc_", 4);
            const char* str = localize ? parse_loc_string(&s) : COM_Parse(&s);
            HUD_DrawAltCenterString(x + 320 / 2, y, str);
            continue;
        }

        if (!strcmp(token, "string") || !strcmp(token, "loc_string")) {
            bool localize = !strncmp(token, "loc_", 4);
            const char* str = localize ? parse_loc_string(&s) : COM_Parse(&s);
            HUD_DrawString(x, y, str);
            continue;
        }

        if (!strcmp(token, "string2") || !strcmp(token, "loc_string2")) {
            bool localize = !strncmp(token, "loc_", 4);
            const char* str = localize ? parse_loc_string(&s) : COM_Parse(&s);
            HUD_DrawAltString(x, y, str);
            continue;
        }

        if (!strcmp(token, "rstring") || !strcmp(token, "loc_rstring")) {
            bool localize = !strncmp(token, "loc_", 4);
            const char* str = localize ? parse_loc_string(&s) : COM_Parse(&s);
            HUD_DrawRightString(x, y, str);
            continue;
        }

        if (!strcmp(token, "rstring2") || !strcmp(token, "loc_rstring2")) {
            bool localize = !strncmp(token, "loc_", 4);
            const char* str = localize ? parse_loc_string(&s) : COM_Parse(&s);
            HUD_DrawAltRightString(x, y, str);
            continue;
        }

        if (!strcmp(token, "if")) {
            token = COM_Parse(&s);
            value = KMQ2_ReadStatValue(ps, atoi(token), MAX_STATS, __func__);
            if (!value) {   // skip to endif
                if (cgix.IsExtendedServer()) {
                    SCR_SkipToEndif(&s);
                } else while (strcmp(token, "endif")) {
                    token = COM_Parse(&s);
                    if (!s) {
                        break;
                    }
                }
            }
            continue;
        }

        if (is_kmq2_cmp_if_token(token)) {
            char op[16];
            Q_strlcpy(op, token, sizeof(op));
            token = COM_Parse(&s);
            value = KMQ2_ReadStatValue(ps, atoi(token), MAX_STATS, __func__);
            token = COM_Parse(&s);
            int cmp = atoi(token);
            bool pass = false;
            if (!strcmp(op, "ifeq"))        pass = (value == cmp);
            else if (!strcmp(op, "ifneq"))  pass = (value != cmp);
            else if (!strcmp(op, "ifgt"))   pass = (value > cmp);
            else if (!strcmp(op, "ifge"))   pass = (value >= cmp);
            else if (!strcmp(op, "iflt"))   pass = (value < cmp);
            else if (!strcmp(op, "ifle"))   pass = (value <= cmp);
            else if (!strcmp(op, "ifbit"))  pass = ((value & cmp) != 0);
            else if (!strcmp(op, "ifnbit")) pass = ((value & cmp) == 0);
            if (!pass) {
                SCR_SkipToEndif(&s);
            }
            continue;
        }

        // Q2PRO extension
        if (!strcmp(token, "color")) {
            color_t     color;

            token = COM_Parse(&s);
            if (SCR_ParseColor(token, &color)) {
                ui_color = color;
            }
            continue;
        }

        if (!strcmp(token, "health_bars")) {
            token = COM_Parse(&s);
            value = Q_atoi(token);
            if (value < 0 || value >= MAX_STATS) {
                Com_Error(ERR_DROP, "%s: invalid stat index", __func__);
            }
            value = ps->stats[value];

            token = COM_Parse(&s);
            int index = Q_atoi(token);
            if (index < 0 || index >= csr->end) {
                Com_Error(ERR_DROP, "%s: invalid string index", __func__);
            }

            HUD_DrawCenterString(x + 320 / 2, y, cgi.get_configstring(index));
            SCR_DrawHealthBar(hud_vrect, x + 320 / 2, y + CONCHAR_HEIGHT + 4, value & 0xff);
            SCR_DrawHealthBar(hud_vrect, x + 320 / 2, y + CONCHAR_HEIGHT + 12, (value >> 8) & 0xff);
            continue;
        }
    }

    ui_color = COLOR_WHITE;
}

/* Paintball 2 native HUD stat slots (from GPL Paintball 2 game/q_shared.h & client/cl_hud.c). */
enum {
    PB2_STAT_CO2_12G          = 1,
    PB2_STAT_CO2_7OZ          = 2,
    PB2_STAT_CO2_12OZ         = 3,
    PB2_STAT_CO2_20OZ         = 4,
    PB2_STAT_CO2BAR           = 5,
    PB2_STAT_PB_MASK          = 6,
    PB2_STAT_PB_HOPPER        = 7,
    PB2_STAT_PB_BARREL        = 8,
    PB2_STAT_PB_PAINTCOUNT    = 9,
    PB2_STAT_PB_GRENADE       = 10,
    PB2_STAT_OLD_PB_SMOKEGREN = 11,
    PB2_STAT_GUNTEMP          = 12,
    PB2_STAT_ALIVE_TEAM3      = 16,
    PB2_STAT_ALIVE_TEAM4      = 17,
    PB2_STAT_PB_TEAM1         = 18,
    PB2_STAT_PB_TEAM2         = 19,
    PB2_STAT_PB_TEAM3         = 20,
    PB2_STAT_PB_TEAM4         = 21,
    PB2_STAT_SCORE_TEAM1      = 22,
    PB2_STAT_SCORE_TEAM2      = 23,
    PB2_STAT_SCORE_TEAM3      = 24,
    PB2_STAT_SCORE_TEAM4      = 25,
    PB2_STAT_TIMELEFT         = 26,
    PB2_STAT_ALIVE_TEAM1      = 27,
    PB2_STAT_ALIVE_TEAM2      = 28,
    PB2_STAT_STREAK           = 29,
    PB2_STAT_ID               = 30,
};

static void PB2_SanitizeHudText(char *dst, size_t dst_size, const char *src, bool stop_at_backslash)
{
    size_t out = 0;
    if (!dst_size)
        return;
    for (const unsigned char *p = (const unsigned char *)src; p && *p && out + 1 < dst_size; ) {
        if (stop_at_backslash && *p == '\\')
            break;
        if (*p == 136) { // PB2 UCHAR_COLOR + 1 byte
            if (p[1] && out + 2 < dst_size) {
                dst[out++] = (char)*p++;
                dst[out++] = (char)*p++;
            } else {
                p++;
                if (*p) p++;
            }
            continue;
        }
        if (*p == 133) { // PB2 UCHAR_ENDFORMAT
            dst[out++] = (char)*p++;
            continue;
        }
        if (*p == 134 || *p == 135) {
            p++;
            continue;
        }
        dst[out++] = (char)*p++;
    }
    dst[out] = '\0';
}

static const char *PB2_StatPic(const player_state_t *ps, int stat_idx)
{
    int pic = ps->stats[stat_idx];
    if (pic <= 0 || pic >= csr->max_images)
        return NULL;
    const char *name = cgi.get_configstring(csr->images + pic);
    return (name && name[0]) ? name : NULL;
}

static void HUD_DrawPaintball2(vrect_t hud_vrect, const player_state_t *ps)
{
    static int teamcount = 2;
    static int old_guntemp = 0;
    const int cx = hud_vrect.x + hud_vrect.width / 2;
    const int cy = hud_vrect.y + hud_vrect.height / 2;
    const int bottom = hud_vrect.y + hud_vrect.height;
    const int right = hud_vrect.x + hud_vrect.width;
    const int top = hud_vrect.y;
    const char *picname;
    char teamcolor = 'w';
    bool has_co2 = false;

    ui_color = COLOR_WHITE;

    if ((picname = PB2_StatPic(ps, PB2_STAT_PB_MASK)) != NULL) {
        DrawPic(cx - 44, bottom - 25, picname);

        if (strlen(picname) > 5 && picname[5] != 'w') {
            teamcolor = picname[5];
            int x = cx - 159;
            int y = bottom - 32;

            if ((picname = PB2_StatPic(ps, PB2_STAT_CO2_12G)) != NULL) {
                has_co2 = true;
                DrawPic(x, y, picname);
                x += 11;
            }
            if ((picname = PB2_StatPic(ps, PB2_STAT_CO2_7OZ)) != NULL) {
                has_co2 = true;
                DrawPic(x, y, picname);
                x += 13;
            }
            if ((picname = PB2_StatPic(ps, PB2_STAT_CO2_12OZ)) != NULL) {
                has_co2 = true;
                DrawPic(x, y, picname);
                x += 13;
            }
            if ((picname = PB2_StatPic(ps, PB2_STAT_CO2_20OZ)) != NULL) {
                has_co2 = true;
                DrawPic(x, y, picname);
                x += 13;
            }

            x = cx - 160;
            if ((picname = PB2_StatPic(ps, PB2_STAT_CO2BAR)) != NULL) {
                DrawPic(x, bottom - 10, picname);
            }

            int guntemp = ps->stats[PB2_STAT_GUNTEMP];
            if (guntemp > 0) {
                int val = (guntemp + old_guntemp) / 2;
                if (val > 100)
                    val = 100;
                int gy = bottom - 5;
                int gx = x - 1;
                cgi.SCR_DrawPic(gx + 2, gy + 1, (val * 110) / 100, 2,
                                val > 98 ? "guntemp_flash" : "guntemp_fill");
                cgi.SCR_DrawPic(gx, gy, 128, 4, "guntemp_border");
                old_guntemp = val;
            }

            x = cx - 20;
            y = bottom - 25;
            if ((picname = PB2_StatPic(ps, PB2_STAT_PB_BARREL)) != NULL) {
                DrawPic(x, y, picname);
            }
            if ((picname = PB2_StatPic(ps, PB2_STAT_PB_HOPPER)) != NULL) {
                DrawPic(x, y, picname);
            }

            x += 22;
            int paint = ps->stats[PB2_STAT_PB_PAINTCOUNT];
            if (paint || has_co2) {
                HUD_DrawNumber(x, y, 1, 3, paint);
            }

            if ((picname = PB2_StatPic(ps, PB2_STAT_PB_GRENADE)) != NULL) {
                x += 54;
                DrawPic(x, y, picname);
            }
            if ((picname = PB2_StatPic(ps, PB2_STAT_OLD_PB_SMOKEGREN)) != NULL) {
                x += 54;
                DrawPic(x, y, picname);
            }
        }
    }

    // Alive team counters
    static const int alive_stats[4] = {
        PB2_STAT_ALIVE_TEAM4, PB2_STAT_ALIVE_TEAM3,
        PB2_STAT_ALIVE_TEAM2, PB2_STAT_ALIVE_TEAM1
    };
    int newcount = 0;
    int ay = bottom - (8 * teamcount + 4 * (2 / max(1, teamcount)));
    int ax = cx + 86;
    for (int i = 0; i < 4; i++) {
        if ((picname = PB2_StatPic(ps, alive_stats[i])) != NULL) {
            DrawPic(ax, ay, picname);
            ay += 8;
            newcount++;
        }
    }
    if (newcount > 0)
        teamcount = newcount;

    // Team scores
    static const int team_icon_stats[4] = {
        PB2_STAT_PB_TEAM1, PB2_STAT_PB_TEAM2, PB2_STAT_PB_TEAM3, PB2_STAT_PB_TEAM4
    };
    static const int team_score_stats[4] = {
        PB2_STAT_SCORE_TEAM1, PB2_STAT_SCORE_TEAM2, PB2_STAT_SCORE_TEAM3, PB2_STAT_SCORE_TEAM4
    };
    int ty = bottom - 60;
    for (int i = 0; i < 4; i++) {
        if ((picname = PB2_StatPic(ps, team_icon_stats[i])) != NULL) {
            DrawPic(right - 25, ty, picname);
            HUD_DrawNumber(right - 80, ty, 1, 3, ps->stats[team_score_stats[i]]);
            ty -= 30;
        }
    }

    // Kills and streak
    if (ps->stats[STAT_FRAGS] || teamcolor != 'w') {
        int kx = right - 50;
        int ky = top + 1;
        HUD_DrawString(kx, ky, "Kills");
        HUD_DrawNumber(kx - 11, ky + 8, 1, 3, ps->stats[STAT_FRAGS]);
        HUD_DrawString(kx, ky + 30, "Streak");
        HUD_DrawNumber(kx - 11, ky + 38, 1, 3, ps->stats[PB2_STAT_STREAK]);
    }

    // Crosshair target player ID
    int id_cs = ps->stats[PB2_STAT_ID];
    if (id_cs > 0 && id_cs < csr->end) {
        char id_name[64];
        PB2_SanitizeHudText(id_name, sizeof(id_name), cgi.get_configstring(id_cs), true);
        if (id_name[0]) {
            HUD_DrawCenterString(cx, cy - 32, id_name);
        }
    }

    // Round / map time left
    int time_cs = ps->stats[PB2_STAT_TIMELEFT];
    if (time_cs > 0 && time_cs < csr->end) {
        char timestr[64];
        PB2_SanitizeHudText(timestr, sizeof(timestr), cgi.get_configstring(time_cs), false);
        HUD_DrawString(right - 43, bottom - 28, "Time:");
        if (timestr[0]) {
            HUD_DrawString(right - 43, bottom - 20, timestr);
        }
    }
}

static bool SiN_HasPic(const char *pic)
{
    int w = 0, h = 0;
    cgi.Draw_GetPicSize(&w, &h, pic);
    return w > 0 && h > 0;
}

static void SiN_DrawMetric(int x, int y, const char *label, int value, color_t accent)
{
    char buf[32];
    if (SiN_HasPic("anum_0")) {
        CG_DrawStringEx(x, y - 10, UI_DROPSHADOW, 32, label, accent);
        HUD_DrawNumber(x, y, 1, 3, value);
    } else {
        Q_snprintf(buf, sizeof(buf), "%s %3d", label, value);
        CG_DrawStringEx(x, y, UI_DROPSHADOW, sizeof(buf), buf, accent);
    }
}

static void HUD_DrawSiN(vrect_t hud_vrect, const player_state_t *ps)
{
    const int left   = hud_vrect.x + 8;
    const int right  = hud_vrect.x + hud_vrect.width - 8;
    const int top    = hud_vrect.y + 8;
    const int bottom = hud_vrect.y + hud_vrect.height;
    const int cx     = hud_vrect.x + hud_vrect.width / 2;

    const color_t sin_gold   = COLOR_RGB(232, 188, 72);
    const color_t sin_red    = COLOR_RGB(232, 72, 60);
    const color_t sin_cyan   = COLOR_RGB(96, 212, 232);
    const color_t sin_green  = COLOR_RGB(116, 224, 128);

    ui_color = COLOR_WHITE;

    int health = ps->stats[SIN_STAT_HEALTH];
    int armor  = ps->stats[SIN_STAT_ARMOR];
    int a_head = ps->stats[SIN_STAT_ARMOR_HEAD];
    int a_body = ps->stats[SIN_STAT_ARMOR_BODY];
    int a_legs = ps->stats[SIN_STAT_ARMOR_LEGS];
    int ammo   = ps->stats[SIN_STAT_AMMO];
    int clip   = ps->stats[SIN_STAT_CLIPAMMO];

    /* Bottom-left: Health & Armor (with head/body/legs breakdown) */
    int hx = left;
    int hy = bottom - 34;
    if (SiN_HasPic("p_health_50")) {
        cgi.SCR_DrawPic(hx, hy - 2, 24, 24, "p_health_50");
        hx += 28;
    }
    SiN_DrawMetric(hx, hy, "HEALTH", health, health <= 25 ? sin_red : sin_green);

    int ax = left + 104;
    if (armor > 0 || a_head > 0 || a_body > 0 || a_legs > 0) {
        if (SiN_HasPic("a_vest")) {
            cgi.SCR_DrawPic(ax, hy - 2, 24, 24, "a_vest");
            ax += 28;
        }
        SiN_DrawMetric(ax, hy, "ARMOR", armor, sin_cyan);

        char zones[64];
        Q_snprintf(zones, sizeof(zones), "H:%d B:%d L:%d", a_head, a_body, a_legs);
        CG_DrawStringEx(ax, bottom - 11, UI_DROPSHADOW, sizeof(zones), zones, sin_cyan);
    }

    /* Bottom-right: Clip / Reserve Ammo */
    if (ammo >= 0 || clip > 0) {
        int rx = right - 72;
        if (clip > 0) {
            SiN_DrawMetric(rx - 76, hy, "CLIP", clip, sin_gold);
        }
        SiN_DrawMetric(rx, hy, "AMMO", max(0, ammo), sin_gold);
    }

    /* Bottom-center: Selected item icon & count */
    int sel_icon = ps->stats[SIN_STAT_SELECTED_ICON];
    int sel_amt  = ps->stats[SIN_STAT_SELECTED_AMOUNT];
    if (sel_icon > 0 && sel_icon < csr->max_images) {
        const char *pic = cgi.get_configstring(csr->images + sel_icon);
        if (pic && pic[0] && SiN_HasPic(pic)) {
            cgi.SCR_DrawPic(cx - 12, bottom - 38, 24, 24, pic);
        }
    }
    if (sel_amt > 0) {
        char amt_buf[24];
        Q_snprintf(amt_buf, sizeof(amt_buf), "x%d", sel_amt);
        CG_DrawStringEx(cx, bottom - 12, UI_CENTER | UI_DROPSHADOW, sizeof(amt_buf), amt_buf, sin_gold);
    }

    /* Top-right: Powerup timer, exit sign, and frags */
    int ty = top;
    int ptimer = ps->stats[SIN_STAT_POWERUPTIMER];
    if (ptimer > 0) {
        char pbuf[32];
        Q_snprintf(pbuf, sizeof(pbuf), "POWERUP %d", ptimer);
        CG_DrawStringEx(right, ty, UI_RIGHT | UI_DROPSHADOW, sizeof(pbuf), pbuf, sin_gold);
        ty += 12;
    }

    int exitsign = ps->stats[SIN_STAT_EXITSIGN];
    if (exitsign > 0) {
        int frame = Q_clip(exitsign, 1, 8);
        const char *epic = va("exitsign_%d", frame);
        if (SiN_HasPic(epic)) {
            cgi.SCR_DrawPic(right - 40, ty, 32, 32, epic);
            ty += 36;
        }
    }

    int frags = ps->stats[SIN_STAT_FRAGS];
    if (frags != 0) {
        char fbuf[32];
        Q_snprintf(fbuf, sizeof(fbuf), "FRAGS %d", frags);
        CG_DrawStringEx(right, ty, UI_RIGHT | UI_DROPSHADOW, sizeof(fbuf), fbuf, sin_gold);
    }
}

// The status bar is a small layout program that is based on the stats array
static void draw_stats(vrect_t hud_vrect, int32_t playernum, const player_state_t *ps)
{
    if (scr_draw2d->integer <= 1)
        return;
    if (ps->stats[STAT_LAYOUTS] & LAYOUTS_HIDE_HUD)
        return;

    if (Com_GameIsKingpin()) {
        CL_KP_DrawHUD(hud_vrect, playernum, ps);
        return;
    }

    if (Com_GameIsSiN() && (!cl_hudstyle || cl_hudstyle->integer != 0)) {
        HUD_DrawSiN(hud_vrect, ps);
        return;
    }

    if (Com_GameIsDaikatana()) {
        DK_DrawHud(&cgi, &cgix, hud_vrect, ps);
        return;
    }

    if (Com_GameIsSoF()) {
        HUD_DrawSoF(hud_vrect, ps);
        return;
    }

    if (Com_GameIsPaintball2() && (!cl_hudstyle || cl_hudstyle->integer != 0)) {
        HUD_DrawPaintball2(hud_vrect, ps);
        return;
    }

    SCR_ExecuteLayoutString(hud_vrect, cgi.get_configstring(CS_STATUSBAR), playernum, ps);
}

static void SCR_DrawLayout(vrect_t hud_vrect, const cg_server_data_t *data, int32_t playernum, const player_state_t *ps)
{
    if (scr_draw2d->integer == 3 /*&& !Key_IsDown(K_F1)*/)
        return;     // turn off for GTV

    /*if (cls.demo.playback && Key_IsDown(K_F1))
        goto draw;*/

    if (!(ps->stats[STAT_LAYOUTS] & LAYOUTS_LAYOUT))
        return;

    if (Com_GameIsKingpin()) {
        CL_KP_DrawLayout(hud_vrect, data, playernum, ps);
        return;
    }

//draw:
    SCR_ExecuteLayoutString(hud_vrect, data->layout, playernum, ps);
}

#define DISPLAY_ITEMS   17

static void SCR_DrawInventory(vrect_t hud_vrect, const cg_server_data_t *data, const player_state_t *ps)
{
    int     i;
    int     num, selected_num, item;
    int     index[MAX_ITEMS];
    char    string[MAX_STRING_CHARS];
    int     x, y;
    const char  *bind;
    int     selected;
    int     top;

    if (!(ps->stats[STAT_LAYOUTS] & LAYOUTS_INVENTORY))
        return;

    selected = ps->stats[STAT_SELECTED_ITEM];

    num = 0;
    selected_num = 0;
    for (i = 0; i < MAX_ITEMS; i++) {
        if (i == selected) {
            selected_num = num;
        }
        if (data->inventory[i]) {
            index[num++] = i;
        }
    }

    // determine scroll point
    top = selected_num - DISPLAY_ITEMS / 2;
    if (top > num - DISPLAY_ITEMS) {
        top = num - DISPLAY_ITEMS;
    }
    if (top < 0) {
        top = 0;
    }

    x = hud_vrect.x + (hud_vrect.width - 256) / 2;
    y = hud_vrect.y + (hud_vrect.height - 240) / 2;

    DrawPic(x, y + 8, inven_pic);
    y += 24;
    x += 24;

    HUD_DrawString(x, y, "hotkey ### item");
    y += CONCHAR_HEIGHT;

    HUD_DrawString(x, y, "------ --- ----");
    y += CONCHAR_HEIGHT;

    for (i = top; i < num && i < top + DISPLAY_ITEMS; i++) {
        item = index[i];
        // search for a binding
        Q_concat(string, sizeof(string), "use ", cgi.get_configstring(csr->items + item));
        bind = cgi.CL_GetKeyBinding(string);

        Q_snprintf(string, sizeof(string), "%6s %3i %s",
                   bind, data->inventory[item],
                   cgi.Localize(cgi.get_configstring(csr->items + item), NULL, 0));

        if (item != selected) {
            HUD_DrawAltString(x, y, string);
        } else {    // draw a blinky cursor by the selected item
            HUD_DrawString(x, y, string);
            if ((cgi.CL_ClientRealTime() >> 8) & 1) {
                cgi.SCR_DrawChar(x - CONCHAR_WIDTH, y, 1, 15, false);
            }
        }

        y += CONCHAR_HEIGHT;
    }
}

static void SCR_DrawCenterString(vrect_t hud_vrect)
{
    int y;
    float alpha;

    Cvar_ClampValue(scr_centertime, 0.3f, 10.0f);

    alpha = SCR_FadeAlpha(scr_centertime_start, scr_centertime->value * 1000, 300);
    if (!alpha) {
        return;
    }

    color_t color = ui_color;
    color.a *= alpha;

    y = hud_vrect.y + hud_vrect.height / 4 - scr_center_lines * CONCHAR_HEIGHT / 2;
    if (y < hud_vrect.y)
        y = hud_vrect.y;

    CG_DrawStringMulti(hud_vrect.x + hud_vrect.width / 2, y, UI_CENTER,
                       MAX_STRING_CHARS, scr_centerstring, color);
}

static void CGC_DrawHUD (int32_t isplit, const cg_server_data_t *data, vrect_t hud_vrect, vrect_t hud_safe, int32_t scale, int32_t playernum, const player_state_t *ps)
{
    // Note: isplit is ignored, due to missing split screen support
    if (Com_GameIsHeretic2()) {
        if (scr_draw2d->integer > 1 && !(ps->stats[STAT_LAYOUTS] & LAYOUTS_HIDE_HUD)) {
            H2_CL_DrawHUD(hud_vrect, ps);
        }
        SCR_DrawCenterString(hud_vrect);
        return;
    }

    if (Com_GameIsAnachronox()) {
        if (scr_draw2d->integer > 1 && !(ps->stats[STAT_LAYOUTS] & LAYOUTS_HIDE_HUD)) {
            Anox_DrawHud(hud_vrect, ps, csr, cgi.get_configstring);
        }
        SCR_DrawCenterString(hud_vrect);
        return;
    }

    draw_stats(hud_vrect, playernum, ps);

    SCR_DrawLayout(hud_vrect, data, playernum, ps);

    SCR_DrawInventory(hud_vrect, data, ps);

    SCR_DrawCenterString(hud_vrect);
}

static void CGC_TouchPics(void)
{
    if (Com_GameIsKingpin()) {
        CL_KP_TouchPics();
        return;
    }

    if (Com_GameIsSiN()) {
        for (int j = 0; j < STAT_PICS; j++)
            cgi.Draw_RegisterPic(sb_nums[1][j]);
        cgi.Draw_RegisterPic("p_health_50");
        cgi.Draw_RegisterPic("a_helmet");
        cgi.Draw_RegisterPic("a_vest");
        cgi.Draw_RegisterPic("a_pants");
        return;
    }

    if (Com_GameIsHeretic2() || Com_GameIsBlendo())
        return;

    if (Com_GameIsDaikatana()) {
        DK_TouchHudPics(&cgi);
        return;
    }

    if (Com_GameIsAnachronox()) {
        Anox_TouchHudPics();
        return;
    }

    if (Com_GameIsSoF()) {
        HUD_TouchSoFPics();
        return;
    }
    if (Com_GameIsPaintball2()) {
        for (int j = 0; j < STAT_PICS; j++)
            cgi.Draw_RegisterPic(sb_nums[1][j]);
        cgi.Draw_RegisterPic("guntemp_fill");
        cgi.Draw_RegisterPic("guntemp_flash");
        cgi.Draw_RegisterPic("guntemp_border");
        return;
    }

    for (int i = 0; i < 2; i++) {
        for (int j = 0; j < STAT_PICS; j++)
            cgi.Draw_RegisterPic(sb_nums[i][j]);
    }

    cgi.Draw_RegisterPic(field_pic);
    cgi.Draw_RegisterPic(inven_pic);
}

static uint32_t CGC_GetOwnedWeaponWheelWeapons(const player_state_t *ps)
{
    return 0;
}

static int16_t CGC_GetHitMarkerDamage(const player_state_t *ps)
{
    return 0;
}

static void CGC_Pmove(pmove_t *pmove)
{
    Pmove(pmove, cgix.GetPmoveParams());
}

static void CGC_ParseConfigString(int32_t i, const char *s)
{
    if (Com_GameIsAnachronox()) {
        Anox_HandleConfigString(i, s);
    }
}

static void CGC_ParseCenterPrint(const char *str, int isplit, bool instant)
{
    const char  *s;

    scr_centertime_start = cgi.CL_ClientRealTime();
    if (!strcmp(scr_centerstring, str)) {
        return;
    }

    Q_strlcpy(scr_centerstring, str, sizeof(scr_centerstring));

    // count the number of lines for centering
    scr_center_lines = 1;
    s = str;
    while (*s) {
        if (*s == '\n')
            scr_center_lines++;
        s++;
    }

    // echo it to the console
    cgi.Com_Print(va("%s\n", scr_centerstring));
    // Con_ClearNotify_f();
}

static void CGC_ClearCenterprint(int32_t isplit)
{
    scr_centerstring[0] = 0;
}

static void CGC_NotifyMessage(int32_t isplit, const char *msg, bool is_chat)
{
    Con_SkipNotify(false);
    if (is_chat)
        Con_SetColor(COLOR_INDEX_ALT);
    Con_Printf("%s", msg);
    if (is_chat)
        Con_SetColor(COLOR_INDEX_NONE);
    Con_SkipNotify(true);
}

const char cgame_q2pro_extended_support_ext[] = "q2pro:extended_support";

cgame_export_t cgame_classic = {
    .apiversion = CGAME_API_VERSION,

    .Init = CGC_Init,
    .Shutdown = CGC_Shutdown,

    .DrawHUD = CGC_DrawHUD,
    .TouchPics = CGC_TouchPics,

    .GetOwnedWeaponWheelWeapons = CGC_GetOwnedWeaponWheelWeapons,
    .GetHitMarkerDamage = CGC_GetHitMarkerDamage,

    .Pmove = CGC_Pmove,

    .ParseConfigString = CGC_ParseConfigString,

    .ParseCenterPrint = CGC_ParseCenterPrint,
    .ClearCenterprint = CGC_ClearCenterprint,
    .NotifyMessage = CGC_NotifyMessage,
};

cgame_export_t *GetClassicCGameAPI(cgame_import_t *import)
{
    cgi = *import;
    cgix = *((cgame_q2pro_extended_support_ext_t*)import->GetExtension(cgame_q2pro_extended_support_ext));
    return &cgame_classic;
}
