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
#include "q1/q1_server.h"
#include "client/client.h"
#include "client/keys.h"
#include "client/sound/sound.h"
#include "common/cmd.h"
#include "common/common.h"
#include "common/cvar.h"
#include "common/files.h"
#include "common/game_profile.h"
#include "refresh/refresh.h"
#include "system/system.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef enum {
    H2_M_NONE = -1,
    H2_M_MAIN = 0,
    H2_M_SINGLEPLAYER = 1,
    H2_M_CLASS = 2,
    H2_M_DIFFICULTY = 3,
    H2_M_LOAD = 4,
    H2_M_SAVE = 5,
    H2_M_MULTIPLAYER = 6,
    H2_M_OPTIONS = 7,
    H2_M_QUIT = 8,
} h2_menu_page_t;

#define H2_MAX_SAVES 8

static h2_menu_page_t h2_m_page = H2_M_NONE;
static int            h2_m_cursor;
static int            h2_m_selected_class = H2_CLASS_PALADIN;
static int            h2_m_selected_skill = 1;
static char           h2_m_save_comments[H2_MAX_SAVES][40];
static bool           h2_m_save_loadable[H2_MAX_SAVES];

/* Optional retail Hexen II menu artwork (gracefully degrades to crisp gothic UI when absent) */
static qhandle_t      h2_pic_hplaque;
static qhandle_t      h2_pic_title0;
static qhandle_t      h2_pic_title1;
static qhandle_t      h2_pic_title2;
static qhandle_t      h2_pic_title3;
static qhandle_t      h2_pic_title4;
static qhandle_t      h2_pic_title5;
static qhandle_t      h2_pic_netp[H2_NUM_CLASSES];

static bool H2_Menu_HasDemoness(void)
{
    if (fs_game && !Q_stricmp(fs_game->string, "portals")) {
        return true;
    }
    if (FS_FileExists("gfx/menu/netp5.lmp") || FS_FileExists("maps/keep1.bsp")) {
        return true;
    }
    return false;
}

static int H2_Menu_ClassCount(void)
{
    if (Com_GameIsHexenWorld()) {
        return HW_MAX_PLAYER_CLASS;
    }
    return H2_Menu_HasDemoness() ? 5 : 4;
}

static const char *H2_Menu_StartMap(void)
{
    if (Com_GameIsHexenWorld()) {
        if (FS_FileExists("maps/hw1.bsp"))    return "hw1";
        if (FS_FileExists("maps/siege.bsp"))  return "siege";
        if (FS_FileExists("maps/ravdm1.bsp")) return "ravdm1";
        if (FS_FileExists("maps/demo1.bsp"))  return "demo1";
        return "hw1";
    }
    if (fs_game && !Q_stricmp(fs_game->string, "portals") && FS_FileExists("maps/keep1.bsp")) {
        return "keep1";
    }
    if (FS_FileExists("maps/demo1.bsp")) {
        return "demo1";
    }
    if (FS_FileExists("maps/start.bsp")) {
        return "start";
    }
    if (FS_FileExists("maps/keep1.bsp")) {
        return "keep1";
    }
    return "demo1";
}

static void H2_Menu_ScanSaves(void)
{
    for (int i = 0; i < H2_MAX_SAVES; i++) {
        char slot[16];
        Q_snprintf(slot, sizeof(slot), "s%d", i);
        if (Q1_SV_ReadSaveComment(slot, h2_m_save_comments[i])) {
            h2_m_save_loadable[i] = true;
        } else {
            Q_strlcpy(h2_m_save_comments[i], "--- UNUSED SLOT ---", sizeof(h2_m_save_comments[i]));
            h2_m_save_loadable[i] = false;
        }
    }
}

void H2_Menu_Init(void)
{
    h2_m_page = H2_M_NONE;
    h2_m_cursor = 0;
    cvar_t *pc = Cvar_FindVar("cl_playerclass");
    int max_cls = Com_GameIsHexenWorld() ? HW_MAX_PLAYER_CLASS : H2_CLASS_DEMONESS;
    if (pc && pc->integer >= H2_CLASS_PALADIN && pc->integer <= max_cls) {
        h2_m_selected_class = pc->integer;
    } else {
        h2_m_selected_class = H2_CLASS_PALADIN;
    }
}

void H2_Menu_RegisterMedia(void)
{
    h2_pic_hplaque = Q1_RegisterLmpPic("gfx/menu/hplaque.lmp", true);
    h2_pic_title0  = Q1_RegisterLmpPic("gfx/menu/title0.lmp", true);
    h2_pic_title1  = Q1_RegisterLmpPic("gfx/menu/title1.lmp", true);
    h2_pic_title2  = Q1_RegisterLmpPic("gfx/menu/title2.lmp", true);
    h2_pic_title3  = Q1_RegisterLmpPic("gfx/menu/title3.lmp", true);
    h2_pic_title4  = Q1_RegisterLmpPic("gfx/menu/title4.lmp", true);
    h2_pic_title5  = Q1_RegisterLmpPic("gfx/menu/title5.lmp", true);
    for (int i = 0; i < H2_NUM_CLASSES; i++) {
        char path[64];
        Q_snprintf(path, sizeof(path), "gfx/menu/netp%d.lmp", i + 1);
        h2_pic_netp[i] = Q1_RegisterLmpPic(path, true);
    }
}

void H2_Menu_Open(int page)
{
    if (page < 0) {
        H2_Menu_Close();
        return;
    }
    switch (page) {
    case 0: h2_m_page = H2_M_MAIN; break;
    case 1: h2_m_page = H2_M_SINGLEPLAYER; break;
    case 2: H2_Menu_ScanSaves(); h2_m_page = H2_M_LOAD; break;
    case 3: H2_Menu_ScanSaves(); h2_m_page = H2_M_SAVE; break;
    case 4: h2_m_page = H2_M_MULTIPLAYER; break;
    case 6: h2_m_page = H2_M_OPTIONS; break;
    case 10: h2_m_page = H2_M_QUIT; break;
    default: h2_m_page = H2_M_MAIN; break;
    }
    h2_m_cursor = 0;
    Key_SetDest((Key_GetDest() & ~KEY_CONSOLE) | KEY_MENU);
    S_StartLocalSound("raven/menu1.wav");
}

void H2_Menu_Close(void)
{
    h2_m_page = H2_M_NONE;
    Key_SetDest(Key_GetDest() & ~KEY_MENU);
}

bool H2_Menu_IsOpen(void)
{
    return h2_m_page != H2_M_NONE;
}

static void H2_M_DrawText(int x, int y, int sc, const char *text, color_t color)
{
    qhandle_t font = Q1_GetConcharsFont();
    if (!font || !text) return;
    int px = x;
    while (*text) {
        unsigned char c = (unsigned char)*text++;
        R_DrawStretchChar(px, y, 8 * sc, 8 * sc, 0, c, color, font);
        px += 8 * sc;
    }
}

static void H2_M_DrawCenteredText(int cx, int y, int sc, const char *text, color_t color)
{
    if (!text) return;
    int w = (int)strlen(text) * 8 * sc;
    H2_M_DrawText(cx - w / 2, y, sc, text, color);
}

static void H2_M_DrawBanner(int cx, int y, int sc, qhandle_t pic, const char *fallback)
{
    if (pic) {
        int w = 0, h = 0;
        R_GetPicSize(&w, &h, pic);
        if (w > 0 && h > 0) {
            R_DrawStretchPic(cx - (w * sc) / 2, y, w * sc, h * sc, COLOR_WHITE, pic);
            return;
        }
    }
    H2_M_DrawCenteredText(cx, y + 6 * sc, sc, fallback, COLOR_RGBA(238, 198, 96, 255));
}

void H2_Menu_Draw(void)
{
    if (h2_m_page == H2_M_NONE) return;

    int sw = r_config.width;
    int sh = r_config.height;
    int sc = max(1, min(sw / 360, sh / 260));
    int panel_w = min(sw - 32, 300 * sc);
    int panel_h = min(sh - 32, 210 * sc);
    int px = (sw - panel_w) / 2;
    int py = (sh - panel_h) / 2;
    int cx = sw / 2;

    /* Gothic parchment/obsidian backing with gilded border */
    R_DrawFill32(0, 0, sw, sh, COLOR_RGBA(8, 5, 6, 150));
    R_DrawFill32(px, py, panel_w, panel_h, COLOR_RGBA(22, 14, 16, 232));
    R_DrawFill32(px, py, panel_w, 2 * sc, COLOR_RGBA(186, 142, 54, 255));
    R_DrawFill32(px, py + panel_h - 2 * sc, panel_w, 2 * sc, COLOR_RGBA(186, 142, 54, 255));
    R_DrawFill32(px, py, 2 * sc, panel_h, COLOR_RGBA(130, 94, 34, 255));
    R_DrawFill32(px + panel_w - 2 * sc, py, 2 * sc, panel_h, COLOR_RGBA(130, 94, 34, 255));

    if (h2_pic_hplaque) {
        int pw = 0, ph = 0;
        R_GetPicSize(&pw, &ph, h2_pic_hplaque);
        if (pw > 0 && ph > 0) {
            R_DrawStretchPic(px + 8 * sc, py + 8 * sc, pw * sc, ph * sc, COLOR_WHITE, h2_pic_hplaque);
        }
    }

    const color_t col_sel   = COLOR_RGBA(255, 224, 112, 255);
    const color_t col_norm  = COLOR_RGBA(212, 198, 168, 255);
    const color_t col_dim   = COLOR_RGBA(145, 134, 116, 255);
    const int item_x = px + 44 * sc;
    const int base_y = py + 52 * sc;
    const int step_y = 16 * sc;

    switch (h2_m_page) {
    case H2_M_MAIN: {
        static const char *const items[] = {
            "SINGLE PLAYER",
            "MULTIPLAYER",
            "OPTIONS",
            "QUIT"
        };
        H2_M_DrawBanner(cx, py + 12 * sc, sc, h2_pic_title0,
                        Com_GameIsHexenWorld() ? "HEXENWORLD" : "HEXEN II");
        for (int i = 0; i < 4; i++) {
            color_t c = (i == h2_m_cursor) ? col_sel : col_norm;
            if (i == h2_m_cursor) {
                H2_M_DrawText(item_x - 14 * sc, base_y + i * step_y, sc, ">", col_sel);
            }
            H2_M_DrawText(item_x, base_y + i * step_y, sc, items[i], c);
        }
        H2_M_DrawCenteredText(cx, py + panel_h - 18 * sc, sc,
                              Com_GameIsHexenWorld()
                                  ? "fnTech2 Unified HexenWorld Runtime"
                                  : "fnTech2 Unified Hexen II Runtime",
                              col_dim);
        break;
    }

    case H2_M_SINGLEPLAYER: {
        static const char *const items[] = {
            "NEW GAME",
            "LOAD GAME",
            "SAVE GAME",
            "BACK"
        };
        H2_M_DrawBanner(cx, py + 12 * sc, sc, h2_pic_title1, "SINGLE PLAYER");
        for (int i = 0; i < 4; i++) {
            color_t c = (i == h2_m_cursor) ? col_sel : col_norm;
            if (i == h2_m_cursor) {
                H2_M_DrawText(item_x - 14 * sc, base_y + i * step_y, sc, ">", col_sel);
            }
            H2_M_DrawText(item_x, base_y + i * step_y, sc, items[i], c);
        }
        break;
    }

    case H2_M_CLASS: {
        int count = H2_Menu_ClassCount();
        H2_M_DrawBanner(cx, py + 12 * sc, sc, h2_pic_title2, "CHOOSE YOUR CLASS");
        for (int i = 0; i < count; i++) {
            int cls = i + 1;
            color_t c = (i == h2_m_cursor) ? col_sel : col_norm;
            if (i == h2_m_cursor) {
                H2_M_DrawText(item_x - 14 * sc, base_y + i * step_y, sc, ">", col_sel);
            }
            H2_M_DrawText(item_x, base_y + i * step_y, sc, H2_ClassName(cls), c);
        }
        if (h2_m_cursor >= 0 && h2_m_cursor < H2_NUM_CLASSES && h2_pic_netp[h2_m_cursor]) {
            int pw = 0, ph = 0;
            R_GetPicSize(&pw, &ph, h2_pic_netp[h2_m_cursor]);
            if (pw > 0 && ph > 0) {
                R_DrawStretchPic(px + panel_w - (pw + 16) * sc, base_y,
                                 pw * sc, ph * sc, COLOR_WHITE, h2_pic_netp[h2_m_cursor]);
            }
        }
        H2_M_DrawCenteredText(cx, py + panel_h - 18 * sc, sc,
                              "ENTER: Select Class  ESC: Back", col_dim);
        break;
    }

    case H2_M_DIFFICULTY: {
        H2_M_DrawBanner(cx, py + 12 * sc, sc, h2_pic_title5, "CHOOSE DIFFICULTY");
        H2_M_DrawCenteredText(cx, py + 34 * sc, sc,
                              va("Class: %s", H2_ClassName(h2_m_selected_class)), col_dim);
        for (int s = 0; s < 4; s++) {
            color_t c = (s == h2_m_cursor) ? col_sel : col_norm;
            if (s == h2_m_cursor) {
                H2_M_DrawText(item_x - 14 * sc, base_y + s * step_y, sc, ">", col_sel);
            }
            H2_M_DrawText(item_x, base_y + s * step_y, sc,
                          H2_DifficultyName(h2_m_selected_class, s), c);
        }
        H2_M_DrawCenteredText(cx, py + panel_h - 18 * sc, sc,
                              "ENTER: Begin Quest  ESC: Back", col_dim);
        break;
    }

    case H2_M_LOAD:
    case H2_M_SAVE: {
        bool is_save = (h2_m_page == H2_M_SAVE);
        H2_M_DrawBanner(cx, py + 12 * sc, sc, is_save ? h2_pic_title3 : h2_pic_title4,
                        is_save ? "SAVE GAME" : "LOAD GAME");
        for (int i = 0; i < H2_MAX_SAVES; i++) {
            int ry = base_y + i * (13 * sc);
            color_t c = (i == h2_m_cursor) ? col_sel : (h2_m_save_loadable[i] ? col_norm : col_dim);
            if (i == h2_m_cursor) {
                H2_M_DrawText(px + 14 * sc, ry, sc, ">", col_sel);
            }
            H2_M_DrawText(px + 26 * sc, ry, sc, h2_m_save_comments[i], c);
        }
        break;
    }

    case H2_M_MULTIPLAYER: {
        H2_M_DrawBanner(cx, py + 12 * sc, sc, h2_pic_title4, "MULTIPLAYER");
        H2_M_DrawText(item_x, base_y + 0 * step_y, sc,
                      va("PLAYER CLASS: %s", H2_ClassName(h2_m_selected_class)),
                      (h2_m_cursor == 0) ? col_sel : col_norm);
        H2_M_DrawText(item_x, base_y + 1 * step_y, sc,
                      Com_GameIsHexenWorld() ? "HOST HEXENWORLD (PORT 26950)" : "HOST LAN GAME (PORT 26900)",
                      (h2_m_cursor == 1) ? col_sel : col_norm);
        H2_M_DrawText(item_x, base_y + 2 * step_y, sc, "BACK",
                      (h2_m_cursor == 2) ? col_sel : col_norm);
        H2_M_DrawText(item_x - 14 * sc, base_y + h2_m_cursor * step_y, sc, ">", col_sel);
        break;
    }

    case H2_M_OPTIONS: {
        cvar_t *fov  = Cvar_FindVar("fov");
        cvar_t *vol  = Cvar_FindVar("s_volume");
        cvar_t *mvol = Cvar_FindVar("ogg_volume");
        cvar_t *bgmt = Cvar_FindVar("bgmtype");
        cvar_t *afoc = Cvar_FindVar("s_auto_focus");
        cvar_t *fs   = Cvar_FindVar("vid_fullscreen");
        int af = afoc ? Q_clip(afoc->integer, 0, 2) : 2;
        const char *aflbl = (af == 0) ? "OFF" : (af == 1) ? "MINIMIZED" : "ON";
        H2_M_DrawBanner(cx, py + 12 * sc, sc, h2_pic_title3, "OPTIONS");
        H2_M_DrawText(item_x, base_y + 0 * step_y, sc,
                      va("FIELD OF VIEW: %d", fov ? fov->integer : 90),
                      (h2_m_cursor == 0) ? col_sel : col_norm);
        H2_M_DrawText(item_x, base_y + 1 * step_y, sc,
                      va("SOUND VOLUME:  %d%%", vol ? (int)Q_rint(vol->value * 100.0f) : 70),
                      (h2_m_cursor == 1) ? col_sel : col_norm);
        H2_M_DrawText(item_x, base_y + 2 * step_y, sc,
                      va("MUSIC VOLUME:  %d%%", mvol ? (int)Q_rint(mvol->value * 100.0f) : 100),
                      (h2_m_cursor == 2) ? col_sel : col_norm);
        H2_M_DrawText(item_x, base_y + 3 * step_y, sc,
                      va("MUSIC MODE:    %s", (bgmt && bgmt->string[0]) ? bgmt->string : "cd"),
                      (h2_m_cursor == 3) ? col_sel : col_norm);
        H2_M_DrawText(item_x, base_y + 4 * step_y, sc,
                      va("MUTE UNFOCUSED: %s", aflbl),
                      (h2_m_cursor == 4) ? col_sel : col_norm);
        H2_M_DrawText(item_x, base_y + 5 * step_y, sc,
                      va("RENDERER:      %s", R_IsVulkan() ? "VULKAN" : "OPENGL"),
                      (h2_m_cursor == 5) ? col_sel : col_norm);
        H2_M_DrawText(item_x, base_y + 6 * step_y, sc,
                      va("FULLSCREEN:    %s", (fs && fs->integer) ? "ON" : "OFF"),
                      (h2_m_cursor == 6) ? col_sel : col_norm);
        H2_M_DrawText(item_x, base_y + 7 * step_y, sc, "GO TO CONSOLE",
                      (h2_m_cursor == 7) ? col_sel : col_norm);
        H2_M_DrawText(item_x - 14 * sc, base_y + h2_m_cursor * step_y, sc, ">", col_sel);
        break;
    }

    case H2_M_QUIT:
        H2_M_DrawBanner(cx, py + 16 * sc, sc, h2_pic_title0,
                        Com_GameIsHexenWorld() ? "QUIT HEXENWORLD" : "QUIT HEXEN II");
        H2_M_DrawCenteredText(cx, base_y + 24 * sc, sc, "Are you sure you want to quit?", col_sel);
        H2_M_DrawCenteredText(cx, base_y + 48 * sc, sc, "Press Y to quit, N or ESC to stay", col_norm);
        break;

    default:
        break;
    }
}

void H2_Menu_CharEvent(int ch)
{
    (void)ch;
}

void H2_Menu_KeyEvent(int key, bool down)
{
    if (!down || h2_m_page == H2_M_NONE) return;

    switch (h2_m_page) {
    case H2_M_MAIN:
        if (key == K_ESCAPE) {
            if (Q1_CL_IsActive()) H2_Menu_Close();
        } else if (key == K_UPARROW) {
            S_StartLocalSound("raven/menu1.wav");
            h2_m_cursor = (h2_m_cursor + 3) % 4;
        } else if (key == K_DOWNARROW) {
            S_StartLocalSound("raven/menu1.wav");
            h2_m_cursor = (h2_m_cursor + 1) % 4;
        } else if (key == K_ENTER || key == K_KP_ENTER) {
            S_StartLocalSound("raven/menu2.wav");
            if (h2_m_cursor == 0) { h2_m_page = H2_M_SINGLEPLAYER; h2_m_cursor = 0; }
            else if (h2_m_cursor == 1) { h2_m_page = H2_M_MULTIPLAYER; h2_m_cursor = 0; }
            else if (h2_m_cursor == 2) { h2_m_page = H2_M_OPTIONS; h2_m_cursor = 0; }
            else if (h2_m_cursor == 3) { h2_m_page = H2_M_QUIT; h2_m_cursor = 0; }
        }
        break;

    case H2_M_SINGLEPLAYER:
        if (key == K_ESCAPE) {
            h2_m_page = H2_M_MAIN;
            h2_m_cursor = 0;
        } else if (key == K_UPARROW) {
            S_StartLocalSound("raven/menu1.wav");
            h2_m_cursor = (h2_m_cursor + 3) % 4;
        } else if (key == K_DOWNARROW) {
            S_StartLocalSound("raven/menu1.wav");
            h2_m_cursor = (h2_m_cursor + 1) % 4;
        } else if (key == K_ENTER || key == K_KP_ENTER) {
            S_StartLocalSound("raven/menu2.wav");
            if (h2_m_cursor == 0) {
                h2_m_page = H2_M_CLASS;
                h2_m_cursor = Q_clip(h2_m_selected_class - 1, 0, H2_Menu_ClassCount() - 1);
            } else if (h2_m_cursor == 1) {
                H2_Menu_ScanSaves();
                h2_m_page = H2_M_LOAD;
                h2_m_cursor = 0;
            } else if (h2_m_cursor == 2) {
                H2_Menu_ScanSaves();
                h2_m_page = H2_M_SAVE;
                h2_m_cursor = 0;
            } else {
                h2_m_page = H2_M_MAIN;
                h2_m_cursor = 0;
            }
        }
        break;

    case H2_M_CLASS: {
        int count = H2_Menu_ClassCount();
        if (key == K_ESCAPE) {
            h2_m_page = H2_M_SINGLEPLAYER;
            h2_m_cursor = 0;
        } else if (key == K_UPARROW) {
            S_StartLocalSound("raven/menu1.wav");
            h2_m_cursor = (h2_m_cursor + count - 1) % count;
        } else if (key == K_DOWNARROW) {
            S_StartLocalSound("raven/menu1.wav");
            h2_m_cursor = (h2_m_cursor + 1) % count;
        } else if (key == K_ENTER || key == K_KP_ENTER) {
            S_StartLocalSound("raven/menu2.wav");
            h2_m_selected_class = h2_m_cursor + 1;
            Cvar_Set("cl_playerclass", va("%d", h2_m_selected_class));
            h2_m_page = H2_M_DIFFICULTY;
            h2_m_cursor = Q_clip(h2_m_selected_skill, 0, 3);
        }
        break;
    }

    case H2_M_DIFFICULTY:
        if (key == K_ESCAPE) {
            h2_m_page = H2_M_CLASS;
            h2_m_cursor = Q_clip(h2_m_selected_class - 1, 0, H2_Menu_ClassCount() - 1);
        } else if (key == K_UPARROW) {
            S_StartLocalSound("raven/menu1.wav");
            h2_m_cursor = (h2_m_cursor + 3) % 4;
        } else if (key == K_DOWNARROW) {
            S_StartLocalSound("raven/menu1.wav");
            h2_m_cursor = (h2_m_cursor + 1) % 4;
        } else if (key == K_ENTER || key == K_KP_ENTER) {
            S_StartLocalSound("raven/menu2.wav");
            h2_m_selected_skill = h2_m_cursor;
            H2_Menu_Close();
            Cbuf_AddText(&cmd_buffer, va("disconnect\nmaxplayers 1\nskill %d\ncl_playerclass %d\nmap %s\n",
                                         h2_m_selected_skill, h2_m_selected_class, H2_Menu_StartMap()));
        }
        break;

    case H2_M_LOAD:
    case H2_M_SAVE:
        if (key == K_ESCAPE) {
            h2_m_cursor = (h2_m_page == H2_M_SAVE) ? 2 : 1;
            h2_m_page = H2_M_SINGLEPLAYER;
        } else if (key == K_UPARROW) {
            S_StartLocalSound("raven/menu1.wav");
            h2_m_cursor = (h2_m_cursor + H2_MAX_SAVES - 1) % H2_MAX_SAVES;
        } else if (key == K_DOWNARROW) {
            S_StartLocalSound("raven/menu1.wav");
            h2_m_cursor = (h2_m_cursor + 1) % H2_MAX_SAVES;
        } else if (key == K_ENTER || key == K_KP_ENTER) {
            if (h2_m_page == H2_M_SAVE) {
                H2_Menu_Close();
                Cbuf_AddText(&cmd_buffer, va("save s%d\n", h2_m_cursor));
            } else if (h2_m_save_loadable[h2_m_cursor]) {
                H2_Menu_Close();
                Cbuf_AddText(&cmd_buffer, va("load s%d\n", h2_m_cursor));
            }
        }
        break;

    case H2_M_MULTIPLAYER:
        if (key == K_ESCAPE) {
            h2_m_page = H2_M_MAIN;
            h2_m_cursor = 1;
        } else if (key == K_UPARROW) {
            S_StartLocalSound("raven/menu1.wav");
            h2_m_cursor = (h2_m_cursor + 2) % 3;
        } else if (key == K_DOWNARROW) {
            S_StartLocalSound("raven/menu1.wav");
            h2_m_cursor = (h2_m_cursor + 1) % 3;
        } else if ((key == K_LEFTARROW || key == K_RIGHTARROW) && h2_m_cursor == 0) {
            int count = H2_Menu_ClassCount();
            int dir = (key == K_RIGHTARROW) ? 1 : -1;
            h2_m_selected_class = ((h2_m_selected_class - 1 + count + dir) % count) + 1;
            Cvar_Set("cl_playerclass", va("%d", h2_m_selected_class));
            S_StartLocalSound("raven/menu3.wav");
        } else if (key == K_ENTER || key == K_KP_ENTER) {
            if (h2_m_cursor == 1) {
                H2_Menu_Close();
                if (Com_GameIsHexenWorld()) {
                    Cbuf_AddText(&cmd_buffer, va("disconnect\ndeathmatch 1\nmaxclients 16\ncl_playerclass %d\nmap %s\n",
                                                 h2_m_selected_class, H2_Menu_StartMap()));
                } else {
                    Cbuf_AddText(&cmd_buffer, va("disconnect\ndeathmatch 1\nmaxplayers 8\nlisten 1\ncl_playerclass %d\nmap %s\n",
                                                 h2_m_selected_class, H2_Menu_StartMap()));
                }
            } else if (h2_m_cursor == 2) {
                h2_m_page = H2_M_MAIN;
                h2_m_cursor = 1;
            }
        }
        break;

    case H2_M_OPTIONS:
        if (key == K_ESCAPE) {
            h2_m_page = H2_M_MAIN;
            h2_m_cursor = 2;
        } else if (key == K_UPARROW) {
            S_StartLocalSound("raven/menu1.wav");
            h2_m_cursor = (h2_m_cursor + 7) % 8;
        } else if (key == K_DOWNARROW) {
            S_StartLocalSound("raven/menu1.wav");
            h2_m_cursor = (h2_m_cursor + 1) % 8;
        } else if (key == K_LEFTARROW || key == K_RIGHTARROW || key == K_ENTER || key == K_KP_ENTER) {
            int dir = (key == K_LEFTARROW) ? -1 : 1;
            S_StartLocalSound("raven/menu3.wav");
            if (h2_m_cursor == 0) {
                cvar_t *v = Cvar_FindVar("fov");
                if (v) Cvar_SetValue(v, Q_clipf(v->value + dir * 5.0f, 60.0f, 130.0f), FROM_MENU);
            } else if (h2_m_cursor == 1) {
                cvar_t *v = Cvar_FindVar("s_volume");
                if (v) Cvar_SetValue(v, Q_clipf(floorf((v->value + dir * 0.1f) * 10.0f + 0.5f) * 0.1f, 0.0f, 1.0f), FROM_MENU);
            } else if (h2_m_cursor == 2) {
                cvar_t *v = Cvar_FindVar("ogg_volume");
                if (v) Cvar_SetValue(v, Q_clipf(floorf((v->value + dir * 0.1f) * 10.0f + 0.5f) * 0.1f, 0.0f, 1.0f), FROM_MENU);
            } else if (h2_m_cursor == 3) {
                cvar_t *v = Cvar_FindVar("bgmtype");
                if (v) {
                    static const char *const modes[3] = { "cd", "midi", "none" };
                    int cur = !Q_stricmp(v->string, "midi") ? 1 : (!Q_stricmp(v->string, "none") ? 2 : 0);
                    Cvar_SetByVar(v, modes[(cur + 3 + dir) % 3], FROM_MENU);
                }
            } else if (h2_m_cursor == 4) {
                cvar_t *v = Cvar_FindVar("s_auto_focus");
                if (v) {
                    int cur = Q_clip(v->integer, 0, 2);
                    Cvar_SetInteger(v, (cur + 3 + dir) % 3, FROM_MENU);
                }
            } else if (h2_m_cursor == 5) {
                const char *next = R_IsVulkan() ? "opengl" : "vulkan";
                Cbuf_AddText(&cmd_buffer, va("set r_renderer %s\nvid_restart force\n", next));
            } else if (h2_m_cursor == 6) {
                Cbuf_AddText(&cmd_buffer, "toggle vid_fullscreen\n");
            } else if (h2_m_cursor == 7) {
                H2_Menu_Close();
                Con_ToggleConsole_f();
            }
        }
        break;

    case H2_M_QUIT:
        if (key == 'y' || key == 'Y' || key == K_ENTER || key == K_KP_ENTER) {
            Cbuf_AddText(&cmd_buffer, "quit\n");
        } else if (key == 'n' || key == 'N' || key == K_ESCAPE) {
            h2_m_page = H2_M_MAIN;
            h2_m_cursor = 3;
        }
        break;

    default:
        if (key == K_ESCAPE) H2_Menu_Close();
        break;
    }
}
