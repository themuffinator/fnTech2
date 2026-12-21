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
// cl_scrn.c -- master for refresh, status bar, console, chat, notify, etc

#include "client.h"
#include "client/comp_mp.h"
#include "client/heretic2_client.h"
#include "client/ui_modern.h"
#include "common/aspect.h"
#include "common/game_profile.h"
#include "q1/q1_client.h"
#include "renderer/menu_blur.h"
#include "sof/sof_hud.h"
#include "ufoai/ufoai_bridge.h"
#include "shared/kmq2_game.h"
#include "shared/kingpin_game.h"
#include "shared/sin_game.h"

static cvar_t   *scr_viewsize;
static cvar_t   *r_crop_43;
static cvar_t   *r_pillarbox;
static cvar_t   *r_pixel_aspect;
static cvar_t   *r_borderless_scale;
static cvar_t   *scr_showpause;
static cvar_t   *scr_showloading;
static cvar_t   *cl_menuBlur;
#if USE_DEBUG
static cvar_t   *scr_showstats;
static cvar_t   *scr_showpmove;
#endif
static cvar_t   *scr_showturtle;

static cvar_t   *scr_netgraph;
static cvar_t   *scr_timegraph;
static cvar_t   *scr_debuggraph;
static cvar_t   *scr_graphheight;
static cvar_t   *scr_graphscale;
static cvar_t   *scr_graphshift;

static cvar_t   *scr_draw2d;
static cvar_t   *scr_lag_x;
static cvar_t   *scr_lag_y;
static cvar_t   *scr_lag_draw;
static cvar_t   *scr_lag_min;
static cvar_t   *scr_lag_max;
static cvar_t   *scr_alpha;

static cvar_t   *scr_demobar;
static cvar_t   *scr_font;
static cvar_t   *scr_scale;

static cvar_t   *scr_crosshair;

static cvar_t   *scr_chathud;
static cvar_t   *scr_chathud_lines;
static cvar_t   *scr_chathud_time;
static cvar_t   *scr_chathud_x;
static cvar_t   *scr_chathud_y;

static cvar_t   *ch_health;
static cvar_t   *ch_red;
static cvar_t   *ch_green;
static cvar_t   *ch_blue;
static cvar_t   *ch_alpha;

static cvar_t   *ch_scale;
static cvar_t   *ch_x;
static cvar_t   *ch_y;

static cvar_t   *scr_hit_marker_time;

static cvar_t   *scr_damage_indicators;
static cvar_t   *scr_damage_indicator_time;

static cvar_t   *scr_pois;
static cvar_t   *scr_poi_edge_frac;
static cvar_t   *scr_poi_max_scale;

static cvar_t   *scr_safe_zone;
static cvar_t   *scr_hud_aspect;

static cvar_t   *cl_crosshair_vector;
static cvar_t   *cl_crosshair_size;
static cvar_t   *cl_crosshair_thickness;
static cvar_t   *cl_crosshair_gap;
static cvar_t   *cl_crosshair_outline;
static cvar_t   *cl_crosshair_color;
static cvar_t   *cl_crosshair_alpha;
static cvar_t   *cl_crosshair_health_tint;
static cvar_t   *cl_crosshair_hit_pulse;

static cvar_t   *scr_showfps;
static cvar_t   *scr_showframetime;
static cvar_t   *scr_showspeed;
static cvar_t   *scr_showtimer;
static cvar_t   *scr_showkills;

static vrect_t   scr_active_hud_rect;
static float     scr_smooth_frametime = 0.016f;
static int       scr_cached_kills = -1;
static int       scr_cached_kills_total = -1;
static int       scr_cached_secrets = -1;
static int       scr_cached_secrets_total = -1;

// nb: this is dumb but C doesn't allow
// `(T) { }` to count as a constant
const color_t colorTable[8] = {
    { .u32 = COLOR_U32_BLACK }, { .u32 = COLOR_U32_RED }, { .u32 = COLOR_U32_GREEN }, { .u32 = COLOR_U32_YELLOW },
    { .u32 = COLOR_U32_BLUE }, { .u32 = COLOR_U32_CYAN }, { .u32 = COLOR_U32_MAGENTA }, { .u32 = COLOR_U32_WHITE }
};

cl_scr_t scr;

/*
===============================================================================

UTILS

===============================================================================
*/

/*
==============
SCR_DrawStringStretch
==============
*/
static uint8_t  pb2_char_colors[256][3];
static bool     pb2_char_colors_loaded;
static bool     pb2_char_colors_probed;
static uint64_t pb2_char_colors_fs_gen;

static void SCR_PB2_LoadCharColors(void)
{
    pb2_char_colors_loaded = false;
    pb2_char_colors_probed = true;
    pb2_char_colors_fs_gen = FS_GetGeneration();
    if (!Com_GameIsPaintball2())
        return;

    byte *data = NULL;
    int len = FS_LoadFile("pics/char_colors.tga", (void **)&data);
    if (!data || len < 18) {
        if (data)
            FS_FreeFile(data);
        return;
    }

    int id_len = data[0];
    int img_type = data[2];
    int w = data[12] | (data[13] << 8);
    int h = data[14] | (data[15] << 8);
    int bpp = data[16];
    int desc = data[17];
    int bytes_per_px = bpp / 8;

    if (img_type == 2 && w == 16 && h == 16 && (bpp == 24 || bpp == 32) &&
        len >= 18 + id_len + 16 * 16 * bytes_per_px) {
        const byte *px = data + 18 + id_len;
        bool top_down = (desc & 0x20) != 0;
        for (int y = 0; y < 16; y++) {
            int sy = top_down ? y : (15 - y);
            for (int x = 0; x < 16; x++) {
                const byte *src = px + ((sy * 16) + x) * bytes_per_px;
                int idx = y * 16 + x;
                pb2_char_colors[idx][0] = src[2];
                pb2_char_colors[idx][1] = src[1];
                pb2_char_colors[idx][2] = src[0];
            }
        }
        pb2_char_colors_loaded = true;
    }

    FS_FreeFile(data);
}

bool SCR_PB2_ColorLookup(byte code, uint8_t out_rgb[3])
{
    uint64_t fs_gen = FS_GetGeneration();
    if (!pb2_char_colors_probed || pb2_char_colors_fs_gen != fs_gen)
        SCR_PB2_LoadCharColors();
    if (!pb2_char_colors_loaded)
        return false;
    if (out_rgb) {
        out_rgb[0] = pb2_char_colors[code][0];
        out_rgb[1] = pb2_char_colors[code][1];
        out_rgb[2] = pb2_char_colors[code][2];
    }
    return true;
}

int SCR_DrawStringStretch(int x, int y, int scale, int flags, size_t maxlen,
                          const char *s, color_t color, qhandle_t font)
{
    if (!s || !*s || maxlen == 0)
        return x;

    const bool pb2_codes = Com_GameIsPaintball2();
    size_t visible_len = Aspect_VisibleStringLengthEx(s, maxlen, pb2_codes);

    if ((flags & UI_CENTER) == UI_CENTER) {
        x -= (int)(visible_len * CONCHAR_WIDTH * scale) / 2;
    } else if (flags & UI_RIGHT) {
        x -= (int)(visible_len * CONCHAR_WIDTH * scale);
    }

    /* Fast path when no ^ or PB2 color escapes are present */
    bool has_escape = false;
    for (size_t i = 0; i < maxlen && s[i]; ++i) {
        if (pb2_codes) {
            byte uc = (byte)s[i];
            if (uc >= 133u && uc <= 136u) {
                has_escape = true;
                break;
            }
        }
        if (s[i] == '^' && (i + 1) < maxlen && s[i + 1]) {
            char next = s[i + 1];
            if ((next >= '0' && next <= '9') || next == '^') {
                has_escape = true;
                break;
            }
        }
    }
    if (!has_escape) {
        return R_DrawStringStretch(x, y, scale, flags, maxlen, s, color, font);
    }

    int cur_x = x;
    int cur_flags = flags & ~(UI_LEFT | UI_RIGHT);
    color_t cur_color = color;
    size_t i = 0;
    size_t span_start = 0;

    while (i < maxlen && s[i]) {
        if (pb2_codes) {
            byte uc = (byte)s[i];
            if (uc == 136u) {
                if (i > span_start) {
                    cur_x = R_DrawStringStretch(cur_x, y, scale, cur_flags,
                                                i - span_start, s + span_start, cur_color, font);
                }
                if ((i + 1) < maxlen && s[i + 1]) {
                    uint8_t rgb[3];
                    if (!(flags & UI_IGNORECOLOR) && SCR_PB2_ColorLookup((byte)s[i + 1], rgb)) {
                        cur_color = COLOR_RGBA(rgb[0], rgb[1], rgb[2], color.a);
                        cur_flags &= ~(UI_ALTCOLOR | UI_XORCOLOR);
                    }
                    i += 2;
                } else {
                    i++;
                }
                span_start = i;
                continue;
            }
            if (uc == 133u || uc == 134u || uc == 135u) {
                if (i > span_start) {
                    cur_x = R_DrawStringStretch(cur_x, y, scale, cur_flags,
                                                i - span_start, s + span_start, cur_color, font);
                }
                if (uc == 133u && !(flags & UI_IGNORECOLOR)) {
                    cur_color = color;
                    cur_flags = flags & ~(UI_LEFT | UI_RIGHT);
                }
                i++;
                span_start = i;
                continue;
            }
        }
        if (s[i] == '^' && (i + 1) < maxlen && s[i + 1]) {
            char next = s[i + 1];
            uint8_t rgb[3];
            if (next == '^') {
                if (i > span_start) {
                    cur_x = R_DrawStringStretch(cur_x, y, scale, cur_flags,
                                                i - span_start, s + span_start, cur_color, font);
                }
                cur_x = R_DrawStringStretch(cur_x, y, scale, cur_flags, 1, "^", cur_color, font);
                i += 2;
                span_start = i;
                continue;
            }
            if (Aspect_ColorCodePalette(next, rgb)) {
                if (i > span_start) {
                    cur_x = R_DrawStringStretch(cur_x, y, scale, cur_flags,
                                                i - span_start, s + span_start, cur_color, font);
                }
                if (!(flags & UI_IGNORECOLOR)) {
                    cur_color = COLOR_RGBA(rgb[0], rgb[1], rgb[2], color.a);
                    cur_flags &= ~(UI_ALTCOLOR | UI_XORCOLOR);
                }
                i += 2;
                span_start = i;
                continue;
            }
        }
        i++;
    }

    if (i > span_start) {
        cur_x = R_DrawStringStretch(cur_x, y, scale, cur_flags,
                                    i - span_start, s + span_start, cur_color, font);
    }
    return cur_x;
}


/*
==============
SCR_DrawStringMultiStretch
==============
*/
void SCR_DrawStringMultiStretch(int x, int y, int scale, int flags, size_t maxlen,
                                const char *s, color_t color, qhandle_t font)
{
    size_t  len;
    int     last_x = x;
    int     last_y = y;

    while (*s && maxlen) {
        const char* p = strchr(s, '\n');
        if (!p) {
            last_x = SCR_DrawStringStretch(x, y, scale, flags, maxlen, s, color, font);
            last_y = y;
            break;
        }

        len = min((size_t)(p - s), maxlen);
        last_x = SCR_DrawStringStretch(x, y, scale, flags, len, s, color, font);
        last_y = y;
        maxlen -= len;
        if (maxlen > 0)
            maxlen--; // consume '\n'

        y += CONCHAR_HEIGHT * scale;
        s = p + 1;
    }

    if (flags & UI_DRAWCURSOR && com_localTime & BIT(8))
        R_DrawStretchChar(last_x, last_y, CONCHAR_WIDTH * scale, CONCHAR_HEIGHT * scale, flags, 11, color, font);
}

static int SCR_DrawKStringStretch(int x, int y, int scale, int flags, size_t maxlen, const char *s, color_t color, const kfont_t *kfont)
{
    int draw_scale = max(scale, 1);

    if ((flags & UI_CENTER) == UI_CENTER || (flags & UI_RIGHT)) {
        int line_w = 0;
        for (size_t i = 0; i < maxlen && s[i]; i++) {
            const kfont_char_t *ch = SCR_KFontLookup(kfont, (uint8_t)s[i]);
            if (ch)
                line_w += ch->w * draw_scale;
        }
        if ((flags & UI_CENTER) == UI_CENTER)
            x -= line_w / 2;
        else
            x -= line_w;
    }

    int draw_flags = flags & ~(UI_LEFT | UI_RIGHT);
    while (*s && maxlen--) {
        x += R_DrawKFontChar(x, y, draw_scale, draw_flags, (uint8_t)*s++, color, kfont);
    }
    return x;
}

void SCR_DrawKStringMultiStretch(int x, int y, int scale, int flags, size_t maxlen, const char *s, color_t color, const kfont_t *kfont)
{
    int     draw_scale = max(scale, 1);
    int     last_x = x;
    int     last_y = y;

    while (*s && maxlen) {
        const char *p = strchr(s, '\n');
        if (!p) {
            last_x = SCR_DrawKStringStretch(x, y, draw_scale, flags, maxlen, s, color, kfont);
            last_y = y;
            break;
        }

        size_t len = min((size_t)(p - s), maxlen);
        last_x = SCR_DrawKStringStretch(x, y, draw_scale, flags, len, s, color, kfont);
        last_y = y;
        maxlen -= len;
        if (maxlen > 0)
            maxlen--; // consume '\n'

        y += (kfont->line_height ? kfont->line_height : CONCHAR_HEIGHT) * draw_scale;
        s = p + 1;
    }

    if (flags & UI_DRAWCURSOR && com_localTime & BIT(8))
        R_DrawKFontChar(last_x, last_y, draw_scale, flags & ~(UI_LEFT | UI_RIGHT), 11, color, kfont);
}


float SCR_GetSafeZoneFrac(void)
{
    if (!scr_safe_zone)
        return 0.02f;

    return Q_clipf(scr_safe_zone->value, 0.0f, 0.25f);
}

/*
=================
SCR_FadeAlpha
=================
*/
float SCR_FadeAlpha(unsigned startTime, unsigned visTime, unsigned fadeTime)
{
    float alpha;
    unsigned timeLeft, delta = cls.realtime - startTime;

    if (delta >= visTime) {
        return 0;
    }

    if (fadeTime > visTime) {
        fadeTime = visTime;
    }

    alpha = 1;
    timeLeft = visTime - delta;
    if (timeLeft < fadeTime) {
        alpha = (float)timeLeft / fadeTime;
    }

    return alpha;
}

bool SCR_ParseColor(const char *s, color_t *color)
{
    int i;
    int c[8];

    // parse generic color
    if (*s == '#') {
        s++;
        for (i = 0; s[i]; i++) {
            if (i == 8) {
                return false;
            }
            c[i] = Q_charhex(s[i]);
            if (c[i] == -1) {
                return false;
            }
        }

        switch (i) {
        case 3:
            color->r = c[0] | (c[0] << 4);
            color->g = c[1] | (c[1] << 4);
            color->b = c[2] | (c[2] << 4);
            color->a = 255;
            break;
        case 6:
            color->r = c[1] | (c[0] << 4);
            color->g = c[3] | (c[2] << 4);
            color->b = c[5] | (c[4] << 4);
            color->a = 255;
            break;
        case 8:
            color->r = c[1] | (c[0] << 4);
            color->g = c[3] | (c[2] << 4);
            color->b = c[5] | (c[4] << 4);
            color->a = c[7] | (c[6] << 4);
            break;
        default:
            return false;
        }

        return true;
    }

    // parse name or index
    i = Com_ParseColor(s);
    if (i >= q_countof(colorTable)) {
        return false;
    }

    *color = colorTable[i];
    return true;
}

/*
===============================================================================

BAR GRAPHS

===============================================================================
*/

/*
==============
SCR_AddNetgraph

A new packet was just parsed
==============
*/
void SCR_AddNetgraph(void)
{
    int         i, color;
    unsigned    ping;

    // if using the debuggraph for something else, don't
    // add the net lines
    if (scr_debuggraph->integer || scr_timegraph->integer)
        return;

    for (i = 0; i < cls.netchan.dropped; i++)
        SCR_DebugGraph(30, 0x40);

    for (i = 0; i < cl.suppress_count; i++)
        SCR_DebugGraph(30, 0xdf);

    if (scr_netgraph->integer > 1) {
        ping = msg_read.cursize;
        if (ping < 200)
            color = 61;
        else if (ping < 500)
            color = 59;
        else if (ping < 800)
            color = 57;
        else if (ping < 1200)
            color = 224;
        else
            color = 242;
        ping /= 40;
    } else {
        // see what the latency was on this packet
        i = cls.netchan.incoming_acknowledged & CMD_MASK;
        ping = (cls.realtime - cl.history[i].sent) / 30;
        color = 0xd0;
    }

    SCR_DebugGraph(min(ping, 30), color);
}

#define GRAPH_SAMPLES   4096
#define GRAPH_MASK      (GRAPH_SAMPLES - 1)

static struct {
    float       values[GRAPH_SAMPLES];
    byte        colors[GRAPH_SAMPLES];
    unsigned    current;
} graph;

/*
==============
SCR_DebugGraph
==============
*/
void SCR_DebugGraph(float value, int color)
{
    graph.values[graph.current & GRAPH_MASK] = value;
    graph.colors[graph.current & GRAPH_MASK] = color;
    graph.current++;
}

/*
==============
SCR_DrawDebugGraph
==============
*/
static void SCR_DrawDebugGraph(void)
{
    int     a, y, w, i, h, height;
    float   v, scale, shift;

    scale = scr_graphscale->value;
    shift = scr_graphshift->value;
    height = scr_graphheight->integer;
    if (height < 1)
        return;

    w = scr.hud_width;
    y = scr.hud_height;

    for (a = 0; a < w; a++) {
        i = (graph.current - 1 - a) & GRAPH_MASK;
        v = graph.values[i] * scale + shift;

        if (v < 0)
            v += height * (1 + (int)(-v / height));

        h = (int)v % height;
        R_DrawFill8(w - 1 - a, y - h, 1, h, graph.colors[i]);
    }
}

/*
===============================================================================

DEMO BAR

===============================================================================
*/

typedef struct {
    bool    active;
    bool    dragging;
    int     mouse_x;
    int     mouse_y;
    int     bar_y;
    int     bar_h;
    int     track_x;
    int     track_w;
    int     btn_rw_x, btn_rw_w;
    int     btn_pause_x, btn_pause_w;
    int     btn_step_x, btn_step_w;
    int     btn_ff_x, btn_ff_w;
    int     btn_speed_x, btn_speed_w;
} scr_demobar_ui_t;

static scr_demobar_ui_t scr_demobar_ui;
static char             scr_captured_centerprint[MAX_STRING_CHARS];
static unsigned         scr_captured_centerprint_ms;

void SCR_CaptureCenterPrint(const char *str)
{
    if (!str || !str[0]) {
        scr_captured_centerprint[0] = '\0';
        scr_captured_centerprint_ms = 0;
        return;
    }
    Q_strlcpy(scr_captured_centerprint, str, sizeof(scr_captured_centerprint));
    scr_captured_centerprint_ms = cls.realtime ? cls.realtime : 1u;
}

bool SCR_GetActiveCenterPrint(char *out, size_t out_size, float *out_alpha)
{
    if (out && out_size)
        out[0] = '\0';
    if (out_alpha)
        *out_alpha = 0.0f;
    if (!scr_captured_centerprint[0] || !scr_captured_centerprint_ms)
        return false;

    static cvar_t *cv_centertime = NULL;
    if (!cv_centertime)
        cv_centertime = Cvar_FindVar("scr_centertime");
    float hold_sec = cv_centertime ? Q_clipf(cv_centertime->value, 0.3f, 10.0f) : 2.5f;
    float alpha = SCR_FadeAlpha(scr_captured_centerprint_ms, (unsigned)(hold_sec * 1000.0f), 300);
    if (alpha <= 0.005f) {
        scr_captured_centerprint[0] = '\0';
        scr_captured_centerprint_ms = 0;
        return false;
    }
    if (out && out_size)
        Q_strlcpy(out, scr_captured_centerprint, out_size);
    if (out_alpha)
        *out_alpha = alpha;
    return true;
}

int SCR_GetDemoBarHeightPx(void)
{
    if (scr_demobar_ui.active && scr_demobar_ui.bar_h > 0)
        return scr_demobar_ui.bar_h;
    if (!scr_demobar || !scr_demobar->integer)
        return 0;

    bool will_draw = false;
    if (Com_GameUsesQ1Runtime()) {
        float p = 0.0f, s = 1.0f;
        bool paused = false;
        double cur = 0.0, tot = 0.0;
        will_draw = Q1_CL_GetDemoBarInfo(&p, &paused, &s, &cur, &tot);
    } else if (cls.demo.playback && cls.demo.file_size && !cls.demo.compat) {
        will_draw = true;
    }
    if (!will_draw)
        return 0;
    float sc = (scr.hud_scale > 0.01f) ? scr.hud_scale : 1.0f;
    return max(CONCHAR_HEIGHT, Q_rint((float)CONCHAR_HEIGHT / sc));
}

void SCR_DemoBar_MouseMove(int x, int y)
{
    scr_demobar_ui.mouse_x = x;
    scr_demobar_ui.mouse_y = y;

    if (scr_demobar_ui.dragging && scr_demobar_ui.active && scr_demobar_ui.track_w > 0) {
        float pct = ((float)(x - scr_demobar_ui.track_x) / (float)scr_demobar_ui.track_w) * 100.0f;
        if (Com_GameUsesQ1Runtime()) {
            Q1_CL_DemoSeekPercent(pct);
        } else {
            CL_DemoSeekPercent(pct);
        }
    }
}

bool SCR_DemoBar_KeyEvent(int key, bool down)
{
    if (!scr_demobar_ui.active || !scr_demobar || !scr_demobar->integer) {
        scr_demobar_ui.dragging = false;
        return false;
    }

    if (key == K_MOUSE1 && !down) {
        if (scr_demobar_ui.dragging) {
            scr_demobar_ui.dragging = false;
            return true;
        }
        return false;
    }

    int mx = scr_demobar_ui.mouse_x;
    int my = scr_demobar_ui.mouse_y;
    bool in_bar = (my >= scr_demobar_ui.bar_y && my < scr_demobar_ui.bar_y + scr_demobar_ui.bar_h);
    if (!in_bar)
        return false;

    if (!down)
        return true;

    if (key == K_MWHEELUP) {
        Cbuf_AddText(&cmd_buffer, "demo_ff 5\n");
        return true;
    }
    if (key == K_MWHEELDOWN) {
        Cbuf_AddText(&cmd_buffer, "demo_rewind 5\n");
        return true;
    }
    if (key != K_MOUSE1)
        return false;

    if (mx >= scr_demobar_ui.btn_rw_x && mx < scr_demobar_ui.btn_rw_x + scr_demobar_ui.btn_rw_w) {
        Cbuf_AddText(&cmd_buffer, "demo_rewind 5\n");
        return true;
    }
    if (mx >= scr_demobar_ui.btn_pause_x && mx < scr_demobar_ui.btn_pause_x + scr_demobar_ui.btn_pause_w) {
        Cbuf_AddText(&cmd_buffer, "demo_pause\n");
        return true;
    }
    if (mx >= scr_demobar_ui.btn_step_x && mx < scr_demobar_ui.btn_step_x + scr_demobar_ui.btn_step_w) {
        Cbuf_AddText(&cmd_buffer, "demo_step 1\n");
        return true;
    }
    if (mx >= scr_demobar_ui.btn_ff_x && mx < scr_demobar_ui.btn_ff_x + scr_demobar_ui.btn_ff_w) {
        Cbuf_AddText(&cmd_buffer, "demo_ff 5\n");
        return true;
    }
    if (mx >= scr_demobar_ui.btn_speed_x && mx < scr_demobar_ui.btn_speed_x + scr_demobar_ui.btn_speed_w) {
        Cbuf_AddText(&cmd_buffer, "demo_speed faster\n");
        return true;
    }
    if (scr_demobar_ui.track_w > 0 &&
        mx >= scr_demobar_ui.track_x && mx < scr_demobar_ui.track_x + scr_demobar_ui.track_w) {
        float pct = ((float)(mx - scr_demobar_ui.track_x) / (float)scr_demobar_ui.track_w) * 100.0f;
        scr_demobar_ui.dragging = true;
        if (Com_GameUsesQ1Runtime()) {
            Q1_CL_DemoSeekPercent(pct);
        } else {
            CL_DemoSeekPercent(pct);
        }
        return true;
    }
    return false;
}

/* Optional keyboard shortcuts during Q1/Q2 demo playback (0-9 seek 0%-90%,
 * ','/'.' single-frame step, Home/End, '['/']' speed, Space pause; #95).
 * Strictly respects user keybindings: caller only invokes for unbound keys. */
bool SCR_DemoBar_HandleShortcutKey(int key)
{
    static cvar_t *sc = NULL;
    if (!sc) sc = Cvar_FindVar("cl_demo_shortcuts");
    if (sc && !sc->integer) {
        return false;
    }

    const bool is_q1 = Com_GameUsesQ1Runtime();
    if (key >= '0' && key <= '9') {
        float pct = (float)(key - '0') * 10.0f;
        if (is_q1) Q1_CL_DemoSeekPercent(pct);
        else       CL_DemoSeekPercent(pct);
        return true;
    }
    if (key == ',') {
        if (is_q1) Q1_CL_DemoStep(-1);
        else       CL_DemoStep(-1);
        return true;
    }
    if (key == '.') {
        if (is_q1) Q1_CL_DemoStep(1);
        else       CL_DemoStep(1);
        return true;
    }
    if (key == K_HOME) {
        if (is_q1) Q1_CL_DemoSeekPercent(0.0f);
        else       CL_DemoSeekPercent(0.0f);
        return true;
    }
    if (key == K_END) {
        if (is_q1) Q1_CL_DemoSeekPercent(99.0f);
        else       CL_DemoSeekPercent(99.0f);
        return true;
    }
    if (key == K_SPACE) {
        Cbuf_AddText(&cmd_buffer, "demo_pause\n");
        return true;
    }
    if (key == '[') {
        Cbuf_AddText(&cmd_buffer, "demo_speed slower\n");
        return true;
    }
    if (key == ']') {
        Cbuf_AddText(&cmd_buffer, "demo_speed faster\n");
        return true;
    }
    return false;
}

static void draw_progress_bar(float progress, bool paused, int framenum)
{
    char buffer[64];
    char speed_buf[16];
    int x, w, h;
    int bar_y, bar_h;
    int scaled_w, scaled_y;
    int fps = BASE_FRAMERATE;
    static cvar_t *ts = NULL;
    if (!ts) ts = Cvar_FindVar("timescale");
    float speed = (ts && isfinite(ts->value) && ts->value > 0.0f) ? ts->value : 1.0f;
    float inv_scale = scr.hud_scale > 0.0f ? (1.0f / scr.hud_scale) : 1.0f;
    size_t len;

    if (cl.frametime.time > 0) {
        int hz = 1000 / cl.frametime.time;
        if (hz >= 1 && hz <= 1000)
            fps = hz;
    }

    progress = Q_clipf(progress, 0.0f, 1.0f);
    bar_h = Q_rint(CONCHAR_HEIGHT / scr.hud_scale);
    scr.hud_height -= bar_h;
    bar_y = scr.hud_height;

    w = Q_rint(scr.hud_width * progress);
    R_DrawFill8(0, bar_y, w, bar_h, 4);
    R_DrawFill8(w, bar_y, scr.hud_width - w, bar_h, 0);
    CL_CompMP_DrawDemoBookmarks(0, bar_y, scr.hud_width, bar_h);

    R_SetScale(scr.hud_scale);

    scaled_w = Q_rint(scr.hud_width * scr.hud_scale);
    scaled_y = Q_rint(bar_y * scr.hud_scale);
    h = scaled_y;

    // Transport buttons on the left (scaled coordinates): [<<][||][>|][>>][1.0x]
    const char *btn_rw = "<< ";
    const char *btn_pp = paused ? "> " : "|| ";
    const char *btn_st = ">| ";
    const char *btn_ff = ">> ";
    Q_scnprintf(speed_buf, sizeof(speed_buf), "%.2gx", speed);

    int cx = 2;
    scr_demobar_ui.active = true;
    scr_demobar_ui.bar_y = bar_y;
    scr_demobar_ui.bar_h = bar_h;

    scr_demobar_ui.btn_rw_x = Q_rint(cx * inv_scale);
    scr_demobar_ui.btn_rw_w = Q_rint((int)strlen(btn_rw) * CONCHAR_WIDTH * inv_scale);
    R_DrawString(cx, h, 0, MAX_STRING_CHARS, btn_rw, COLOR_WHITE, scr.font_pic);
    cx += (int)strlen(btn_rw) * CONCHAR_WIDTH;

    scr_demobar_ui.btn_pause_x = Q_rint(cx * inv_scale);
    scr_demobar_ui.btn_pause_w = Q_rint((int)strlen(btn_pp) * CONCHAR_WIDTH * inv_scale);
    R_DrawString(cx, h, 0, MAX_STRING_CHARS, btn_pp, paused ? COLOR_YELLOW : COLOR_WHITE, scr.font_pic);
    cx += (int)strlen(btn_pp) * CONCHAR_WIDTH;

    scr_demobar_ui.btn_step_x = Q_rint(cx * inv_scale);
    scr_demobar_ui.btn_step_w = Q_rint((int)strlen(btn_st) * CONCHAR_WIDTH * inv_scale);
    R_DrawString(cx, h, 0, MAX_STRING_CHARS, btn_st, COLOR_WHITE, scr.font_pic);
    cx += (int)strlen(btn_st) * CONCHAR_WIDTH;

    scr_demobar_ui.btn_ff_x = Q_rint(cx * inv_scale);
    scr_demobar_ui.btn_ff_w = Q_rint((int)strlen(btn_ff) * CONCHAR_WIDTH * inv_scale);
    R_DrawString(cx, h, 0, MAX_STRING_CHARS, btn_ff, COLOR_WHITE, scr.font_pic);
    cx += (int)strlen(btn_ff) * CONCHAR_WIDTH;

    scr_demobar_ui.btn_speed_x = Q_rint(cx * inv_scale);
    scr_demobar_ui.btn_speed_w = Q_rint((int)strlen(speed_buf) * CONCHAR_WIDTH * inv_scale);
    R_DrawString(cx, h, 0, MAX_STRING_CHARS, speed_buf,
                 fabsf(speed - 1.0f) > 0.01f ? COLOR_CYAN : COLOR_WHITE, scr.font_pic);
    cx += ((int)strlen(speed_buf) + 1) * CONCHAR_WIDTH;

    scr_demobar_ui.track_x = Q_rint(cx * inv_scale);
    scr_demobar_ui.track_w = scr.hud_width - scr_demobar_ui.track_x;
    if (scr_demobar_ui.track_w < 16) {
        scr_demobar_ui.track_x = 0;
        scr_demobar_ui.track_w = scr.hud_width;
    }

    if (scr_demobar->integer > 1) {
        int sec = framenum / fps;
        int min = sec / 60;
        sec %= 60;
        if (progress > 0.02f && framenum > 0) {
            int est_total = (int)Q_rint((float)framenum / progress) / fps;
            len = Q_scnprintf(buffer, sizeof(buffer), "%d:%02d.%d / ~%d:%02d (%.0f%%)",
                              min, sec, (framenum % fps) * 10 / fps,
                              est_total / 60, est_total % 60, progress * 100.0f);
        } else {
            len = Q_scnprintf(buffer, sizeof(buffer), "%d:%02d.%d (%.0f%%)",
                              min, sec, (framenum % fps) * 10 / fps, progress * 100.0f);
        }
    } else {
        len = Q_scnprintf(buffer, sizeof(buffer), "%.0f%%", progress * 100.0f);
    }

    x = (scaled_w - (int)len * CONCHAR_WIDTH) / 2;
    if (x < cx)
        x = cx;
    R_DrawString(x, h, 0, MAX_STRING_CHARS, buffer, COLOR_WHITE, scr.font_pic);

    if (paused) {
        SCR_DrawString(scaled_w, h, UI_RIGHT, COLOR_YELLOW, "[PAUSED]");
    }

    R_SetScale(1.0f);
}

static void SCR_DrawDemo(void)
{
#if USE_MVD_CLIENT
    float progress;
    bool paused;
    int framenum;
#endif

    scr_demobar_ui.active = false;

    if (!scr_demobar->integer) {
        scr_demobar_ui.dragging = false;
        return;
    }

    if (Com_GameUsesQ1Runtime()) {
        float q1_prog = 0.0f, q1_spd = 1.0f;
        bool q1_paused = false;
        double q1_cur = 0.0, q1_tot = 0.0;
        if (Q1_CL_GetDemoBarInfo(&q1_prog, &q1_paused, &q1_spd, &q1_cur, &q1_tot)) {
            int fake_frames = (int)(q1_cur * (double)BASE_FRAMERATE);
            draw_progress_bar(q1_prog, q1_paused, fake_frames);
        }
        return;
    }

    if (cls.demo.playback) {
        if (cls.demo.file_size && !cls.demo.compat) {
            draw_progress_bar(
                cls.demo.file_progress,
                (sv_paused && sv_paused->integer) || (cl_paused && cl_paused->integer),
                cls.demo.frames_read);
        }
        return;
    }

#if USE_MVD_CLIENT
    if (sv_running->integer != ss_broadcast) {
        return;
    }

    if (!MVD_GetDemoStatus(&progress, &paused, &framenum)) {
        return;
    }

    if ((sv_paused && sv_paused->integer) || (cl_paused && cl_paused->integer)) {
        paused = true;
    }

    draw_progress_bar(progress, paused, framenum);
#endif
}

/*
===============================================================================

LAGOMETER

===============================================================================
*/

#define LAG_WIDTH   48
#define LAG_HEIGHT  48

#define LAG_WARN_BIT    BIT(30)
#define LAG_CRIT_BIT    BIT(31)

#define LAG_BASE    0xD5
#define LAG_WARN    0xDC
#define LAG_CRIT    0xF2

static struct {
    unsigned samples[LAG_WIDTH];
    unsigned head;
} lag;

void SCR_LagClear(void)
{
    lag.head = 0;
}

void SCR_LagSample(void)
{
    int i = cls.netchan.incoming_acknowledged & CMD_MASK;
    client_history_t *h = &cl.history[i];
    unsigned ping;

    h->rcvd = cls.realtime;
    if (!h->cmdNumber || h->rcvd < h->sent) {
        return;
    }

    ping = h->rcvd - h->sent;
    for (i = 0; i < cls.netchan.dropped; i++) {
        lag.samples[lag.head % LAG_WIDTH] = ping | LAG_CRIT_BIT;
        lag.head++;
    }

    if (cl.frameflags & FF_SUPPRESSED) {
        ping |= LAG_WARN_BIT;
    }
    lag.samples[lag.head % LAG_WIDTH] = ping;
    lag.head++;
}

static void SCR_LagDraw(int x, int y)
{
    int i, j, v, c, v_min, v_max, v_range;

    v_min = Cvar_ClampInteger(scr_lag_min, 0, LAG_HEIGHT * 10);
    v_max = Cvar_ClampInteger(scr_lag_max, 0, LAG_HEIGHT * 10);

    v_range = v_max - v_min;
    if (v_range < 1)
        return;

    for (i = 0; i < LAG_WIDTH; i++) {
        j = lag.head - i - 1;
        if (j < 0) {
            break;
        }

        v = lag.samples[j % LAG_WIDTH];

        if (v & LAG_CRIT_BIT) {
            c = LAG_CRIT;
        } else if (v & LAG_WARN_BIT) {
            c = LAG_WARN;
        } else {
            c = LAG_BASE;
        }

        v &= ~(LAG_WARN_BIT | LAG_CRIT_BIT);
        v = Q_clip((v - v_min) * LAG_HEIGHT / v_range, 0, LAG_HEIGHT);

        R_DrawFill8(x + LAG_WIDTH - i - 1, y + LAG_HEIGHT - v, 1, v, c);
    }
}

static void SCR_DrawNet(color_t base_color)
{
    int x = scr_lag_x->integer;
    int y = scr_lag_y->integer;
    fntech2_hud_clearance_t hud_cl;
    UI_Modern_GetHudClearance(&hud_cl);
    int wb_left = 0, wb_right = 0, wb_bottom = 0;
    CL_WeaponBar_GetReservedEdges(&wb_left, &wb_right, &wb_bottom);
    (void)wb_left;

    vrect_t rect = scr_active_hud_rect;
    if (rect.width <= 0 || rect.height <= 0) {
        rect.x = 0;
        rect.y = 0;
        rect.width = scr.hud_width;
        rect.height = scr.hud_height;
    }
    int safe_x = max(hud_cl.safe_pad_x, Q_rint((float)rect.width * SCR_GetSafeZoneFrac()));
    int safe_y = max(hud_cl.safe_pad_y, Q_rint((float)rect.height * SCR_GetSafeZoneFrac()));

    if (x < 0) {
        x += rect.x + rect.width - safe_x - wb_right - LAG_WIDTH + 1;
    }
    if (y < 0) {
        int lift = max(hud_cl.modern_hud_active ? hud_cl.bottom_right_h : 0, wb_bottom);
        if (lift > 0)
            lift += 6;
        y += rect.y + rect.height - safe_y - lift - LAG_HEIGHT + 1;
    }
    x = Q_clip(x, 0, max(0, scr.hud_width - LAG_WIDTH));
    y = Q_clip(y, 0, max(0, scr.hud_height - LAG_HEIGHT));

    // draw ping graph
    if (scr_lag_draw->integer) {
        if (scr_lag_draw->integer > 1) {
            R_DrawFill8(x, y, LAG_WIDTH, LAG_HEIGHT, 4);
        }
        SCR_LagDraw(x, y);
    }

    // draw phone jack
    if (cls.netchan.outgoing_sequence - cls.netchan.incoming_acknowledged >= CMD_BACKUP) {
        if ((cls.realtime >> 8) & 3) {
            R_DrawStretchPic(x, y, LAG_WIDTH, LAG_HEIGHT, base_color, scr.net_pic);
        }
    }
}


/*
===============================================================================

DRAW OBJECTS

===============================================================================
*/

typedef struct {
    list_t          entry;
    int             x, y;
    cvar_t          *cvar;
    cmd_macro_t     *macro;
    int             flags;
    color_t         color;
} drawobj_t;

#define FOR_EACH_DRAWOBJ(obj) \
    LIST_FOR_EACH(drawobj_t, obj, &scr_objects, entry)
#define FOR_EACH_DRAWOBJ_SAFE(obj, next) \
    LIST_FOR_EACH_SAFE(drawobj_t, obj, next, &scr_objects, entry)

static LIST_DECL(scr_objects);

static void SCR_Color_g(genctx_t *ctx)
{
    int color;

    for (color = 0; color < COLOR_INDEX_COUNT; color++)
        Prompt_AddMatch(ctx, colorNames[color]);
}

static void SCR_Draw_c(genctx_t *ctx, int argnum)
{
    if (argnum == 1) {
        Cvar_Variable_g(ctx);
        Cmd_Macro_g(ctx);
    } else if (argnum == 4) {
        SCR_Color_g(ctx);
    }
}

// draw cl_fps -1 80
static void SCR_Draw_f(void)
{
    int x, y;
    const char *s, *c;
    drawobj_t *obj;
    cmd_macro_t *macro;
    cvar_t *cvar;
    color_t color;
    int flags;
    int argc = Cmd_Argc();

    if (argc == 1) {
        if (LIST_EMPTY(&scr_objects)) {
            Com_Printf("No draw strings registered.\n");
            return;
        }
        Com_Printf("Name               X    Y\n"
                   "--------------- ---- ----\n");
        FOR_EACH_DRAWOBJ(obj) {
            s = obj->macro ? obj->macro->name : obj->cvar->name;
            Com_Printf("%-15s %4d %4d\n", s, obj->x, obj->y);
        }
        return;
    }

    if (argc < 4) {
        Com_Printf("Usage: %s <name> <x> <y> [color]\n", Cmd_Argv(0));
        return;
    }

    color = COLOR_BLACK;
    flags = UI_IGNORECOLOR;

    s = Cmd_Argv(1);
    x = Q_atoi(Cmd_Argv(2));
    y = Q_atoi(Cmd_Argv(3));

    if (x < 0) {
        flags |= UI_RIGHT;
    }

    if (argc > 4) {
        c = Cmd_Argv(4);
        if (!strcmp(c, "alt")) {
            flags |= UI_ALTCOLOR;
        } else if (strcmp(c, "none")) {
            if (!SCR_ParseColor(c, &color)) {
                Com_Printf("Unknown color '%s'\n", c);
                return;
            }
            flags &= ~UI_IGNORECOLOR;
        }
    }

    cvar = NULL;
    macro = Cmd_FindMacro(s);
    if (!macro) {
        cvar = Cvar_WeakGet(s);
    }

    FOR_EACH_DRAWOBJ(obj) {
        if (obj->macro == macro && obj->cvar == cvar) {
            obj->x = x;
            obj->y = y;
            obj->flags = flags;
            obj->color.u32 = color.u32;
            return;
        }
    }

    obj = Z_Malloc(sizeof(*obj));
    obj->x = x;
    obj->y = y;
    obj->cvar = cvar;
    obj->macro = macro;
    obj->flags = flags;
    obj->color.u32 = color.u32;

    List_Append(&scr_objects, &obj->entry);
}

static void SCR_Draw_g(genctx_t *ctx)
{
    drawobj_t *obj;
    const char *s;

    if (LIST_EMPTY(&scr_objects)) {
        return;
    }

    Prompt_AddMatch(ctx, "all");

    FOR_EACH_DRAWOBJ(obj) {
        s = obj->macro ? obj->macro->name : obj->cvar->name;
        Prompt_AddMatch(ctx, s);
    }
}

static void SCR_UnDraw_c(genctx_t *ctx, int argnum)
{
    if (argnum == 1) {
        SCR_Draw_g(ctx);
    }
}

static void SCR_UnDraw_f(void)
{
    char *s;
    drawobj_t *obj, *next;
    cmd_macro_t *macro;
    cvar_t *cvar;

    if (Cmd_Argc() != 2) {
        Com_Printf("Usage: %s <name>\n", Cmd_Argv(0));
        return;
    }

    if (LIST_EMPTY(&scr_objects)) {
        Com_Printf("No draw strings registered.\n");
        return;
    }

    s = Cmd_Argv(1);
    if (!strcmp(s, "all")) {
        FOR_EACH_DRAWOBJ_SAFE(obj, next) {
            Z_Free(obj);
        }
        List_Init(&scr_objects);
        Com_Printf("Deleted all draw strings.\n");
        return;
    }

    cvar = NULL;
    macro = Cmd_FindMacro(s);
    if (!macro) {
        cvar = Cvar_WeakGet(s);
    }

    FOR_EACH_DRAWOBJ_SAFE(obj, next) {
        if (obj->macro == macro && obj->cvar == cvar) {
            List_Remove(&obj->entry);
            Z_Free(obj);
            return;
        }
    }

    Com_Printf("Draw string '%s' not found.\n", s);
}

static void SCR_DrawObjects(color_t base_color)
{
    char buffer[MAX_QPATH];
    int x, y;
    drawobj_t *obj;

    FOR_EACH_DRAWOBJ(obj) {
        x = obj->x;
        y = obj->y;
        if (x < 0) {
            x += scr.hud_width + 1;
        }
        if (y < 0) {
            y += scr.hud_height - CONCHAR_HEIGHT + 1;
        }

        color_t color = base_color;

        if (!(obj->flags & UI_IGNORECOLOR)) {
            color = obj->color;
        }

        if (obj->macro) {
            obj->macro->function(buffer, sizeof(buffer));
            SCR_DrawString(x, y, obj->flags, color, buffer);
        } else {
            SCR_DrawString(x, y, obj->flags, color, obj->cvar->string);
        }   
    }
}

/*
===============================================================================

CHAT HUD

===============================================================================
*/

#define MAX_CHAT_TEXT       150
#define MAX_CHAT_LINES      32
#define CHAT_LINE_MASK      (MAX_CHAT_LINES - 1)

typedef struct {
    char        text[MAX_CHAT_TEXT];
    unsigned    time;
} chatline_t;

static chatline_t   scr_chatlines[MAX_CHAT_LINES];
static unsigned     scr_chathead;

void SCR_ClearChatHUD_f(void)
{
    memset(scr_chatlines, 0, sizeof(scr_chatlines));
    scr_chathead = 0;
}

void SCR_AddToChatHUD(const char *text)
{
    chatline_t *line;
    char *p;

    line = &scr_chatlines[scr_chathead++ & CHAT_LINE_MASK];
    Q_strlcpy(line->text, text, sizeof(line->text));
    line->time = cls.realtime;

    p = strrchr(line->text, '\n');
    if (p)
        *p = 0;

    Con_HudChat_Push(CON_HUD_CHAT_MSG, line->text);
}

static void SCR_DrawChatHUD(color_t base_color)
{
    int x, y, i, lines, flags, step;
    float alpha;
    chatline_t *line;

    if (scr_chathud->integer == 0)
        return;

    fntech2_hud_clearance_t hud_cl;
    UI_Modern_GetHudClearance(&hud_cl);
    if (hud_cl.modern_owns_chat)
        return;
    int wb_left = 0, wb_right = 0, wb_bottom = 0;
    CL_WeaponBar_GetReservedEdges(&wb_left, &wb_right, &wb_bottom);

    int safe_x = max(hud_cl.safe_pad_x, Q_rint((float)scr_active_hud_rect.width * SCR_GetSafeZoneFrac()));
    int safe_y = max(hud_cl.safe_pad_y, Q_rint((float)scr_active_hud_rect.height * SCR_GetSafeZoneFrac()));

    x = scr_chathud_x->integer;
    y = scr_chathud_y->integer;

    if (scr_chathud->integer == 2)
        flags = UI_ALTCOLOR;
    else
        flags = 0;

    bool left_side = (x >= 0);
    if (x < 0) {
        x += scr_active_hud_rect.x + scr_active_hud_rect.width - safe_x - wb_right + 1;
        flags |= UI_RIGHT;
    } else {
        x += scr_active_hud_rect.x + safe_x + wb_left;
        flags |= UI_LEFT;
    }

    if (y < 0) {
        int base_y = scr.hud_height - safe_y - CONCHAR_HEIGHT + 1;
        int want_y = base_y + y;
        static cvar_t *cv_mstats = NULL;
        if (!cv_mstats)
            cv_mstats = Cvar_FindVar("scr_match_stats");
        int mstats_h = (left_side && cv_mstats && cv_mstats->integer) ? 20 : 0;
        int edge_h = max(wb_bottom, left_side ? hud_cl.bottom_left_h : hud_cl.bottom_right_h) + mstats_h;
        if (edge_h > 0) {
            int max_y = base_y - edge_h - 6;
            if (want_y > max_y)
                want_y = max_y;
        }
        y = max(CONCHAR_HEIGHT, want_y);
        step = -CONCHAR_HEIGHT;
    } else {
        y += scr_active_hud_rect.y + safe_y;
        step = CONCHAR_HEIGHT;
    }

    lines = scr_chathud_lines->integer;
    if (lines > scr_chathead)
        lines = scr_chathead;

    for (i = 0; i < lines; i++) {
        line = &scr_chatlines[(scr_chathead - i - 1) & CHAT_LINE_MASK];

        if (scr_chathud_time->integer) {
            alpha = SCR_FadeAlpha(line->time, scr_chathud_time->integer, 1000);
            if (!alpha)
                break;

            color_t color = base_color;
            color.a *= alpha;

            SCR_DrawString(x, y, flags, color, line->text);
        } else {
            SCR_DrawString(x, y, flags, base_color, line->text);
        }

        y += step;
    }
}

/*
===============================================================================

DEBUG STUFF

===============================================================================
*/

static void SCR_DrawTurtle(color_t base_color)
{
    int x, y;

    if (scr_showturtle->integer <= 0)
        return;

    if (!cl.frameflags)
        return;

    x = CONCHAR_WIDTH;
    y = scr.hud_height - 11 * CONCHAR_HEIGHT;

#define DF(f) \
    if (cl.frameflags & FF_##f) { \
        SCR_DrawString(x, y, UI_ALTCOLOR, base_color, #f); \
        y += CONCHAR_HEIGHT; \
    }

    if (scr_showturtle->integer > 1) {
        DF(SUPPRESSED)
    }
    DF(CLIENTPRED)
    if (scr_showturtle->integer > 1) {
        DF(CLIENTDROP)
        DF(SERVERDROP)
    }
    DF(BADFRAME)
    DF(OLDFRAME)
    DF(OLDENT)
    DF(NODELTA)

#undef DF
}

#if USE_DEBUG

static void SCR_DrawDebugStats(void)
{
    char buffer[MAX_QPATH];
    int i, j;
    int x, y;

    j = scr_showstats->integer;
    if (j <= 0)
        return;

    if (j > cl.max_stats)
        j = cl.max_stats;

    x = CONCHAR_WIDTH;
    y = (scr.hud_height - j * CONCHAR_HEIGHT) / 2;
    for (i = 0; i < j; i++) {
        Q_snprintf(buffer, sizeof(buffer), "%2d: %d", i, cl.frame.ps.stats[i]);
        color_t color = COLOR_WHITE;
        if (cl.oldframe.ps.stats[i] != cl.frame.ps.stats[i]) {
            color = COLOR_RED;
        }
        R_DrawString(x, y, 0, MAX_STRING_CHARS, buffer, color, scr.font_pic);
        y += CONCHAR_HEIGHT;
    }
}

static void SCR_DrawDebugPmove(void)
{
    static const char * const types[] = {
        "NORMAL", "SPECTATOR", "DEAD", "GIB", "FREEZE"
    };
    static const char * const flags[] = {
        "DUCKED", "JUMP_HELD", "ON_GROUND",
        "TIME_WATERJUMP", "TIME_LAND", "TIME_TELEPORT",
        "NO_PREDICTION", "TELEPORT_BIT"
    };
    unsigned i, j;
    int x, y;

    if (!scr_showpmove->integer)
        return;

    x = CONCHAR_WIDTH;
    y = (scr.hud_height - 2 * CONCHAR_HEIGHT) / 2;

    i = cl.frame.ps.pmove.pm_type;
    if (i > PM_FREEZE)
        i = PM_FREEZE;

    R_DrawString(x, y, 0, MAX_STRING_CHARS, types[i], COLOR_WHITE, scr.font_pic);
    y += CONCHAR_HEIGHT;

    j = cl.frame.ps.pmove.pm_flags;
    for (i = 0; i < 8; i++) {
        if (j & (1 << i)) {
            x = R_DrawString(x, y, 0, MAX_STRING_CHARS, flags[i], COLOR_WHITE, scr.font_pic);
            x += CONCHAR_WIDTH;
        }
    }
}

#endif

//============================================================================

// Sets scr_vrect, the coordinates of the rendered window
static void SCR_CalcVrect(void)
{
    int     size;

    // bound viewsize
    size = Cvar_ClampInteger(scr_viewsize, 40, 100);

    scr.vrect.width = scr.hud_width * size / 100;
    scr.vrect.height = scr.hud_height * size / 100;

    scr.vrect.x = (scr.hud_width - scr.vrect.width) / 2;
    scr.vrect.y = (scr.hud_height - scr.vrect.height) / 2;
}

/*
=================
SCR_SizeUp_f

Keybinding command
=================
*/
static void SCR_SizeUp_f(void)
{
    int max_vs = Com_GameUsesQ1Runtime() ? 120 : 100;
    int next = min(scr_viewsize->integer + 10, max_vs);
    Cvar_SetInteger(scr_viewsize, next, FROM_CONSOLE);
}

/*
=================
SCR_SizeDown_f

Keybinding command
=================
*/
static void SCR_SizeDown_f(void)
{
    int min_vs = Com_GameUsesQ1Runtime() ? 30 : 40;
    int next = max(scr_viewsize->integer - 10, min_vs);
    Cvar_SetInteger(scr_viewsize, next, FROM_CONSOLE);
}

/*
=================
SCR_Sky_f

Set a specific sky and rotation speed. If empty sky name is provided, falls
back to server defaults.
=================
*/
static void SCR_Sky_f(void)
{
    char    *name;
    float   rotate;
    vec3_t  axis;
    int     argc = Cmd_Argc();

    if (argc < 2) {
        Com_Printf("Usage: sky <basename> [rotate] [axis x y z]\n");
        return;
    }

    if (cls.state != ca_active) {
        Com_Printf("No map loaded.\n");
        return;
    }

    name = Cmd_Argv(1);
    if (!*name) {
        CL_SetSky();
        return;
    }

    if (argc > 2)
        rotate = Q_atof(Cmd_Argv(2));
    else
        rotate = 0;

    if (argc == 6) {
        axis[0] = Q_atof(Cmd_Argv(3));
        axis[1] = Q_atof(Cmd_Argv(4));
        axis[2] = Q_atof(Cmd_Argv(5));
    } else
        VectorSet(axis, 0, 0, 1);
    
    R_SetSky(name, rotate, true, axis);
}

/*
================
SCR_TimeRefresh_f
================
*/
static void SCR_TimeRefresh_f(void)
{
    int     i;
    unsigned    start, stop;
    float       time;

    if (cls.state != ca_active) {
        Com_Printf("No map loaded.\n");
        return;
    }

    start = Sys_Milliseconds();

    cl.refdef.frametime = 0.0f;
    if (Cmd_Argc() == 2) {
        // run without page flipping
        R_BeginFrame();
        for (i = 0; i < 128; i++) {
            cl.refdef.viewangles[1] = i / 128.0f * 360.0f;
            R_RenderFrame(&cl.refdef);
        }
        R_EndFrame();
    } else {
        for (i = 0; i < 128; i++) {
            cl.refdef.viewangles[1] = i / 128.0f * 360.0f;

            R_BeginFrame();
            R_RenderFrame(&cl.refdef);
            R_EndFrame();
        }
    }

    stop = Sys_Milliseconds();
    time = (stop - start) * 0.001f;
    Com_Printf("%f seconds (%f fps)\n", time, 128.0f / time);
}


//============================================================================

static float SCR_CrosshairBaseScale(int w, int h)
{
    int max_dim = max(w, h);
    if (max_dim <= 0)
        return 1.0f;

    if (Com_GameIsBlendo()) {
        /* Blendo ships 16x16 pics/ch1.tga and uses crosshair_scale 0.5 in
         * retail kmq2config.cfg so the center dot renders at 8x8 virtual units. */
        return (max_dim > 8) ? (8.0f / (float)max_dim) : 1.0f;
    }

    if (Com_GameIsHeretic2()) {
        /* Heretic II sprites/fx/crosshair_0..2.m8 are 32x32 additive sprites
         * spanning nearly the full canvas; normalize to 16 virtual units
         * (32x32 physical px = 1:1 native texels at 720p/1080p). */
        return (max_dim > 16) ? (16.0f / (float)max_dim) : 1.0f;
    }

    /* Normalize high-resolution crosshair assets (Q2RE 64x64 ch1..ch19 PNGs
     * alongside 32x32 ch6/ch20..ch29, Paintball 2 128x128 ch4/ch9, or HD
     * crosshair packs) into 32-unit virtual HUD space while preserving classic
     * 8x8 / 16x16 / 32x32 assets at their native virtual size. */
    if (max_dim > 32)
        return 32.0f / (float)max_dim;

    return 1.0f;
}

static float SCR_HitMarkerBaseScale(int w, int h)
{
    int max_dim = max(w, h);
    if (max_dim > 24)
        return 24.0f / (float)max_dim;
    return 1.0f;
}

static float SCR_DamageDisplayBaseScale(int w, int h)
{
    int max_dim = max(w, h);
    if (max_dim > 48)
        return 48.0f / (float)max_dim;
    return 1.0f;
}

static void ch_scale_changed(cvar_t *self)
{
    int w, h;
    float scale;

    scale = Cvar_ClampValue(self, 0.1f, 9.0f);

    // prescale
    if (scr.crosshair_pic) {
        w = h = 0;
        R_GetPicSize(&w, &h, scr.crosshair_pic);
        if (w > 0 && h > 0) {
            float base = SCR_CrosshairBaseScale(w, h);
            scr.crosshair_width = max(1, Q_rint((float)w * base * scale));
            scr.crosshair_height = max(1, Q_rint((float)h * base * scale));
        } else {
            scr.crosshair_width = 0;
            scr.crosshair_height = 0;
        }
    } else {
        scr.crosshair_width = 0;
        scr.crosshair_height = 0;
    }

    if (scr.hit_marker_pic) {
        w = h = 0;
        R_GetPicSize(&w, &h, scr.hit_marker_pic);
        if (w > 0 && h > 0) {
            float base = SCR_HitMarkerBaseScale(w, h);
            scr.hit_marker_width = max(1, Q_rint((float)w * base * scale));
            scr.hit_marker_height = max(1, Q_rint((float)h * base * scale));
        } else {
            scr.hit_marker_width = 0;
            scr.hit_marker_height = 0;
        }
    } else {
        scr.hit_marker_width = 0;
        scr.hit_marker_height = 0;
    }
}

static void ch_color_changed(cvar_t *self)
{
    if (ch_health->integer) {
        SCR_SetCrosshairColor();
    } else {
        scr.crosshair_color.r = Cvar_ClampValue(ch_red, 0, 1) * 255;
        scr.crosshair_color.g = Cvar_ClampValue(ch_green, 0, 1) * 255;
        scr.crosshair_color.b = Cvar_ClampValue(ch_blue, 0, 1) * 255;
    }
    scr.crosshair_color.a = Cvar_ClampValue(ch_alpha, 0, 1) * 255;
}

static void scr_crosshair_changed(cvar_t *self)
{
    if (Com_GameIsSoF() || Com_GameIsAnachronox() || Com_GameIsUfoAI() || Com_GameUsesQ1Runtime()) {
        /* SoF draws its tactical reticle in HUD_DrawSoF; Q1/Q1RE/Hexen II draw
         * in Q1_CL_Draw2D; Anachronox and UFO:AI do not use Q2 crosshair pics. */
        scr.crosshair_pic = 0;
        ch_scale_changed(ch_scale);
        return;
    }
    if (self->integer > 0) {
        if (Com_GameIsDaikatana()) {
            scr.crosshair_pic = R_RegisterImage("crosshair/ch_center", IT_PIC, IF_PERMANENT | IF_OPTIONAL);
            if (!scr.crosshair_pic)
                scr.crosshair_pic = R_RegisterImage("ch1", IT_PIC, IF_PERMANENT | IF_OPTIONAL);
            ch_scale_changed(ch_scale);
            return;
        }
        if (Com_GameIsHeretic2()) {
            /* Heretic II Menus.cfg: 1=Cross (crosshair_0), 2=Circle (crosshair_1), 3=Symbol (crosshair_2). */
            int idx = self->integer - 1;
            if (idx < 0 || idx > 2)
                idx = 0;
            scr.crosshair_pic = R_RegisterImage(va("/sprites/fx/crosshair_%i.m8", idx), IT_PIC,
                                                IF_PERMANENT | IF_OPTIONAL);
            if (!scr.crosshair_pic && idx != 0)
                scr.crosshair_pic = R_RegisterImage("/sprites/fx/crosshair_0.m8", IT_PIC,
                                                    IF_PERMANENT | IF_OPTIONAL);
            ch_scale_changed(ch_scale);
            return;
        }
        int flags = IF_PERMANENT | ((Com_GameIsQ2Test() || Com_GameIsBlendo() || Com_GameIsAQtion() || Com_GameIsDDay() ||
                                     Com_GameIsPaintball2() || Com_GameIsKingpin() || Com_GameIsSiN()) ? IF_OPTIONAL : 0);
        scr.crosshair_pic = R_RegisterImage(va("ch%i", self->integer), IT_PIC, flags);
        if (!scr.crosshair_pic && (Com_GameIsBlendo() || Com_GameIsAQtion() || Com_GameIsDDay() ||
                                   Com_GameIsPaintball2() || Com_GameIsKingpin() || Com_GameIsSiN()) &&
            self->integer != 1)
            scr.crosshair_pic = R_RegisterImage("ch1", IT_PIC, flags);
        ch_scale_changed(ch_scale);
    } else {
        scr.crosshair_pic = 0;
        ch_scale_changed(ch_scale);
    }
}

void SCR_SetCrosshairColor(void)
{
    int health;

    if (!ch_health->integer) {
        return;
    }

    health = Com_GameIsSiN() ? cl.frame.ps.stats[SIN_STAT_HEALTH] : cl.frame.ps.stats[STAT_HEALTH];
    if (health <= 0) {
        VectorSet(scr.crosshair_color.u8, 0, 0, 0);
        return;
    }

    // red
    scr.crosshair_color.r = 255;

    // green
    if (health >= 66) {
        scr.crosshair_color.g = 255;
    } else if (health < 33) {
        scr.crosshair_color.g = 0;
    } else {
        scr.crosshair_color.g = (255 * (health - 33)) / 33;
    }

    // blue
    if (health >= 99) {
        scr.crosshair_color.b = 255;
    } else if (health < 66) {
        scr.crosshair_color.b = 0;
    } else {
        scr.crosshair_color.b = (255 * (health - 66)) / 33;
    }
}

void SCR_ModeChanged(void)
{
    IN_Activate();
    Con_CheckResize();
    UI_ModeChanged();
    if (Com_GameIsUfoAI()) {
        UFOAI_OnVideoModeChanged(r_config.width, r_config.height);
    }
    cls.disable_screen = 0;
    if (scr.initialized)
        scr.hud_scale = R_ClampScale(scr_scale);
}

static void scr_font_changed(cvar_t *self)
{
    scr.font_pic = R_RegisterFont(self->string);
    if (!scr.font_pic && strcmp(self->string, self->default_string)) {
        Cvar_Reset(self);
        scr.font_pic = R_RegisterFont(self->default_string);
    }
    if (!scr.font_pic) {
        scr.font_pic = R_RegisterFont("/fonts/default.tga");
    }
}

/*
==================
SCR_Clear
==================
*/
void SCR_Clear(void)
{
    memset(scr.damage_entries, 0, sizeof(scr.damage_entries));
    memset(scr.pois, 0, sizeof(scr.pois));
    scr_captured_centerprint[0] = '\0';
    scr_captured_centerprint_ms = 0;
}

/*
==================
SCR_RegisterMedia
==================
*/
void SCR_RegisterMedia(void)
{
    int     i;

    if (Com_GameIsUfoAI()) {
        scr.font_pic = R_RegisterFont("/fonts/default.tga");
        return;
    }

    if (Com_GameUsesQ1Runtime()) {
        Q1_CL_RegisterMedia();
        scr.font_pic = Q1_GetConcharsFont();
        if (!scr.font_pic) {
            scr.font_pic = R_RegisterFont("/fonts/default.tga");
        }
        return;
    }

    if (Com_GameIsHeretic2()) {
        scr.backtile_pic = R_RegisterImage("misc/backtile", IT_PIC, IF_PERMANENT | IF_REPEAT);
        scr.pause_pic = R_RegisterPic("misc/pause");
        scr.loading_pic = R_RegisterPic("misc/loading");
        scr.net_pic = R_RegisterPic("misc/net");
        scr_crosshair_changed(scr_crosshair);
        scr_font_changed(scr_font);
        H2_CL_RegisterMedia();
        return;
    }

    if (Com_GameIsDaikatana()) {
        scr.net_pic = R_RegisterImage("connect", IT_PIC, IF_PERMANENT | IF_OPTIONAL);
        scr.hit_marker_pic = 0;
        if (cgame && cgame->TouchPics)
            cgame->TouchPics();
        scr_crosshair_changed(scr_crosshair);
        scr_font_changed(scr_font);
        return;
    }

    if (Com_GameIsAnachronox()) {
        scr.loading_pic = R_RegisterImage("graphics/menu/loading1.tga", IT_PIC, IF_PERMANENT | IF_OPTIONAL);
        scr.pause_pic = 0;
        scr.net_pic = 0;
        scr.hit_marker_pic = 0;
        scr.crosshair_pic = 0;
        if (cgame && cgame->TouchPics)
            cgame->TouchPics();
        scr_font_changed(scr_font);
        return;
    }

    if (Com_GameIsSoF()) {
        scr.backtile_pic = R_RegisterImage("console/backtile", IT_PIC, IF_PERMANENT | IF_REPEAT | IF_OPTIONAL);
        scr.net_pic = R_RegisterImage("console/net", IT_PIC, IF_PERMANENT | IF_OPTIONAL);
        scr.font_pic = R_RegisterImage("/pics/console/conchars.m32", IT_FONT, IF_PERMANENT | IF_OPTIONAL);
        if (!scr.font_pic) {
            scr.font_pic = R_RegisterFont("/fonts/default.tga");
        }
        scr.crosshair_pic = 0;
        if (cgame && cgame->TouchPics)
            cgame->TouchPics();
        return;
    }

    if (Com_GameIsBlendo()) {
        /* Gravity Bone and Thirty Flights of Loving render custom Blendo HUDs
         * and loading cards and do not ship stock Quake II num_*, anum_*,
         * inventory, field_3, or damage_indicator pics. Register shared pics
         * optionally so startup logs stay free of spurious missing-asset noise. */
        memset(scr.sb_pics, 0, sizeof(scr.sb_pics));
        scr.inven_pic = 0;
        scr.field_pic = 0;
        scr.backtile_pic = R_RegisterImage("backtile", IT_PIC, IF_PERMANENT | IF_REPEAT | IF_OPTIONAL);
        scr.pause_pic = R_RegisterImage("pause", IT_PIC, IF_PERMANENT | IF_OPTIONAL);
        scr.loading_pic = R_RegisterImage("loading", IT_PIC, IF_PERMANENT | IF_OPTIONAL);
        scr.damage_display_pic = R_RegisterImage("damage_indicator", IT_PIC, IF_PERMANENT | IF_OPTIONAL);
        scr.damage_display_width = 0;
        scr.damage_display_height = 0;
        scr.net_pic = R_RegisterImage("net", IT_PIC, IF_PERMANENT | IF_OPTIONAL);
        scr.hit_marker_pic = R_RegisterImage("marker", IT_PIC, IF_PERMANENT | IF_OPTIONAL);
        scr_crosshair_changed(scr_crosshair);
        if (cgame && cgame->TouchPics)
            cgame->TouchPics();
        scr_font_changed(scr_font);
        CL_Wheel_Precache();
        return;
    }

    const bool custom_hud_pics = Com_GameIsPaintball2() || Com_GameIsSiN() || Com_GameIsKingpin();
    const int hud_pic_flags = IF_PERMANENT | (custom_hud_pics ? IF_OPTIONAL : 0);

    for (i = 0; i < STAT_MINUS; i++)
        scr.sb_pics[0][i] = R_RegisterImage(va("num_%d", i), IT_PIC, hud_pic_flags);
    scr.sb_pics[0][i] = R_RegisterImage("num_minus", IT_PIC, hud_pic_flags);

    for (i = 0; i < STAT_MINUS; i++)
        scr.sb_pics[1][i] = R_RegisterImage(va("anum_%d", i), IT_PIC, hud_pic_flags);
    scr.sb_pics[1][i] = R_RegisterImage("anum_minus", IT_PIC, hud_pic_flags);

    scr.inven_pic = R_RegisterImage("inventory", IT_PIC, hud_pic_flags);
    scr.field_pic = R_RegisterImage("field_3", IT_PIC, hud_pic_flags);
    scr.backtile_pic = R_RegisterImage("backtile", IT_PIC, hud_pic_flags | IF_REPEAT);
    scr.pause_pic = R_RegisterImage("pause", IT_PIC, hud_pic_flags);
    scr.loading_pic = R_RegisterImage("loading", IT_PIC, hud_pic_flags);

    scr.damage_display_pic = R_RegisterImage("damage_indicator", IT_PIC, IF_PERMANENT | IF_OPTIONAL);
    {
        int dw = 0, dh = 0;
        if (scr.damage_display_pic) {
            R_GetPicSize(&dw, &dh, scr.damage_display_pic);
            if (dw > 0 && dh > 0) {
                float dscale = SCR_DamageDisplayBaseScale(dw, dh);
                dw = max(1, Q_rint((float)dw * dscale));
                dh = max(1, Q_rint((float)dh * dscale));
            }
        }
        scr.damage_display_width = dw;
        scr.damage_display_height = dh;
    }

    scr.net_pic = R_RegisterImage("net", IT_PIC, hud_pic_flags);
    scr.hit_marker_pic = R_RegisterImage("marker", IT_PIC, IF_PERMANENT | IF_OPTIONAL);

    scr_crosshair_changed(scr_crosshair);

    if (Com_GameIsPaintball2())
        SCR_PB2_LoadCharColors();

    if (cgame && cgame->TouchPics)
        cgame->TouchPics();

    SCR_LoadKFont(&scr.kfont, "fonts/qconfont.kfont");

    scr_font_changed(scr_font);

    CL_Wheel_Precache();
}

static void scr_scale_changed(cvar_t *self)
{
    scr.hud_scale = R_ClampScale(self);
}


//============================================================================

typedef struct stat_reg_s stat_reg_t;

typedef struct stat_reg_s {
    char        name[MAX_QPATH];
    xcommand_t  cb;

    stat_reg_t  *next;
} stat_reg_t;

static const stat_reg_t *stat_active;
static stat_reg_t *stat_head;

struct {
    int x, y;
    int key_width, value_width;
    int key_id;
} stat_state;

void SCR_RegisterStat(const char *name, xcommand_t cb)
{
    stat_reg_t *reg = Z_TagMalloc(sizeof(stat_reg_t), TAG_CMD);
    reg->next = stat_head;
    Q_strlcpy(reg->name, name, sizeof(reg->name));
    reg->cb = cb;
    stat_head = reg;
}

void SCR_UnregisterStat(const char *name)
{
    stat_reg_t **rover = &stat_head;

    while (*rover) {
        if (!strcmp((*rover)->name, name)) {
            stat_reg_t *s = *rover;
            *rover = s->next;

            if (stat_active == s)
                stat_active = NULL;

            Z_Free(s);
            return;
        }

        rover = &(*rover)->next;
    }

    Com_EPrintf("can't unregister missing stat \"%s\"\n", name);
}

static void SCR_ToggleStat(const char *name)
{
    stat_reg_t *rover = stat_head;

    while (rover) {
        if (!strcmp(rover->name, name)) {
            if (stat_active == rover) {
                stat_active = NULL;
            } else {
                stat_active = rover;
            }
            return;
        }

        rover = rover->next;
    }
}

void SCR_StatTableSize(int key_width, int value_width)
{
    stat_state.key_width = key_width;
    stat_state.value_width = value_width;
}

#define STAT_MARGIN 1

void SCR_StatKeyValue(const char *key, const char *value)
{
    int c = (stat_state.key_id & 1) ? 24 : 0;
    R_DrawFill32(stat_state.x, stat_state.y, CONCHAR_WIDTH * (stat_state.key_width + stat_state.value_width) + (STAT_MARGIN * 2), CONCHAR_HEIGHT + (STAT_MARGIN * 2), COLOR_RGBA(c, c, c, 127));
    SCR_DrawString(stat_state.x + STAT_MARGIN, stat_state.y + STAT_MARGIN, UI_DROPSHADOW, COLOR_WHITE, key);
    stat_state.x += CONCHAR_WIDTH * stat_state.key_width;
    SCR_DrawString(stat_state.x + STAT_MARGIN, stat_state.y + STAT_MARGIN, UI_DROPSHADOW, COLOR_WHITE, value);

    stat_state.x = 24;
    stat_state.y += CONCHAR_HEIGHT + (STAT_MARGIN * 2);
    stat_state.key_id++;
}

void SCR_DrawStats(void)
{
    if (!stat_active)
        return;

    stat_state.x = 24;
    stat_state.y = 24;
    stat_state.key_id = 0;

    SCR_StatTableSize(24, 32);

    stat_active->cb();
}

bool SCR_StatActive(void)
{
    return !!stat_active;
}

static void SCR_Stat_g(genctx_t *ctx)
{
    if (!stat_head)
        return;

    for (stat_reg_t *stat = stat_head; stat; stat = stat->next) {
        Prompt_AddMatch(ctx, stat->name);
    }
}

static void SCR_Stat_c(genctx_t *ctx, int argnum)
{
    if (argnum == 1) {
        SCR_Stat_g(ctx);
    }
}

static void SCR_Stat_f(void)
{
    if (Cmd_Argc() == 2) {
        SCR_ToggleStat(Cmd_Argv(1));
    } else {
        Com_Printf("Available stats:\n");

        stat_reg_t *rover = stat_head;

        while (rover) {
            Com_Printf(" * %s\n", rover->name);
            rover = rover->next;
        }
    }
}

static const cmdreg_t scr_cmds[] = {
    { "timerefresh", SCR_TimeRefresh_f },
    { "sizeup", SCR_SizeUp_f },
    { "sizedown", SCR_SizeDown_f },
    { "sky", SCR_Sky_f },
    { "draw", SCR_Draw_f, SCR_Draw_c },
    { "undraw", SCR_UnDraw_f, SCR_UnDraw_c },
    { "clearchathud", SCR_ClearChatHUD_f },
    { "stat", SCR_Stat_f, SCR_Stat_c },
    { NULL }
};

/*
==================
SCR_Init
==================
*/
static void scr_crop_43_changed(cvar_t *self)
{
    if (self == r_pillarbox && r_crop_43 && r_crop_43->integer != r_pillarbox->integer) {
        Cvar_SetInteger(r_crop_43, r_pillarbox->integer ? 1 : 0, FROM_CODE);
    } else if (self == r_crop_43 && r_pillarbox && r_pillarbox->integer != r_crop_43->integer) {
        Cvar_SetInteger(r_pillarbox, r_crop_43->integer ? 1 : 0, FROM_CODE);
    }
    if (!cls.ref_initialized)
        return;

    const int phys_w = R_PhysicalWidth();
    const int phys_h = R_PhysicalHeight();
    if (phys_w > 0 && phys_h > 0) {
        R_ModeChanged(phys_w, phys_h, r_config.flags);
        SCR_ModeChanged();
    }
}

static void scr_pixel_aspect_changed(cvar_t *self)
{
    float par = self ? self->value : 1.0f;
    Aspect_SetPixelAspect(par);
}

static void scr_borderless_scale_changed(cvar_t *self)
{
    if (!self) return;
    float sc = Q_clipf(self->value, 0.0f, 1.0f);
    if (sc > 0.0f && sc < 0.25f) sc = 0.25f;
    cvar_t *rs = Cvar_FindVar("r_resolutionscale");
    if (rs && sc > 0.0f) {
        Cvar_SetValue(rs, sc, FROM_CODE);
    }
}

void SCR_Init(void)
{
    scr_viewsize = Cvar_Get("viewsize", "100", CVAR_ARCHIVE);
    r_crop_43 = Cvar_Get("r_crop_43", "0", CVAR_ARCHIVE);
    r_crop_43->changed = scr_crop_43_changed;
    r_pillarbox = Cvar_Get("r_pillarbox", r_crop_43->string, CVAR_NOARCHIVE);
    r_pillarbox->changed = scr_crop_43_changed;
    r_pixel_aspect = Cvar_Get("r_pixel_aspect", "1.0", CVAR_ARCHIVE);
    r_pixel_aspect->changed = scr_pixel_aspect_changed;
    Aspect_SetPixelAspect(r_pixel_aspect->value);
    r_borderless_scale = Cvar_Get("r_borderless_scale", "0", CVAR_ARCHIVE);
    r_borderless_scale->changed = scr_borderless_scale_changed;
    scr_showpause = Cvar_Get("scr_showpause", "1", 0);
    scr_showloading = Cvar_Get("scr_showloading", "1", CVAR_ARCHIVE);
    // Profile policy resolves per-game defaults (Blendo cl_menuBlur=0,
    // Heretic II / Daikatana scr_font, Q2RE/Q2Test/Anox/UFOAI crosshair).
    cl_menuBlur = Cvar_Get("cl_menuBlur", "1", CVAR_ARCHIVE);
    scr_demobar = Cvar_Get("scr_demobar", "1", 0);
    scr_font = Cvar_Get("scr_font", "conchars", 0);
    scr_font->changed = scr_font_changed;
    scr_scale = Cvar_Get("scr_scale", "0", CVAR_ARCHIVE);
    scr_scale->changed = scr_scale_changed;
    scr_crosshair = Cvar_Get("crosshair", "1", CVAR_ARCHIVE);
    scr_crosshair->changed = scr_crosshair_changed;

    scr_netgraph = Cvar_Get("netgraph", "0", 0);
    scr_timegraph = Cvar_Get("timegraph", "0", 0);
    scr_debuggraph = Cvar_Get("debuggraph", "0", 0);
    scr_graphheight = Cvar_Get("graphheight", "32", 0);
    scr_graphscale = Cvar_Get("graphscale", "1", 0);
    scr_graphshift = Cvar_Get("graphshift", "0", 0);

    scr_chathud = Cvar_Get("scr_chathud", "0", CVAR_ARCHIVE);
    scr_chathud_lines = Cvar_Get("scr_chathud_lines", "4", CVAR_ARCHIVE);
    scr_chathud_time = Cvar_Get("scr_chathud_time", "0", CVAR_ARCHIVE);
    scr_chathud_time->changed = cl_timeout_changed;
    scr_chathud_time->changed(scr_chathud_time);
    scr_chathud_x = Cvar_Get("scr_chathud_x", "8", CVAR_ARCHIVE);
    scr_chathud_y = Cvar_Get("scr_chathud_y", "-64", CVAR_ARCHIVE);

    ch_health = Cvar_Get("ch_health", "0", CVAR_ARCHIVE);
    ch_health->changed = ch_color_changed;
    ch_red = Cvar_Get("ch_red", "1", CVAR_ARCHIVE);
    ch_red->changed = ch_color_changed;
    ch_green = Cvar_Get("ch_green", "1", CVAR_ARCHIVE);
    ch_green->changed = ch_color_changed;
    ch_blue = Cvar_Get("ch_blue", "1", CVAR_ARCHIVE);
    ch_blue->changed = ch_color_changed;
    ch_alpha = Cvar_Get("ch_alpha", "1", CVAR_ARCHIVE);
    ch_alpha->changed = ch_color_changed;

    ch_scale = Cvar_Get("ch_scale", "1", CVAR_ARCHIVE);
    ch_scale->changed = ch_scale_changed;
    ch_x = Cvar_Get("ch_x", "0", CVAR_ARCHIVE);
    ch_y = Cvar_Get("ch_y", "0", CVAR_ARCHIVE);

    scr_draw2d = Cvar_Get("scr_draw2d", "2", 0);
    scr_showturtle = Cvar_Get("scr_showturtle", "1", CVAR_ARCHIVE);
    scr_lag_x = Cvar_Get("scr_lag_x", "-1", CVAR_ARCHIVE);
    scr_lag_y = Cvar_Get("scr_lag_y", "-1", CVAR_ARCHIVE);
    scr_lag_draw = Cvar_Get("scr_lag_draw", "0", CVAR_ARCHIVE);
    scr_lag_min = Cvar_Get("scr_lag_min", "0", CVAR_ARCHIVE);
    scr_lag_max = Cvar_Get("scr_lag_max", "200", CVAR_ARCHIVE);
    scr_alpha = Cvar_Get("scr_alpha", "1", CVAR_ARCHIVE);
#if USE_DEBUG
    scr_showstats = Cvar_Get("scr_showstats", "0", 0);
    scr_showpmove = Cvar_Get("scr_showpmove", "0", 0);
#endif

    scr_hit_marker_time = Cvar_Get("scr_hit_marker_time", "500", CVAR_ARCHIVE);
    
    scr_damage_indicators = Cvar_Get("scr_damage_indicators", "1", CVAR_ARCHIVE);
    scr_damage_indicator_time = Cvar_Get("scr_damage_indicator_time", "1000", CVAR_ARCHIVE);

    scr_pois = Cvar_Get("scr_pois", "1", 0);
    scr_poi_edge_frac = Cvar_Get("scr_poi_edge_frac", "0.15", 0);
    scr_poi_max_scale = Cvar_Get("scr_poi_max_scale", "1.0", 0);
    scr_safe_zone = Cvar_Get("scr_safe_zone", "0.02", CVAR_ARCHIVE);
    scr_hud_aspect = Cvar_Get("scr_hud_aspect", "auto", CVAR_ARCHIVE);

    cl_crosshair_vector = Cvar_Get("cl_crosshair_vector", "0", CVAR_ARCHIVE);
    cl_crosshair_size = Cvar_Get("cl_crosshair_size", "8", CVAR_ARCHIVE);
    cl_crosshair_thickness = Cvar_Get("cl_crosshair_thickness", "2", CVAR_ARCHIVE);
    cl_crosshair_gap = Cvar_Get("cl_crosshair_gap", "4", CVAR_ARCHIVE);
    cl_crosshair_outline = Cvar_Get("cl_crosshair_outline", "1", CVAR_ARCHIVE);
    cl_crosshair_color = Cvar_Get("cl_crosshair_color", "#38f278", CVAR_ARCHIVE);
    cl_crosshair_alpha = Cvar_Get("cl_crosshair_alpha", "0.95", CVAR_ARCHIVE);
    cl_crosshair_health_tint = Cvar_Get("cl_crosshair_health_tint", "0", CVAR_ARCHIVE);
    cl_crosshair_hit_pulse = Cvar_Get("cl_crosshair_hit_pulse", "1", CVAR_ARCHIVE);

    scr_showfps = Cvar_Get("scr_showfps", "0", CVAR_ARCHIVE);
    scr_showframetime = Cvar_Get("scr_showframetime", "0", CVAR_ARCHIVE);
    scr_showspeed = Cvar_Get("scr_showspeed", "0", CVAR_ARCHIVE);
    scr_showtimer = Cvar_Get("scr_showtimer", "0", CVAR_ARCHIVE);
    scr_showkills = Cvar_Get("scr_showkills", "0", CVAR_ARCHIVE);

    Cmd_Register(scr_cmds);

    scr_scale_changed(scr_scale);
    ch_color_changed(NULL);

    scr.initialized = true;
}

void SCR_Shutdown(void)
{
    Cmd_Deregister(scr_cmds);
    scr.initialized = false;
}

//=============================================================================

/*
================
SCR_BeginLoadingPlaque
================
*/
void SCR_BeginLoadingPlaque(void)
{
    if (!cls.state) {
        return;
    }

    S_StopAllSounds();
    OGG_Update();

    if (cls.disable_screen) {
        return;
    }

#if USE_DEBUG
    if (developer->integer) {
        return;
    }
#endif

    // if at console or menu, don't bring up the plaque
    if (cls.key_dest & (KEY_CONSOLE | KEY_MENU)) {
        return;
    }

    scr.draw_loading = true;
    SCR_UpdateScreen();

    cls.disable_screen = Sys_Milliseconds();
    if (!cls.disable_screen) {
        cls.disable_screen = 1;
    }
}

/*
================
SCR_EndLoadingPlaque
================
*/
void SCR_EndLoadingPlaque(void)
{
    if (!cls.state) {
        return;
    }
    bool was_loading = (cls.disable_screen != 0);
    cls.disable_screen = 0;
    Con_ClearNotify_f();
    if (was_loading) {
        VID_FlashWindow(false);
    }
}

// Clear any parts of the tiled background that were drawn on last frame
static void SCR_TileClear(void)
{
    int top, bottom, left, right;

    //if (con.currentHeight == 1)
    //  return;     // full screen console

    if (scr_viewsize->integer == 100)
        return;     // full screen rendering

    top = scr.vrect.y;
    bottom = top + scr.vrect.height;
    left = scr.vrect.x;
    right = left + scr.vrect.width;

    // clear above view screen
    R_TileClear(0, 0, scr.hud_width, top, scr.backtile_pic);

    // clear below view screen
    R_TileClear(0, bottom, scr.hud_width,
                scr.hud_height - bottom, scr.backtile_pic);

    // clear left of view screen
    R_TileClear(0, top, left, scr.vrect.height, scr.backtile_pic);

    // clear right of view screen
    R_TileClear(right, top, scr.hud_width - right,
                scr.vrect.height, scr.backtile_pic);
}

//=============================================================================

static void SCR_DrawPause(color_t base_color)
{
    int x, y, w, h;
    bool load_waiting = CL_IsLoadPausedWaiting();

    if (!load_waiting) {
        if (!sv_paused->integer)
            return;
        if (!cl_paused->integer)
            return;
        if (scr_showpause->integer != 1)
            return;
    }

    R_GetPicSize(&w, &h, scr.pause_pic);
    const float console_height = Com_GameIsBlendo() ? Con_VisibleFraction() : 0;
    if (!load_waiting && console_height > 0) {
        // Retail places the pause lettering in the exposed part of the level.
        // Its 512x128 texture includes a wide transparent margin.
        int top = (int)(scr.hud_height * console_height);
        int available = scr.hud_height - top;
        w /= 2;
        h /= 2;
        if (w > 0 && h > 0 && available >= h)
            R_DrawStretchPic((scr.hud_width - w) / 2, top + (available - h) / 2,
                             w, h, base_color, scr.pause_pic);
        return;
    }
    x = (scr.hud_width - w) / 2;
    y = (scr.hud_height - h) / 2;

    if (scr_showpause->integer == 1 && !load_waiting)
        R_DrawPic(x, y, base_color, scr.pause_pic);

    if (load_waiting) {
        const char *prompt = "LOAD PAUSED - PRESS ANY KEY TO CONTINUE";
        int pw = (int)strlen(prompt) * CONCHAR_WIDTH + 24;
        int ph = CONCHAR_HEIGHT + 16;
        int px = (scr.hud_width - pw) / 2;
        int py = (scr.hud_height * 3) / 4 - ph / 2;
        R_DrawFill32(px, py, pw, ph, COLOR_RGBA(12, 16, 22, 208));
        SCR_DrawString(scr.hud_width / 2, py + 8, UI_CENTER | UI_DROPSHADOW,
                       COLOR_WHITE, prompt);
    }
}

static void SCR_DrawBlendoLoading(void)
{
    char mapfile[MAX_QPATH];
    mapfile[0] = '\0';

    if (cl.configstrings[cl.csr.models + 1][0]) {
        const char *m = cl.configstrings[cl.csr.models + 1];
        if (!Q_strncasecmp(m, "maps/", 5))
            m += 5;
        COM_StripExtension(mapfile, m, sizeof(mapfile));
    }

    qhandle_t load_pic = 0;
    const fntech2_game_profile_t *prof = Com_ActiveGameProfile();
    bool is_tfol = prof && !Q_stricmp(prof->key, "tfol");
    bool is_gb_map = !is_tfol || !Q_stricmp(mapfile, "parlo1") || !Q_stricmp(mapfile, "hof1");
    if (is_tfol && is_gb_map) {
        load_pic = R_RegisterImage("/gfx/loadscreen_gb.pcx", IT_PIC, IF_OPTIONAL);
        if (!load_pic)
            load_pic = R_RegisterImage("/gfx/loadscreen_gb.jpg", IT_PIC, IF_OPTIONAL);
    }
    if (!load_pic)
        load_pic = R_RegisterImage("/gfx/loadscreen.jpg", IT_PIC, IF_OPTIONAL);
    if (!load_pic)
        load_pic = R_RegisterImage("/gfx/loadscreen.pcx", IT_PIC, IF_OPTIONAL);

    if (load_pic) {
        R_DrawFill32(0, 0, r_config.width, r_config.height,
                     is_gb_map ? COLOR_BLACK : COLOR_WHITE);
        int sq = r_config.height;
        int sx = (r_config.width - sq) / 2;
        R_DrawStretchPic(sx, 0, sq, sq, COLOR_WHITE, load_pic);

        if (!is_gb_map) {
            qhandle_t vig = R_RegisterImage("/pics/vignette.tga", IT_PIC, IF_OPTIONAL);
            if (!vig)
                vig = R_RegisterImage("/pics/vignette.pcx", IT_PIC, IF_OPTIONAL);
            if (vig)
                R_DrawStretchPic(0, 0, r_config.width, r_config.height, COLOR_WHITE, vig);
        }
    } else {
        R_DrawFill32(0, 0, r_config.width, r_config.height, COLOR_BLACK);
    }
}

static void SCR_DrawLoading(void)
{
    int x, y, w, h;

    if (!scr.draw_loading)
        return;

    scr.draw_loading = false;

    if (scr_showloading && !scr_showloading->integer)
        return;

    if (Com_GameIsBlendo()) {
        SCR_DrawBlendoLoading();
        return;
    }

    R_SetScale(scr.hud_scale);

    R_GetPicSize(&w, &h, scr.loading_pic);
    x = (r_config.width * scr.hud_scale - w) / 2;
    y = (r_config.height * scr.hud_scale - h) / 2;

    R_DrawPic(x, y, COLOR_WHITE, scr.loading_pic);

    R_SetScale(1.0f);
}

static void SCR_DrawHitMarker(color_t base_color)
{
    if (!cl.hit_marker_count)
        return;
    if (!scr.hit_marker_pic || scr_hit_marker_time->integer <= 0 ||
        cls.realtime - cl.hit_marker_time > scr_hit_marker_time->integer) {
        cl.hit_marker_count = 0;
        return;
    }

    float frac = (float)(cls.realtime - cl.hit_marker_time) / scr_hit_marker_time->integer;
    float alpha = 1.0f - (frac * frac);

    float scale = max(1.0f, 1.5f * (1.f - frac));
    int w = scr.hit_marker_width * scale;
    int h = scr.hit_marker_height * scale;

    int x = (scr.hud_width - w) / 2;
    int y = (scr.hud_height - h) / 2;

    color_t color = COLOR_RGBA(255, 0, 0, base_color.a * alpha);

    R_DrawStretchPic(x + ch_x->integer,
                     y + ch_y->integer,
                     w,
                     h,
                     color,
                 scr.hit_marker_pic);
}

static scr_damage_entry_t *SCR_AllocDamageDisplay(const vec3_t dir)
{
    scr_damage_entry_t *entry = scr.damage_entries;

    for (int i = 0; i < MAX_DAMAGE_ENTRIES; i++, entry++) {
        if (entry->time <= cls.realtime) {
            goto new_entry;
        }

        float dot = DotProduct(entry->dir, dir);

        if (dot >= 0.95f) {
            return entry;
        }
    }

    entry = scr.damage_entries;

new_entry:
    entry->damage = 0;
    VectorClear(entry->color);
    return entry;
}

void SCR_AddToDamageDisplay(int damage, const vec3_t color, const vec3_t dir)
{
    if (!scr_damage_indicators->integer) {
        return;
    }

    scr_damage_entry_t *entry = SCR_AllocDamageDisplay(dir);

    entry->damage += damage;
    VectorAdd(entry->color, color, entry->color);
    VectorNormalize(entry->color);
    VectorCopy(dir, entry->dir);
    entry->time = cls.realtime + scr_damage_indicator_time->integer;
}

static void SCR_DrawDamageDisplays(color_t base_color)
{
    if (!scr.damage_display_pic || scr.damage_display_width <= 0 || scr.damage_display_height <= 0 ||
        !scr_damage_indicator_time || scr_damage_indicator_time->value <= 0.0f)
        return;

    for (int i = 0; i < MAX_DAMAGE_ENTRIES; i++) {
        scr_damage_entry_t *entry = &scr.damage_entries[i];

        if (entry->time <= cls.realtime)
            continue;

        float frac = (entry->time - cls.realtime) / scr_damage_indicator_time->value;

        float my_yaw = cl.predicted_angles[YAW];
        vec3_t angles;
        vectoangles2(entry->dir, angles);
        float damage_yaw = angles[YAW];
        float yaw_diff = DEG2RAD((my_yaw - damage_yaw) - 180);

        color_t color = COLOR_RGBA(
            (int) (entry->color[0] * 255.f),
            (int) (entry->color[1] * 255.f),
            (int) (entry->color[2] * 255.f),
            (int) (frac * base_color.a)
        );

        int x = scr.hud_width / 2;
        int y = scr.hud_height / 2;

        int size = min(scr.damage_display_width, (DAMAGE_ENTRY_BASE_SIZE * entry->damage));

        R_DrawStretchRotatePic(x, y, size, scr.damage_display_height, color, yaw_diff,
            0, -(scr.crosshair_height + (scr.damage_display_height / 2)), scr.damage_display_pic);
    }
}

void SCR_RemovePOI(int id)
{
    if (!scr_pois->integer)
        return;

    if (id == 0) {
        Com_WPrintf("tried to remove unkeyed POI\n");
        return;
    }
    
    scr_poi_t *poi = &scr.pois[0];

    for (int i = 0; i < MAX_TRACKED_POIS; i++, poi++) {

        if (poi->id == id) {
            poi->id = 0;
            poi->time = 0;
            break;
        }
    }
}

void SCR_AddPOI(int id, int time, const vec3_t p, int image, int color, int flags)
{
    if (!scr_pois->integer)
        return;

    scr_poi_t *poi = NULL;

    if (id == 0) {
        // find any free non-key'd POI. we'll find
        // the oldest POI as a fallback to replace.
    
        scr_poi_t *oldest_poi = NULL, *poi_rover = &scr.pois[0];

        for (int i = 0; i < MAX_TRACKED_POIS; i++, poi_rover++) {
            // not expired
            if (poi_rover->time > cl.time) {
                // keyed
                if (poi_rover->id) {
                    continue;
                } else if (!oldest_poi || poi_rover->time < oldest_poi->time) {
                    oldest_poi = poi_rover;
                }
            } else {
                // expired
                poi = poi_rover;
                break;
            }
        }

        if (!poi) {
            poi = oldest_poi;
        }

    } else {
        // we must replace a matching POI with the ID
        // if one exists, otherwise we pick a free POI,
        // and finally we pick the oldest non-key'd POI.

        scr_poi_t *oldest_poi = NULL;
        scr_poi_t *free_poi = NULL;
        scr_poi_t *poi_rover = &scr.pois[0];

        for (int i = 0; i < MAX_TRACKED_POIS; i++, poi_rover++) {
            // found matching ID, just re-use that one
            if (poi_rover->id == id) {
                poi = poi_rover;
                break;
            }

            if (poi_rover->time <= cl.time) {
                // expired
                if (!free_poi) {
                    free_poi = poi_rover;
                }
            } else {
                // not expired; we should only ever replace non-key'd POIs
                if (!poi_rover->id) {
                    if (!oldest_poi || poi_rover->time < oldest_poi->time) {
                        oldest_poi = poi_rover;
                    }
                }
            }
        }

        if (!poi) {
            poi = free_poi ? free_poi : oldest_poi;
        }
    }

    if (!poi) {
        Com_WPrintf("couldn't add a POI\n");
        return;
    }

    poi->id = id;
    poi->time = cl.time + time;
    VectorCopy(p, poi->position);
    poi->image = (image >= 0 && image < cl.csr.max_images && image < MAX_IMAGES_EX)
        ? cl.image_precache[image] : 0;
    R_GetPicSize(&poi->width, &poi->height, poi->image);
    poi->color = color;
    poi->flags = flags;
}

extern uint32_t d_8to24table[256];

typedef enum
{
    POI_FLAG_NONE = 0,
    POI_FLAG_HIDE_ON_AIM = 1, // hide the POI if we get close to it with our aim
} svc_poi_flags;

static void SCR_DrawPOIs(color_t base_color)
{
    if (!scr_pois->integer)
        return;

    bool any_active = false;
    for (int i = 0; i < MAX_TRACKED_POIS; i++) {
        if (scr.pois[i].time > cl.time) {
            any_active = true;
            break;
        }
    }
    if (!any_active)
        return;

    float projection_matrix[16];
    Matrix_Frustum(cl.refdef.fov_x, cl.refdef.fov_y, 1.0f, 0.01f, 8192.f, projection_matrix);

    float view_matrix[16];
    vec3_t viewaxis[3];
    AnglesToAxis(cl.predicted_angles, viewaxis);
    Matrix_FromOriginAxis(cl.refdef.vieworg, viewaxis, view_matrix);

    Matrix_Multiply(projection_matrix, view_matrix, projection_matrix);
    
    scr_poi_t *poi = &scr.pois[0];

    float vx = scr.vrect.x * scr.hud_scale;
    float vy = scr.vrect.y * scr.hud_scale;
    float vw = scr.vrect.width > 0 ? scr.vrect.width * scr.hud_scale : (float)scr.hud_width;
    float vh = scr.vrect.height > 0 ? scr.vrect.height * scr.hud_scale : (float)scr.hud_height;
    float max_height = vy + vh * 0.75f;

    for (int i = 0; i < MAX_TRACKED_POIS; i++, poi++) {

        if (poi->time <= cl.time) {
            continue;
        }

        // https://www.khronos.org/opengl/wiki/GluProject_and_gluUnProject_code
        vec4_t sp = { poi->position[0], poi->position[1], poi->position[2], 1.0f };
        Matrix_TransformVec4(sp, projection_matrix, sp);

        bool behind = sp[3] < 0.f;

        if (sp[3]) {
            sp[3] = 1.0f / sp[3];
            VectorScale(sp, sp[3], sp);
        }

        sp[0] = vx + ((sp[0] * 0.5f) + 0.5f) * vw;
        sp[1] = vy + ((-sp[1] * 0.5f) + 0.5f) * vh;

        if (behind) {
            sp[0] = (vx + vw) - (sp[0] - vx);
            sp[1] = (vy + vh) - (sp[1] - vy);

            if (sp[1] > vy) {
                if (sp[0] < vx + vw * 0.5f)
                    sp[0] = vx;
                else
                    sp[0] = vx + vw - 1;

                sp[1] = min(sp[1], max_height);
            }
        }

        // scale the icon if they are closer to the edges of the screen
        float scale = 1.0f;

        if (scr_poi_max_scale->value != 1.0f) {
            float edge_dist = min(scr.hud_width, scr.hud_height) * scr_poi_edge_frac->value;

            for (int x = 0; x < 2; x++) {
                float extent = ((x == 0) ? scr.hud_width : scr.hud_height);
                float frac;

                if (sp[x] < edge_dist) {
                    frac = (sp[x] / edge_dist);
                } else if (sp[x] > extent - edge_dist) {
                    frac = (extent - sp[x]) / edge_dist;
                } else {
                    continue;
                }

                scale = Q_clipf(1.0f + (1.0f - frac) * (scr_poi_max_scale->value - 1.f), scale, scr_poi_max_scale->value);
            }
        }

        // center & clamp
        int hw = (poi->width * scale) / 2;
        int hh = (poi->height * scale) / 2;
        if (!poi->image || hw <= 0 || hh <= 0)
            continue;

        sp[0] -= hw;
        sp[1] -= hh;

        sp[0] = Q_clipf(sp[0], 0, scr.hud_width - hw);
        sp[1] = Q_clipf(sp[1], 0, scr.hud_height - hh);

        color_t c = { .u32 = d_8to24table[poi->color & 255] };

        // calculate alpha if necessary
        if (poi->flags & POI_FLAG_HIDE_ON_AIM) {
            vec3_t centered = { (scr.hud_width / 2) - sp[0], (scr.hud_height / 2) - sp[1], 0.f };
            sp[2] = 0.f;
            float len = VectorLength(centered);
            c.a = base_color.a * Q_clipf(len / (hw * 6), 0.25f, 1.0f);
        } else {
            c.a = base_color.a;
        }

        R_DrawStretchPic(sp[0], sp[1], hw, hh, c, poi->image);
    }
}

typedef struct {
    uint32_t    epoch;
    bool        valid;
    bool        is_tfol;
    qhandle_t   cameraeffect;
    qhandle_t   vignette;
    qhandle_t   hint_title;
    qhandle_t   title;
    qhandle_t   copyright;
    qhandle_t   contractcomplete;
    qhandle_t   find_exit;
    qhandle_t   drunk;
    qhandle_t   viewfinder;
    qhandle_t   w_box;
    qhandle_t   w_box_sel;
    qhandle_t   w_icon[4];
    qhandle_t   w_name[4];
} scr_blendo_pics_t;

static scr_blendo_pics_t scr_blendo_pics;

static void SCR_BlendoEnsurePics(bool is_tfol)
{
    if (scr_blendo_pics.valid &&
        scr_blendo_pics.epoch == cls.ref_registration_epoch &&
        scr_blendo_pics.is_tfol == is_tfol) {
        return;
    }

    memset(&scr_blendo_pics, 0, sizeof(scr_blendo_pics));
    scr_blendo_pics.epoch = cls.ref_registration_epoch;
    scr_blendo_pics.valid = true;
    scr_blendo_pics.is_tfol = is_tfol;

    const int opt = IF_PERMANENT | IF_OPTIONAL;
    if (is_tfol) {
        scr_blendo_pics.cameraeffect = R_RegisterImage("/gfx/2d/cameraeffect.tga", IT_PIC, opt);
        scr_blendo_pics.vignette = R_RegisterImage("/pics/vignette.pcx", IT_PIC, opt);
        if (!scr_blendo_pics.vignette)
            scr_blendo_pics.vignette = R_RegisterImage("/pics/vignette.tga", IT_PIC, opt);
        scr_blendo_pics.title = R_RegisterImage("title", IT_PIC, opt);
        scr_blendo_pics.copyright = R_RegisterImage("copyright", IT_PIC, opt);
    } else {
        scr_blendo_pics.vignette = R_RegisterImage("/pics/vignette.tga", IT_PIC, opt);
        if (!scr_blendo_pics.vignette)
            scr_blendo_pics.vignette = R_RegisterImage("/pics/vignette.pcx", IT_PIC, opt);
    }
    scr_blendo_pics.hint_title = R_RegisterImage("hint_title", IT_PIC, opt);
    scr_blendo_pics.contractcomplete = R_RegisterImage("contractcomplete", IT_PIC, opt);
    scr_blendo_pics.find_exit = R_RegisterImage("find_exit", IT_PIC, opt);
    scr_blendo_pics.drunk = R_RegisterImage("drunk", IT_PIC, opt);
    scr_blendo_pics.viewfinder = R_RegisterImage("/pics/viewfinder.tga", IT_PIC, opt);
    scr_blendo_pics.w_box = R_RegisterImage("w_box", IT_PIC, opt);
    scr_blendo_pics.w_box_sel = R_RegisterImage("w_box_sel", IT_PIC, opt);
    static const char *const w_names[4] = { "w_camera", "w_freon", "w_hammer", "w_drill" };
    for (int k = 0; k < 4; k++) {
        scr_blendo_pics.w_icon[k] = R_RegisterImage(w_names[k], IT_PIC, opt);
        char lbl[32];
        Q_snprintf(lbl, sizeof(lbl), "%s_name", w_names[k]);
        scr_blendo_pics.w_name[k] = R_RegisterImage(lbl, IT_PIC, opt);
    }
}

static void SCR_DrawBlendoScaledPic(int x, int y, float scale, float alpha, qhandle_t pic)
{
    if (!pic)
        return;
    int pw = 0, ph = 0;
    R_GetPicSize(&pw, &ph, pic);
    if (pw <= 0 || ph <= 0)
        return;
    int w = Q_rint((float)pw * scale);
    int h = Q_rint((float)ph * scale);
    color_t col = COLOR_SETA_F(COLOR_WHITE, Q_clipf(alpha, 0.0f, 1.0f));
    R_DrawStretchPic(x, y, w, h, col, pic);
}

static void SCR_DrawBlendoHUD(color_t base_color)
{
    const player_state_t *ps = &cl.frame.ps;
    const fntech2_game_profile_t *prof = Com_ActiveGameProfile();
    bool is_tfol = prof && !Q_stricmp(prof->key, "tfol");
    float base_a = (float)base_color.a / 255.0f;

    SCR_BlendoEnsurePics(is_tfol);

    /* 1. Letterbox (TFoL RDF_LETTERBOX) & Camera Effect (RDF_CAMERAEFFECT) */
    if (ps->rdflags & KMQ2_RDF_LETTERBOX) {
        const float letterbox_ratio = 0.5625f; /* 16:9 */
        float frac = (1.0f - min(1.0f, ((float)scr.hud_width * letterbox_ratio) / (float)max(scr.hud_height, 1))) * 0.5f;
        int bar_h = Q_rint((float)scr.hud_height * frac);
        if (bar_h < scr.hud_height / 12)
            bar_h = scr.hud_height / 12;
        R_DrawFill32(0, 0, scr.hud_width, bar_h, COLOR_BLACK);
        R_DrawFill32(0, scr.hud_height - bar_h, scr.hud_width, bar_h, COLOR_BLACK);
        return;
    }

    if (is_tfol && (ps->rdflags & KMQ2_RDF_CAMERAEFFECT)) {
        if (scr_blendo_pics.cameraeffect)
            R_DrawStretchPic(0, 0, scr.hud_width, scr.hud_height, COLOR_WHITE, scr_blendo_pics.cameraeffect);
        return;
    }

    /* 2. Fullscreen vignette */
    if (scr_blendo_pics.vignette) {
        float vig_a = (is_tfol ? 0.8f : 0.7f) * base_a;
        R_DrawStretchPic(0, 0, scr.hud_width, scr.hud_height,
                         COLOR_SETA_F(COLOR_WHITE, vig_a), scr_blendo_pics.vignette);
    }

    /* Unit scale relative to a 480px tall virtual HUD */
    float unit = (float)scr.hud_height / 480.0f;

    /* 3. Opening title card (STAT_HINTTITLE) */
    int hint = ps->stats[KMQ2_STAT_HINTTITLE];
    if (hint > 0) {
        float alpha = Q_clipf((float)hint * 0.01f, 0.0f, 1.0f) * base_a;
        char mapfile[MAX_QPATH];
        mapfile[0] = '\0';
        if (cl.configstrings[cl.csr.models + 1][0]) {
            const char *m = cl.configstrings[cl.csr.models + 1];
            if (!Q_strncasecmp(m, "maps/", 5))
                m += 5;
            COM_StripExtension(mapfile, m, sizeof(mapfile));
        }

        if (!is_tfol || !Q_stricmp(mapfile, "parlo1")) {
            qhandle_t pic = scr_blendo_pics.hint_title;
            if (pic) {
                int pw = 0, ph = 0;
                R_GetPicSize(&pw, &ph, pic);
                if (pw > 0 && ph > 0) {
                    int w = Q_rint((float)pw * unit * 0.7f);
                    int h = Q_rint((float)ph * unit * 0.7f);
                    R_DrawStretchPic((scr.hud_width - w) / 2, (scr.hud_height - h) / 2,
                                     w, h, COLOR_SETA_F(COLOR_WHITE, alpha), pic);
                }
            }
        } else {
            qhandle_t title = scr_blendo_pics.title;
            if (title) {
                int pw = 0, ph = 0;
                R_GetPicSize(&pw, &ph, title);
                int w = Q_rint((float)pw * unit * 0.65f);
                int h = Q_rint((float)ph * unit * 0.65f);
                R_DrawStretchPic(scr.hud_width - w - Q_rint(40.0f * unit),
                                 (scr.hud_height - h) / 2,
                                 w, h, COLOR_SETA_F(COLOR_WHITE, alpha), title);
            }
            qhandle_t copy = scr_blendo_pics.copyright;
            if (copy) {
                int pw = 0, ph = 0;
                R_GetPicSize(&pw, &ph, copy);
                int w = Q_rint((float)pw * unit * 0.65f);
                int h = Q_rint((float)ph * unit * 0.65f);
                R_DrawStretchPic((scr.hud_width - w) / 2,
                                 scr.hud_height - h - Q_rint(24.0f * unit),
                                 w, h, COLOR_SETA_F(COLOR_WHITE, alpha), copy);
            }
        }
    }

    /* 4. Status overlays (STAT_HUDMSG) */
    int hudmsg = ps->stats[KMQ2_STAT_HUDMSG];
    if (hudmsg == 1) {
        qhandle_t pic = scr_blendo_pics.contractcomplete;
        if (pic) {
            int pw = 0, ph = 0;
            R_GetPicSize(&pw, &ph, pic);
            int w = Q_rint((float)pw * unit * 0.5f);
            int h = Q_rint((float)ph * unit * 0.5f);
            R_DrawStretchPic((scr.hud_width - w) / 2, (scr.hud_height - h) / 2,
                             w, h, COLOR_SETA_F(COLOR_WHITE, base_a), pic);
        }
    } else if (hudmsg == 2) {
        SCR_DrawBlendoScaledPic(Q_rint(4.0f * unit), scr.hud_height - Q_rint(64.0f * unit),
                                unit * 0.35f, base_a, scr_blendo_pics.find_exit);
    } else if (hudmsg == 3) {
        SCR_DrawBlendoScaledPic(scr.hud_width - Q_rint(128.0f * unit),
                                scr.hud_height - Q_rint(128.0f * unit),
                                unit * 0.8f, base_a, scr_blendo_pics.drunk);
    }

    /* 5. Camera viewfinder (STAT_SELECTED_ITEM == 12) */
    if (ps->stats[STAT_SELECTED_ITEM] == 12) {
        if (scr_blendo_pics.viewfinder)
            R_DrawStretchPic(0, 0, scr.hud_width, scr.hud_height, COLOR_WHITE, scr_blendo_pics.viewfinder);
        if (ps->stats[KMQ2_STAT_PHOTOCOUNT] > 0) {
            char pcount[48];
            Q_snprintf(pcount, sizeof(pcount), "%d of %d Photos",
                       ps->stats[KMQ2_STAT_PHOTOCOUNT], ps->stats[KMQ2_STAT_MAXPHOTOS]);
            SCR_DrawString(scr.hud_width / 2, scr.hud_height - Q_rint(24.0f * unit),
                           UI_CENTER | UI_DROPSHADOW, COLOR_WHITE, pcount);
        }
    }

    /* 6. Weapon inventory selector box (STAT_WEAPBOX > 0) */
    int weapbox = ps->stats[KMQ2_STAT_WEAPBOX];
    if (weapbox > 0) {
        float adj = (weapbox < 20) ? (0.05f * (float)weapbox) : 1.0f;
        int selected = ps->stats[STAT_SELECTED_ITEM];
        int box_x = scr.hud_width - Q_rint(80.0f * unit);
        int name_x = scr.hud_width - Q_rint(140.0f * unit);
        int num_x = scr.hud_width - Q_rint(33.0f * unit);

        for (int i = 0; i < MAX_ITEMS; i++) {
            if (!cl.cgame_data.inventory[i])
                continue;

            bool is_sel = (i == selected);
            float alpha = (is_sel ? 1.0f : 0.55f) * adj * base_a;
            float boxalpha = (is_sel ? 1.0f : 0.4f) * adj * base_a;
            int box_y = Q_rint((-560.0f + 64.0f * (float)i) * unit);

            int wslot = 0;
            if (i == 9)       wslot = 1;
            else if (i == 10) wslot = 2;
            else if (i == 11) wslot = 3;

            SCR_DrawBlendoScaledPic(box_x, box_y, unit * 0.45f, boxalpha,
                                    is_sel ? scr_blendo_pics.w_box_sel : scr_blendo_pics.w_box);
            SCR_DrawBlendoScaledPic(box_x, box_y, unit * 0.45f, alpha,
                                    scr_blendo_pics.w_icon[wslot]);

            char num[8];
            Q_snprintf(num, sizeof(num), "%i", i - 8);
            SCR_DrawString(num_x, Q_rint((-535.0f + 64.0f * (float)i) * unit),
                           UI_DROPSHADOW, COLOR_SETA_F(COLOR_WHITE, alpha), num);

            if (is_sel) {
                SCR_DrawBlendoScaledPic(name_x, box_y, unit * 0.45f, alpha,
                                        scr_blendo_pics.w_name[wslot]);
            }
        }
    }
}

static void SCR_DrawVectorBarSDF(float x, float y, float w, float h,
                                 float radius, float outline_px,
                                 uint32_t fill_rgba, uint32_t outline_rgba)
{
    if (w <= 0.5f || h <= 0.5f)
        return;
    r_ui_sdf_panel_t p;
    memset(&p, 0, sizeof(p));
    if (outline_px > 0.0f) {
        p.x = x - outline_px;
        p.y = y - outline_px;
        p.w = w + outline_px * 2.0f;
        p.h = h + outline_px * 2.0f;
        p.radius = radius + outline_px * 0.5f;
        p.border_width = outline_px;
        p.fill_rgba = fill_rgba;
        p.border_rgba = outline_rgba;
    } else {
        p.x = x;
        p.y = y;
        p.w = w;
        p.h = h;
        p.radius = radius;
        p.border_width = 0.0f;
        p.fill_rgba = fill_rgba;
    }
    R_UI_DrawRoundedRectSDF(&p, NULL);
}

static inline bool SCR_IsQ1Family(void)
{
    return Com_GameIsQ1() || Com_GameIsQ1RE() || Com_GameIsQW() || Com_GameIsHexen2Family();
}

bool SCR_DrawVectorCrosshair(color_t base_color)
{
    int base_style = cl_crosshair_vector ? cl_crosshair_vector->integer : 0;
    int eff_style = CL_CompMP_GetEffectiveCrosshairStyle(base_style);
    if (eff_style <= 0)
        return false;

    int style = Q_clip(eff_style, 1, 5);
    float inv_scale = (scr.hud_scale > 0.001f) ? (1.0f / scr.hud_scale) : 1.0f;

    float cx = (float)r_config.width * 0.5f + (float)ch_x->integer * inv_scale;
    float cy = (float)r_config.height * 0.5f + (float)ch_y->integer * inv_scale;

    float size = Q_clipf(cl_crosshair_size ? cl_crosshair_size->value : 8.0f, 2.0f, 48.0f) *
                 CL_CompMP_GetEffectiveCrosshairSizeScale() * inv_scale;
    float thick = Q_clipf(cl_crosshair_thickness ? cl_crosshair_thickness->value : 2.0f, 1.0f, 12.0f) * inv_scale;
    float gap = Q_clipf(cl_crosshair_gap ? cl_crosshair_gap->value : 4.0f, 0.0f, 36.0f) * inv_scale;
    float outline = Q_clipf(cl_crosshair_outline ? cl_crosshair_outline->value : 1.0f, 0.0f, 4.0f) * inv_scale;
    float alpha = Q_clipf(cl_crosshair_alpha ? cl_crosshair_alpha->value : 0.95f, 0.05f, 1.0f) * (base_color.a / 255.0f);

    color_t col = COLOR_RGBA(56, 242, 120, 255);
    const char *eff_chcolor = CL_CompMP_GetEffectiveCrosshairColor(
        (cl_crosshair_color && cl_crosshair_color->string[0]) ? cl_crosshair_color->string : "");
    if (eff_chcolor && eff_chcolor[0]) {
        color_t parsed;
        if (SCR_ParseColor(eff_chcolor, &parsed))
            col = parsed;
    }

    if (cl_crosshair_health_tint && cl_crosshair_health_tint->integer) {
        int hp = SCR_IsQ1Family()
            ? q1_cl.stats[Q1_STAT_HEALTH]
            : (Com_GameIsSiN() ? cl.frame.ps.stats[SIN_STAT_HEALTH] : cl.frame.ps.stats[STAT_HEALTH]);
        if (hp > 0) {
            float t = Q_clipf((float)hp / 100.0f, 0.0f, 1.0f);
            if (t >= 0.5f) {
                float u = (t - 0.5f) * 2.0f;
                col.r = (uint8_t)Q_rint(245.0f + (56.0f - 245.0f) * u);
                col.g = (uint8_t)Q_rint(200.0f + (242.0f - 200.0f) * u);
                col.b = (uint8_t)Q_rint(48.0f + (120.0f - 48.0f) * u);
            } else {
                float u = t * 2.0f;
                col.r = (uint8_t)Q_rint(239.0f + (245.0f - 239.0f) * u);
                col.g = (uint8_t)Q_rint(56.0f + (200.0f - 56.0f) * u);
                col.b = (uint8_t)Q_rint(56.0f + (48.0f - 56.0f) * u);
            }
        }
    }

    float hit_pulse = 0.0f;
    if (cl_crosshair_hit_pulse && cl_crosshair_hit_pulse->integer &&
        cl.hit_marker_count > 0 && scr_hit_marker_time && scr_hit_marker_time->integer > 0) {
        unsigned elapsed = cls.realtime - cl.hit_marker_time;
        if (elapsed < (unsigned)scr_hit_marker_time->integer) {
            hit_pulse = 1.0f - ((float)elapsed / (float)scr_hit_marker_time->integer);
            gap += hit_pulse * 4.0f * inv_scale;
            col.r = (uint8_t)min(255, (int)Q_rint(col.r + (255.0f - col.r) * hit_pulse * 0.7f));
            col.g = (uint8_t)Q_rint(col.g + (165.0f - col.g) * hit_pulse * 0.7f);
            col.b = (uint8_t)Q_rint(col.b * (1.0f - hit_pulse * 0.7f));
        }
    }

    col.a = (uint8_t)Q_clip((int)Q_rint(alpha * 255.0f), 0, 255);
    uint32_t fill_rgba = col.u32;
    uint32_t out_rgba = COLOR_RGBA(8, 12, 16, (uint8_t)Q_clip((int)Q_rint(alpha * 225.0f), 0, 255)).u32;
    float r_bar = min(thick * 0.35f, 1.5f);

    switch (style) {
    case 1: /* Cross */
        SCR_DrawVectorBarSDF(cx - gap - size, cy - thick * 0.5f, size, thick, r_bar, outline, fill_rgba, out_rgba);
        SCR_DrawVectorBarSDF(cx + gap,        cy - thick * 0.5f, size, thick, r_bar, outline, fill_rgba, out_rgba);
        SCR_DrawVectorBarSDF(cx - thick * 0.5f, cy - gap - size, thick, size, r_bar, outline, fill_rgba, out_rgba);
        SCR_DrawVectorBarSDF(cx - thick * 0.5f, cy + gap,        thick, size, r_bar, outline, fill_rgba, out_rgba);
        break;
    case 2: /* Dot */ {
        float d = max(thick * 2.0f, size * 0.6f);
        SCR_DrawVectorBarSDF(cx - d * 0.5f, cy - d * 0.5f, d, d, d * 0.5f, outline, fill_rgba, out_rgba);
        break;
    }
    case 3: /* Circle ring + center dot */ {
        float radius = max(gap + size * 0.5f, thick * 2.5f);
        if (outline > 0.0f) {
            r_ui_sdf_panel_t ro;
            memset(&ro, 0, sizeof(ro));
            ro.x = cx - radius - outline;
            ro.y = cy - radius - outline;
            ro.w = (radius + outline) * 2.0f;
            ro.h = (radius + outline) * 2.0f;
            ro.radius = radius + outline;
            ro.border_width = thick + outline * 2.0f;
            ro.fill_rgba = 0u;
            ro.border_rgba = out_rgba;
            R_UI_DrawRoundedRectSDF(&ro, NULL);
        }
        r_ui_sdf_panel_t ring;
        memset(&ring, 0, sizeof(ring));
        ring.x = cx - radius;
        ring.y = cy - radius;
        ring.w = radius * 2.0f;
        ring.h = radius * 2.0f;
        ring.radius = radius;
        ring.border_width = thick;
        ring.fill_rgba = 0u;
        ring.border_rgba = fill_rgba;
        R_UI_DrawRoundedRectSDF(&ring, NULL);
        float d = max(thick * 1.25f, 2.0f * inv_scale);
        SCR_DrawVectorBarSDF(cx - d * 0.5f, cy - d * 0.5f, d, d, d * 0.5f, outline * 0.7f, fill_rgba, out_rgba);
        break;
    }
    case 4: /* T-shape (left, right, bottom) */
        SCR_DrawVectorBarSDF(cx - gap - size, cy - thick * 0.5f, size, thick, r_bar, outline, fill_rgba, out_rgba);
        SCR_DrawVectorBarSDF(cx + gap,        cy - thick * 0.5f, size, thick, r_bar, outline, fill_rgba, out_rgba);
        SCR_DrawVectorBarSDF(cx - thick * 0.5f, cy + gap,        thick, size, r_bar, outline, fill_rgba, out_rgba);
        break;
    case 5: /* Bracket [ . ] */ {
        float bw = max(size * 0.45f, thick * 2.0f);
        float bh = max(size * 1.5f, thick * 4.0f);
        float lx = cx - gap - bw;
        float rx = cx + gap;
        float ty = cy - bh * 0.5f;
        float by = cy + bh * 0.5f - thick;
        /* Left bracket */
        SCR_DrawVectorBarSDF(lx, ty, thick, bh, r_bar, outline, fill_rgba, out_rgba);
        SCR_DrawVectorBarSDF(lx, ty, bw, thick, r_bar, outline, fill_rgba, out_rgba);
        SCR_DrawVectorBarSDF(lx, by, bw, thick, r_bar, outline, fill_rgba, out_rgba);
        /* Right bracket */
        SCR_DrawVectorBarSDF(rx + bw - thick, ty, thick, bh, r_bar, outline, fill_rgba, out_rgba);
        SCR_DrawVectorBarSDF(rx, ty, bw, thick, r_bar, outline, fill_rgba, out_rgba);
        SCR_DrawVectorBarSDF(rx, by, bw, thick, r_bar, outline, fill_rgba, out_rgba);
        /* Center dot */
        float d = max(thick * 1.25f, 2.0f * inv_scale);
        SCR_DrawVectorBarSDF(cx - d * 0.5f, cy - d * 0.5f, d, d, d * 0.5f, outline * 0.7f, fill_rgba, out_rgba);
        break;
    }
    default:
        break;
    }

    /* Restore logical HUD scale after physical-pixel SDF rendering */
    R_SetScale(scr.hud_scale);
    return true;
}

static void SCR_DrawCrosshair(color_t base_color)
{
    int x, y;

    if (!scr_crosshair->integer)
        return;
    if (Com_GameIsKingpin()) {
        if (cl.frame.ps.stats[KP_STAT_HIDE_HUD])
            return;
    } else if (!Com_GameIsHeretic2() && !Com_GameIsSiN() && !Com_GameIsDaikatana() &&
               !Com_GameIsAnachronox() && !Com_GameIsSoF()) {
        if (cl.frame.ps.stats[STAT_LAYOUTS] & (LAYOUTS_HIDE_HUD | LAYOUTS_HIDE_CROSSHAIR))
            return;
    }

    if (Com_GameIsBlendo()) {
        const player_state_t *ps = &cl.frame.ps;
        const fntech2_game_profile_t *prof = Com_ActiveGameProfile();
        bool is_tfol = prof && !Q_stricmp(prof->key, "tfol");
        if (ps->stats[STAT_HEALTH] <= 0 ||
            ps->stats[KMQ2_STAT_HUDMSG] == 1 ||
            ps->stats[STAT_SELECTED_ITEM] == 12 ||
            ps->stats[KMQ2_STAT_HINTTITLE] > 0 ||
            (is_tfol && (ps->rdflags & (KMQ2_RDF_LETTERBOX | KMQ2_RDF_CAMERAEFFECT)))) {
            return;
        }

        if (ps->stats[KMQ2_STAT_USEABLE] >= 1) {
            static uint32_t blendo_cur_epoch;
            static bool blendo_cur_resolved;
            static qhandle_t blendo_cur_pic;
            if (!blendo_cur_resolved || blendo_cur_epoch != cls.ref_registration_epoch) {
                blendo_cur_pic = R_RegisterImage("/gfx/m_cur_hover.tga", IT_PIC, IF_OPTIONAL);
                blendo_cur_epoch = cls.ref_registration_epoch;
                blendo_cur_resolved = true;
            }
            qhandle_t finger = blendo_cur_pic;
            int fw = max(16, Q_rint((float)scr.hud_width * 0.035f));
            int fh = max(24, Q_rint((float)scr.hud_height * 0.10f));
            if (finger) {
                R_DrawStretchPic((scr.hud_width - fw) / 2, (scr.hud_height - fh) / 2,
                                 fw, fh, COLOR_WHITE, finger);
            }

            const char *key = Key_GetBinding("+use");
            char keybuf[32];
            if (key && key[0]) {
                Q_strlcpy(keybuf, key, sizeof(keybuf));
                if (!keybuf[1] && keybuf[0] >= 'a' && keybuf[0] <= 'z')
                    keybuf[0] = (char)(keybuf[0] - 'a' + 'A');
            } else {
                Q_strlcpy(keybuf, "???", sizeof(keybuf));
            }

            SCR_DrawString(scr.hud_width / 2, (scr.hud_height / 2) + (fh / 2) + 4,
                           UI_CENTER | UI_DROPSHADOW, COLOR_WHITE, keybuf);
            return;
        }
    }

    SCR_DrawPOIs(base_color);

    x = (scr.hud_width - scr.crosshair_width) / 2;
    y = (scr.hud_height - scr.crosshair_height) / 2;

    color_t crosshair_color = scr.crosshair_color;
    crosshair_color.a = (crosshair_color.a * base_color.a) / 255;

    if (!SCR_DrawVectorCrosshair(base_color) && scr.crosshair_pic) {
        R_DrawStretchPic(x + ch_x->integer,
                         y + ch_y->integer,
                         scr.crosshair_width,
                         scr.crosshair_height,
                         crosshair_color,
                         scr.crosshair_pic);
    }

    SCR_DrawHitMarker(crosshair_color);

    SCR_DrawDamageDisplays(crosshair_color);
}

static char      scr_cached_kills_map[MAX_QPATH];

static void SCR_UpdateCachedKillsFromLayout(void)
{
    if (strcmp(scr_cached_kills_map, cl.mapname) != 0) {
        Q_strlcpy(scr_cached_kills_map, cl.mapname, sizeof(scr_cached_kills_map));
        scr_cached_kills = -1;
        scr_cached_kills_total = -1;
        scr_cached_secrets = -1;
        scr_cached_secrets_total = -1;
    }
    if (!cl.cgame_data.layout[0])
        return;
    const char *p = cl.cgame_data.layout;
    while ((p = strstr(p, "Monsters")) != NULL) {
        const char *slash = strchr(p, '/');
        if (slash && (slash - p) < 48) {
            const char *d = slash - 1;
            while (d > p && *d >= '0' && *d <= '9') d--;
            if (d + 1 < slash) {
                scr_cached_kills = atoi(d + 1);
                scr_cached_kills_total = atoi(slash + 1);
            }
        }
        p += 8;
    }
    p = cl.cgame_data.layout;
    while ((p = strstr(p, "Secrets")) != NULL) {
        const char *slash = strchr(p, '/');
        if (slash && (slash - p) < 48) {
            const char *d = slash - 1;
            while (d > p && *d >= '0' && *d <= '9') d--;
            if (d + 1 < slash) {
                scr_cached_secrets = atoi(d + 1);
                scr_cached_secrets_total = atoi(slash + 1);
            }
        }
        p += 7;
    }
}

static int SCR_DrawTelemetry(const vrect_t *hud_rect, color_t base_color)
{
    bool show_fps = scr_showfps && scr_showfps->integer;
    bool show_ft  = scr_showframetime && scr_showframetime->integer;
    bool show_spd = scr_showspeed && scr_showspeed->integer;
    bool show_tmr = scr_showtimer && scr_showtimer->integer;
    bool show_ks  = scr_showkills && scr_showkills->integer;
    if (!show_fps && !show_ft && !show_spd && !show_tmr && !show_ks)
        return 0;

    if (cls.frametime > 0.0001f && cls.frametime < 1.0f) {
        scr_smooth_frametime = scr_smooth_frametime * 0.9f + cls.frametime * 0.1f;
    }

    char lines[6][64];
    int count = 0;

    if (show_fps || show_ft) {
        float ft_ms = scr_smooth_frametime * 1000.0f;
        int fps = (scr_smooth_frametime > 0.0001f) ? Q_rint(1.0f / scr_smooth_frametime) : 0;
        if (show_fps && show_ft)
            Q_snprintf(lines[count++], sizeof(lines[0]), "^3%4d FPS  ^9%.1f ms", fps, ft_ms);
        else if (show_fps)
            Q_snprintf(lines[count++], sizeof(lines[0]), "^3%4d FPS", fps);
        else
            Q_snprintf(lines[count++], sizeof(lines[0]), "^5%.2f ms", ft_ms);
    }

    if (show_spd) {
        float vx = SCR_IsQ1Family() ? q1_cl.velocity[0] : cl.predicted_velocity[0];
        float vy = SCR_IsQ1Family() ? q1_cl.velocity[1] : cl.predicted_velocity[1];
        int ups = Q_rint(sqrtf(vx * vx + vy * vy));
        Q_snprintf(lines[count++], sizeof(lines[0]), "^5%4d ups", ups);
    }

    if (show_tmr) {
        unsigned ms = SCR_IsQ1Family() ? (unsigned)max(0.0, q1_cl.time * 1000.0) : (unsigned)cl.time;
        unsigned total_tenths = ms / 100u;
        unsigned mins = total_tenths / 600u;
        unsigned secs = (total_tenths / 10u) % 60u;
        unsigned tenths = total_tenths % 10u;
        Q_snprintf(lines[count++], sizeof(lines[0]), "^7%02u:%02u.%u", mins, secs, tenths);
    }

    if (show_ks) {
        if (SCR_IsQ1Family()) {
            Q_snprintf(lines[count++], sizeof(lines[0]), "^2K:%d/%d  ^3S:%d/%d",
                       q1_cl.stats[Q1_STAT_MONSTERS], q1_cl.stats[Q1_STAT_TOTALMONSTERS],
                       q1_cl.stats[Q1_STAT_SECRETS], q1_cl.stats[Q1_STAT_TOTALSECRETS]);
        } else {
            SCR_UpdateCachedKillsFromLayout();
            if (scr_cached_kills_total >= 0 || scr_cached_secrets_total >= 0) {
                Q_snprintf(lines[count++], sizeof(lines[0]), "^2K:%d/%d  ^3S:%d/%d",
                           max(0, scr_cached_kills), max(0, scr_cached_kills_total),
                           max(0, scr_cached_secrets), max(0, scr_cached_secrets_total));
            } else {
                Q_snprintf(lines[count++], sizeof(lines[0]), "^2K:%d  ^3S:--",
                           cl.frame.ps.stats[STAT_FRAGS]);
            }
        }
    }

    if (count == 0)
        return 0;

    int max_vis = 0;
    for (int i = 0; i < count; ++i) {
        int vis = (int)Aspect_VisibleStringLength(lines[i], sizeof(lines[i]));
        if (vis > max_vis)
            max_vis = vis;
    }

    int pad_x = 6;
    int pad_y = 4;
    int line_h = CONCHAR_HEIGHT + 2;
    int box_w = max_vis * CONCHAR_WIDTH + pad_x * 2 + 2;
    int box_h = count * line_h + pad_y * 2 - 2;
    int margin = 8;
    int rx = hud_rect->x + hud_rect->width - margin;
    int box_x = max(hud_rect->x + margin, rx - box_w);
    int box_y = hud_rect->y + margin;

    float a = base_color.a / 255.0f;
    color_t bg = COLOR_RGBA(10, 14, 20, (int)Q_rint(176.0f * a));
    color_t accent = COLOR_RGBA(245, 158, 11, (int)Q_rint(220.0f * a));
    R_DrawFill32(box_x, box_y, box_w, box_h, bg);
    R_DrawFill32(box_x + box_w - 2, box_y, 2, box_h, accent);

    for (int i = 0; i < count; ++i) {
        SCR_DrawString(box_x + box_w - 2 - pad_x, box_y + pad_y + i * line_h,
                       UI_RIGHT | UI_DROPSHADOW, base_color, lines[i]);
    }
    return box_y + box_h;
}

static void SCR_DrawNowPlaying(color_t base_color, int top_occupied_bottom_y)
{
    char title[128];
    char fmt[16];
    bool paused = false;
    float toast_alpha = 0.0f;

    if (!OGG_GetNowPlaying(title, sizeof(title), fmt, sizeof(fmt), &paused, &toast_alpha))
        return;
    if (toast_alpha <= 0.01f)
        return;

    char line[192];
    if (fmt[0]) {
        Q_snprintf(line, sizeof(line), "%s %s [%s]",
                   paused ? "PAUSED:" : "NOW PLAYING:", title, fmt);
    } else {
        Q_snprintf(line, sizeof(line), "%s %s",
                   paused ? "PAUSED:" : "NOW PLAYING:", title);
    }

    vrect_t rect = scr_active_hud_rect;
    if (rect.width <= 0 || rect.height <= 0) {
        rect.x = 0;
        rect.y = 0;
        rect.width = scr.hud_width;
        rect.height = scr.hud_height;
    }

    int text_w = (int)strlen(line) * CONCHAR_WIDTH;
    int pad_x = 8;
    int pad_y = 4;
    int box_w = text_w + pad_x * 2 + 3;
    int box_h = CONCHAR_HEIGHT + pad_y * 2;
    int margin = 8;
    int box_x = rect.x + rect.width - box_w - margin;
    int box_y = (top_occupied_bottom_y > 0)
        ? (top_occupied_bottom_y + 4)
        : (rect.y + margin);

    if (box_x < rect.x + margin)
        box_x = rect.x + margin;

    float a = toast_alpha * (base_color.a / 255.0f);
    color_t bg = COLOR_RGBA(12, 16, 22, (int)Q_rint(196.0f * a));
    color_t accent = paused
        ? COLOR_RGBA(148, 163, 184, (int)Q_rint(235.0f * a))
        : COLOR_RGBA(245, 158, 11, (int)Q_rint(240.0f * a));
    color_t fg = COLOR_RGBA(242, 246, 250, (int)Q_rint(255.0f * a));

    R_DrawFill32(box_x, box_y, box_w, box_h, bg);
    R_DrawFill32(box_x, box_y, 3, box_h, accent);
    SCR_DrawString(box_x + 3 + pad_x, box_y + pad_y, UI_DROPSHADOW, fg, line);
}

static void SCR_DrawSubtitles(color_t base_color)
{
    s_subtitle_line_t lines[4];
    size_t count = S_Subtitles_GetVisible(lines, q_countof(lines));
    if (count == 0)
        return;

    static cvar_t *cl_subtitles_scale_cvar;
    if (!cl_subtitles_scale_cvar)
        cl_subtitles_scale_cvar = Cvar_FindVar("cl_subtitles_scale");
    float scale_mult = cl_subtitles_scale_cvar
        ? Cvar_ClampValue(cl_subtitles_scale_cvar, 0.5f, 2.0f)
        : 1.0f;

    float draw_scale = scr.hud_scale / scale_mult;
    int view_w = scr.hud_width;
    int view_h = scr.hud_height;
    bool custom_scale = fabsf(scale_mult - 1.0f) > 0.01f;
    if (custom_scale) {
        R_SetScale(draw_scale);
        view_w = Q_rint(r_config.width * draw_scale);
        view_h = Q_rint(r_config.height * draw_scale);
    }

    int pad_x = 10;
    int pad_y = 4;
    int line_gap = 3;
    int avail_w = custom_scale ? view_w
        : (scr_active_hud_rect.width > 0 ? scr_active_hud_rect.width : view_w);
    int max_chars = (avail_w - 48) / CONCHAR_WIDTH;
    if (max_chars < 24) max_chars = 24;
    if (max_chars > 72) max_chars = 72;

    /* Anchor safely above classic Q2/Q1 bottom status bar (~58 HUD px clearance) */
    int bottom_y = view_h - Q_rint(58.0f / scale_mult);
    if (bottom_y < 40)
        bottom_y = view_h - 16;

    for (int i = (int)count - 1; i >= 0; i--) {
        char formatted[340];
        S_Subtitles_FormatLine(&lines[i], formatted, sizeof(formatted));

        int len = (int)strlen(formatted);
        if (len > max_chars) {
            int cut = max_chars - 3;
            /* Step back past any UTF-8 continuation bytes so we don't split a codepoint. */
            while (cut > 0 && (((unsigned char)formatted[cut] & 0xC0u) == 0x80u))
                cut--;
            formatted[cut] = '.';
            formatted[cut + 1] = '.';
            formatted[cut + 2] = '.';
            formatted[cut + 3] = '\0';
            len = cut + 3;
        }

        int text_w = len * CONCHAR_WIDTH;
        int box_w = text_w + pad_x * 2 + 4;
        int box_h = CONCHAR_HEIGHT + pad_y * 2;
        int box_x = (view_w - box_w) / 2;
        int box_y = bottom_y - box_h;
        if (box_x < 8) box_x = 8;
        if (box_y < 24) break;

        float a = lines[i].alpha * (base_color.a / 255.0f);
        color_t bg = COLOR_RGBA(8, 12, 16, (int)Q_rint(210.0f * a));
        color_t accent = lines[i].is_dialogue
            ? COLOR_RGBA(245, 158, 11, (int)Q_rint(240.0f * a))
            : COLOR_RGBA(96, 165, 250, (int)Q_rint(230.0f * a));
        color_t fg = COLOR_RGBA(245, 248, 252, (int)Q_rint(255.0f * a));

        R_DrawFill32(box_x, box_y, box_w, box_h, bg);
        R_DrawFill32(box_x, box_y, 3, box_h, accent);
        SCR_DrawString(box_x + 3 + pad_x, box_y + pad_y, UI_DROPSHADOW, fg, formatted);

        bottom_y = box_y - line_gap;
    }

    if (custom_scale)
        R_SetScale(scr.hud_scale);
}

static void SCR_Draw2D(void)
{
    if (scr_draw2d->integer <= 0)
        return;     // turn off for screenshots

    if (cls.key_dest & KEY_MENU)
        return;

    R_SetScale(scr.hud_scale);

    scr.hud_height = Q_rint(scr.hud_height * scr.hud_scale);
    scr.hud_width = Q_rint(scr.hud_width * scr.hud_scale);

    aspect_crop_rect_t hud_aspect = Aspect_CalcHudViewportRect(
        scr.hud_width, scr.hud_height, scr_hud_aspect ? scr_hud_aspect->string : "auto");
    scr_active_hud_rect.x = hud_aspect.x;
    scr_active_hud_rect.y = hud_aspect.y;
    scr_active_hud_rect.width = hud_aspect.width;
    scr_active_hud_rect.height = hud_aspect.height;
    
    // the rest of 2D elements share common alpha
    color_t color = COLOR_SETA_F(COLOR_WHITE, Cvar_ClampValue(scr_alpha, 0, 1));

    // Blendo Games vignette / title cards / viewfinder / weapon box / letterbox
    if (Com_GameIsBlendo())
        SCR_DrawBlendoHUD(color);

    // crosshair has its own color and alpha
    SCR_DrawCrosshair(color);

    if (scr_timegraph->integer)
        SCR_DebugGraph(cls.frametime * 300, 0xdc);

    if (scr_debuggraph->integer || scr_timegraph->integer || scr_netgraph->integer)
        SCR_DrawDebugGraph();

    /* Draw optional modern RmlUi HUD or classic cgame HUD elements
     * Note: a scaling factor of 1 is fine, we're passing a "pre-scale" HUD rect
     * and the drawing functions do the scaling */
    CG_BeginHudFrame();
    bool modern_hud = UI_Modern_DrawHud(cls.realtime);
    fntech2_hud_clearance_t hud_cl;
    UI_Modern_GetHudClearance(&hud_cl);
    R_SetScale(scr.hud_scale);
    if (!modern_hud) {
        float safe_zone = Q_clipf(scr_safe_zone->value, 0.0f, 0.25f);
        vrect_t hud_rect = scr_active_hud_rect;
        vrect_t hud_safe = {Q_rint(hud_rect.width * safe_zone), Q_rint(hud_rect.height * safe_zone)};
        if (cgame && cgame->DrawHUD)
            cgame->DrawHUD(0, &cl.cgame_data, hud_rect, hud_safe, 1, 0, &cl.frame.ps);
    } else if (Com_GameIsSoF()) {
        /* Preserve SoF NVG tint, flashpak whiteout, sniper scope & tactical reticle */
        HUD_DrawSoFOverlaysOnly(scr_active_hud_rect, &cl.frame.ps);
    }

    int telemetry_bottom_y = hud_cl.modern_owns_telemetry
        ? 0
        : SCR_DrawTelemetry(&scr_active_hud_rect, color);

    CL_CompMP_DrawOverlays(scr_active_hud_rect.x, scr_active_hud_rect.y,
                           scr_active_hud_rect.width, scr_active_hud_rect.height,
                           Cvar_ClampValue(scr_alpha, 0, 1));

    CL_Carousel_Draw();

    CL_Wheel_Draw();

    SCR_DrawNet(color);

    SCR_DrawObjects(color);

    SCR_DrawChatHUD(color);

    SCR_DrawTurtle(color);

    SCR_DrawPause(color);

    if (!modern_hud) {
        SCR_DrawNowPlaying(color, telemetry_bottom_y);
        SCR_DrawSubtitles(color);
    }

    // debug stats have no alpha

#if USE_DEBUG
    SCR_DrawDebugStats();
    SCR_DrawDebugPmove();
#endif

    R_SetScale(1.0f);
}

static void SCR_DrawActive(void)
{
    if (Com_GameIsUfoAI()) {
        UFOAI_RenderFrame();
        return;
    }

    if (Com_GameUsesQ1Runtime()) {
        Q1_CL_RenderScene();
        if (scr_draw2d->integer > 0) {
            bool q1_modern = !(cls.key_dest & KEY_MENU) && UI_Modern_DrawHud(cls.realtime);
            if (!q1_modern) {
                Q1_CL_Draw2D();
                if (!(cls.key_dest & KEY_MENU)) {
                    R_SetScale(scr.hud_scale);
                    scr.hud_height = Q_rint(r_config.height * scr.hud_scale);
                    scr.hud_width = Q_rint(r_config.width * scr.hud_scale);
                    aspect_crop_rect_t hud_aspect = Aspect_CalcHudViewportRect(
                        scr.hud_width, scr.hud_height,
                        scr_hud_aspect ? scr_hud_aspect->string : "auto");
                    scr_active_hud_rect.x = hud_aspect.x;
                    scr_active_hud_rect.y = hud_aspect.y;
                    scr_active_hud_rect.width = hud_aspect.width;
                    scr_active_hud_rect.height = hud_aspect.height;
                    color_t color = COLOR_SETA_F(COLOR_WHITE, Cvar_ClampValue(scr_alpha, 0, 1));
                    SCR_DrawNowPlaying(color, 0);
                    SCR_DrawSubtitles(color);
                    R_SetScale(1.0f);
                }
            } else {
                /* Preserve Q1/Hexen II crosshair, pause graphic & load-pause prompt */
                Q1_CL_DrawCrosshairAndPauseOverlay();
            }
            if (!(cls.key_dest & KEY_MENU)) {
                scr.hud_height = r_config.height;
                scr.hud_width = r_config.width;
                SCR_DrawDemo();
            }
        }
        return;
    }

    // if full screen menu is up, do nothing at all
    if (!UI_IsTransparent())
        return;

    // draw black background if not active
    if (cls.state < ca_active) {
        if (!(R_IsVulkan() && UI_Modern_IsActive())) {
            R_DrawFill8(0, 0, r_config.width, r_config.height, 0);
        }
        return;
    }

    if (cls.state == ca_cinematic) {
        SCR_DrawCinematic();
        return;
    }

    // start with full screen HUD
    scr.hud_height = r_config.height;
    scr.hud_width = r_config.width;

    SCR_DrawDemo();

    SCR_CalcVrect();

    // clear any dirty part of the background
    SCR_TileClear();

    // draw 3D game view
    V_RenderView();

    // draw all 2D elements
    SCR_Draw2D();
}

//=======================================================

static bool SCR_MenuBlurSceneActive(void)
{
    if (Com_GameIsUfoAI()) {
        return false;
    }
    if (Com_GameUsesQ1Runtime()) {
        return Q1_CL_IsActive();
    }
    return cls.state == ca_active;
}

static float SCR_UpdateMenuBlurStrength(void)
{
    static float    blur_strength = 0.0f;
    static unsigned blur_last_ms  = 0;
    static bool     blur_has_time = false;
    static cvar_t   *reduced_motion_var = NULL;

    if (!SCR_MenuBlurSceneActive() || !UI_Modern_Enabled() ||
        !UI_Modern_IsTransparent()) {
        blur_strength = 0.0f;
        blur_last_ms = cls.realtime;
        blur_has_time = true;
        return 0.0f;
    }

    const bool menu_active = UI_Modern_IsActive() &&
        ((Key_GetDest() & KEY_MENU) != 0);
    float target = 0.0f;
    if (menu_active && cl_menuBlur) {
        float v = cl_menuBlur->value;
        if (v == v && v > 0.0f) {
            target = v > 1.0f ? 1.0f : v;
        }
    }

    unsigned dt_ms = 0;
    if (blur_has_time && cls.realtime >= blur_last_ms) {
        dt_ms = cls.realtime - blur_last_ms;
    }
    blur_last_ms = cls.realtime;
    blur_has_time = true;

    if (!reduced_motion_var) {
        reduced_motion_var = Cvar_FindVar("ui_reduced_motion");
    }
    const bool instant = reduced_motion_var && reduced_motion_var->integer != 0;
    blur_strength = R_MenuBlur_StepRamp(blur_strength, target, dt_ms, instant);
    return blur_strength;
}

/*
==================
SCR_UpdateScreen

This is called every frame, and can also be called explicitly to flush
text to the screen.
==================
*/
void SCR_UpdateScreen(void)
{
    static int recursive;

    if (!scr.initialized) {
        return;             // not initialized yet
    }

    // if the screen is disabled (loading plaque is up), do nothing at all
    if (cls.disable_screen) {
        // Recover immediately if nothing is connecting/loading or the user opened UI/console (#120)
        if ((cls.key_dest & (KEY_CONSOLE | KEY_MENU)) ||
            (cls.state == ca_disconnected && !Cvar_VariableInteger("sv_running"))) {
            cls.disable_screen = 0;
        } else {
            unsigned delta = Sys_Milliseconds() - cls.disable_screen;

            if (delta < 120 * 1000) {
                return;
            }

            cls.disable_screen = 0;
            Com_Printf("Loading plaque timed out.\n");
        }
    }

    if (recursive > 1) {
        Com_Error(ERR_FATAL, "%s: recursively called", __func__);
    }

    recursive++;

    R_BeginFrame();

    // do 3D refresh drawing
    SCR_DrawActive();

    // apply soft focus behind retained in-game menus
    {
        float menu_blur_strength = SCR_UpdateMenuBlurStrength();
        if (menu_blur_strength > 0.0f) {
            R_DrawMenuBlur(menu_blur_strength);
        }
    }

    // draw main menu
    UI_Draw(cls.realtime);

    // draw console
    Con_DrawConsole();

    // draw on-screen keyboard overlay (serves retained console or retained UI fields)
    UI_Modern_DrawOsk(cls.realtime);

    // draw loading plaque
    SCR_DrawLoading();

    // PERF-10: draw stats overlay on client thread before R_EndFrame submission
    if (SCR_StatActive()) {
        SCR_DrawStats();
    }

    R_EndFrame();

    if (cls.state == ca_active) {
        CL_NotifySaveLoadFrameRendered();
    }

    recursive--;
}
