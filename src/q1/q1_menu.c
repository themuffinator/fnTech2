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
#include "q1/q1_server.h"
#include "q1/q1_slist.h"
#include "client/client.h"
#include "client/keys.h"
#include "client/sound/sound.h"
#include "common/cmd.h"
#include "common/common.h"
#include "common/cvar.h"
#include "common/files.h"
#include "common/game_profile.h"
#include "system/system.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <dirent.h>
#include <sys/stat.h>
#endif

typedef enum {
    Q1_M_NONE = -1,
    Q1_M_MAIN = 0,
    Q1_M_SINGLEPLAYER = 1,
    Q1_M_LOAD = 2,
    Q1_M_SAVE = 3,
    Q1_M_MULTIPLAYER = 4,
    Q1_M_SETUP = 5,
    Q1_M_OPTIONS = 6,
    Q1_M_KEYS = 7,
    Q1_M_VIDEO = 8,
    Q1_M_HELP = 9,
    Q1_M_QUIT = 10,
    Q1_M_JOIN = 11,
    Q1_M_NEWGAME_MP = 12,
    Q1_M_MODS = 13,
    Q1_M_MAPS = 14
} q1_menu_state_t;

#define Q1_MAX_SAVEGAMES    12
#define Q1_MAX_BROWSER_MODS 64
#define Q1_MAX_BROWSER_MAPS 256
#define Q1_BROWSER_ROWS     12

typedef struct {
    char dir[64];
    char label[64];
} q1_mod_entry_t;

typedef struct {
    char name[64];
    char title[64];
} q1_map_entry_t;

static q1_menu_state_t m_state = Q1_M_NONE;
static int             m_main_cursor;
static int             m_sp_cursor;
static int             m_load_cursor;
static int             m_mp_cursor;
static int             m_setup_cursor;
static int             m_opt_cursor;
static int             m_keys_cursor;
static int             m_help_page;
static int             m_join_cursor;
static int             m_newmp_cursor;
static int             m_mods_cursor;
static int             m_mods_scroll;
static int             m_maps_cursor;
static int             m_maps_scroll;
static int             m_maps_skill = 1;

static q1_mod_entry_t  m_browser_mods[Q1_MAX_BROWSER_MODS];
static int             m_browser_mod_count;
static q1_map_entry_t  m_browser_maps[Q1_MAX_BROWSER_MAPS];
static int             m_browser_map_count;

static char            m_save_comments[Q1_MAX_SAVEGAMES][40];
static bool            m_save_loadable[Q1_MAX_SAVEGAMES];

static char            m_join_host[64] = "127.0.0.1:26000";
static char            m_setup_name[32] = "player";
static int             m_setup_top = 0;
static int             m_setup_bottom = 0;
static int             m_mp_maxplayers = 4;
static int             m_mp_map_idx = 0;
static bool            m_bind_grab = false;

static const char *const m_mp_maps[] = {
    "dm1", "dm2", "dm3", "dm4", "dm5", "dm6", "e1m1", "start"
};

static const struct { const char *cmd; const char *label; } m_bind_names[] = {
    { "+attack",      "attack" },
    { "impulse 10",   "change weapon" },
    { "+jump",        "jump / swim up" },
    { "+forward",     "walk forward" },
    { "+back",        "backpedal" },
    { "+moveleft",    "step left" },
    { "+moveright",   "step right" },
    { "+left",        "turn left" },
    { "+right",       "turn right" },
    { "+speed",       "run" },
    { "+movedown",    "swim down" },
    { "+showscores",  "scoreboard" }
};

// Retail gfx/*.lmp graphics
static qhandle_t pic_qplaque;
static qhandle_t pic_ttl_main;
static qhandle_t pic_ttl_sgl;
static qhandle_t pic_ttl_cstm;
static qhandle_t pic_mainmenu;
static qhandle_t pic_sp_menu;
static qhandle_t pic_mp_menu;
static qhandle_t pic_p_load;
static qhandle_t pic_p_save;
static qhandle_t pic_p_multi;
static qhandle_t pic_p_option;
static qhandle_t pic_bigbox;
static qhandle_t pic_menudot[6];
static qhandle_t pic_help[6];

static inline int Q1_Menu_Px(float v, float scale)
{
    return (int)floorf(v * scale + 0.5f);
}

static float Q1_Menu_Scale(void)
{
    float max_fit = min((float)r_config.width / 320.0f,
                        (float)r_config.height / 200.0f);
    if (max_fit < 0.5f) {
        max_fit = 0.5f;
    }

    cvar_t *ms = Cvar_FindVar("scr_menuscale");
    if (ms && ms->value > 0.0f) {
        return Q_clipf(ms->value, 0.5f, min(6.0f, max(max_fit, 0.5f)));
    }
    int sx = r_config.width / 320;
    int sy = r_config.height / 240;
    int s = (sx < sy) ? sx : sy;
    if (s < 1) s = 1;
    return (float)s;
}

static void Q1_Menu_Pic(int bx, int by, int x, int y, float sc, qhandle_t pic)
{
    if (!pic) return;
    int w = 0, h = 0;
    R_GetPicSize(&w, &h, pic);
    if (w <= 0 || h <= 0) return;
    int x0 = bx + Q1_Menu_Px((float)x, sc);
    int y0 = by + Q1_Menu_Px((float)y, sc);
    int x1 = bx + Q1_Menu_Px((float)(x + w), sc);
    int y1 = by + Q1_Menu_Px((float)(y + h), sc);
    R_DrawStretchPic(x0, y0, max(1, x1 - x0), max(1, y1 - y0), COLOR_WHITE, pic);
}

static void Q1_Menu_Print(int bx, int by, int x, int y, float sc, const char *s, bool white)
{
    qhandle_t font = Q1_GetConcharsFont();
    if (!font || !s) return;
    int y0 = by + Q1_Menu_Px((float)y, sc);
    int y1 = by + Q1_Menu_Px((float)(y + 8), sc);
    int ch_h = max(1, y1 - y0);
    int col = 0;
    while (*s) {
        unsigned char c = (unsigned char)*s++;
        if (!white) c |= 128; /* Gold / bronze Q1 menu text */
        int x0 = bx + Q1_Menu_Px((float)(x + col * 8), sc);
        int x1 = bx + Q1_Menu_Px((float)(x + (col + 1) * 8), sc);
        R_DrawStretchChar(x0, y0, max(1, x1 - x0), ch_h, 0, c, COLOR_WHITE, font);
        col++;
    }
}

static void Q1_Menu_DrawSlider(int bx, int by, int x, int y, float sc, float range)
{
    range = Q_clipf(range, 0.0f, 1.0f);
    qhandle_t font = Q1_GetConcharsFont();
    if (!font) return;
    int y0 = by + Q1_Menu_Px((float)y, sc);
    int y1 = by + Q1_Menu_Px((float)(y + 8), sc);
    int ch_h = max(1, y1 - y0);
    int l0 = bx + Q1_Menu_Px((float)(x - 8), sc);
    int l1 = bx + Q1_Menu_Px((float)x, sc);
    R_DrawStretchChar(l0, y0, max(1, l1 - l0), ch_h, 0, 128, COLOR_WHITE, font);
    for (int i = 0; i < 10; i++) {
        int c0 = bx + Q1_Menu_Px((float)(x + i * 8), sc);
        int c1 = bx + Q1_Menu_Px((float)(x + (i + 1) * 8), sc);
        R_DrawStretchChar(c0, y0, max(1, c1 - c0), ch_h, 0, 129, COLOR_WHITE, font);
    }
    int r0 = bx + Q1_Menu_Px((float)(x + 80), sc);
    int r1 = bx + Q1_Menu_Px((float)(x + 88), sc);
    R_DrawStretchChar(r0, y0, max(1, r1 - r0), ch_h, 0, 130, COLOR_WHITE, font);
    int k0 = bx + Q1_Menu_Px((float)x + 72.0f * range, sc);
    int k1 = bx + Q1_Menu_Px((float)x + 72.0f * range + 8.0f, sc);
    R_DrawStretchChar(k0, y0, max(1, k1 - k0), ch_h, 0, 131, COLOR_WHITE, font);
}

static void Q1_Menu_DrawCursor(int bx, int by, int x, int y, float sc)
{
    qhandle_t font = Q1_GetConcharsFont();
    if (!font) return;
    int ch = 12 + ((Sys_Milliseconds() / 250) & 1);
    int x0 = bx + Q1_Menu_Px((float)x, sc);
    int y0 = by + Q1_Menu_Px((float)y, sc);
    int x1 = bx + Q1_Menu_Px((float)(x + 8), sc);
    int y1 = by + Q1_Menu_Px((float)(y + 8), sc);
    R_DrawStretchChar(x0, y0, max(1, x1 - x0), max(1, y1 - y0), 0, ch, COLOR_WHITE, font);
}

static const char *Q1_Menu_ModFriendlyName(const char *dir)
{
    if (!Q_stricmp(dir, "id1"))      return "Quake (id1)";
    if (!Q_stricmp(dir, "hipnotic")) return "Scourge of Armagon";
    if (!Q_stricmp(dir, "rogue"))    return "Dissolution of Eternity";
    if (!Q_stricmp(dir, "ad"))       return "Arcane Dimensions";
    if (!Q_stricmp(dir, "alkaline")) return "Alkaline";
    if (!Q_stricmp(dir, "copper"))   return "Copper";
    if (!Q_stricmp(dir, "dwell"))    return "Dwell";
    if (!Q_stricmp(dir, "quoth"))    return "Quoth";
    if (!Q_stricmp(dir, "honey"))    return "Honey";
    if (!Q_stricmp(dir, "dopa"))     return "Dimension of the Past";
    if (!Q_stricmp(dir, "mg1"))      return "Dimension of the Machine";
    if (!Q_stricmp(dir, "mg3"))      return "DotM Extras (mg3)";
    if (!Q_stricmp(dir, "slayers"))  return "Slayers Testaments";
    return dir;
}

static bool Q1_Menu_DirHasModContent(const char *fullpath)
{
#ifdef _WIN32
    char pattern[MAX_OSPATH];
    Q_snprintf(pattern, sizeof(pattern), "%s\\*", fullpath);
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA(pattern, &fd);
    if (h == INVALID_HANDLE_VALUE) return false;
    bool found = false;
    do {
        const char *n = fd.cFileName;
        if (n[0] == '.') continue;
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            if (!Q_stricmp(n, "maps")) { found = true; break; }
            continue;
        }
        size_t l = strlen(n);
        if (!Q_stricmp(n, "progs.dat") ||
            (l > 4 && (!Q_stricmp(n + l - 4, ".pak") || !Q_stricmp(n + l - 4, ".pk3") ||
                       !Q_stricmp(n + l - 4, ".zip")))) {
            found = true;
            break;
        }
    } while (FindNextFileA(h, &fd));
    FindClose(h);
    return found;
#else
    DIR *d = opendir(fullpath);
    if (!d) return false;
    bool found = false;
    struct dirent *de;
    while ((de = readdir(d)) != NULL) {
        const char *n = de->d_name;
        if (n[0] == '.') continue;
        size_t l = strlen(n);
        if (!Q_stricmp(n, "maps") || !Q_stricmp(n, "progs.dat") ||
            (l > 4 && (!Q_stricmp(n + l - 4, ".pak") || !Q_stricmp(n + l - 4, ".pk3") ||
                       !Q_stricmp(n + l - 4, ".zip")))) {
            found = true;
            break;
        }
    }
    closedir(d);
    return found;
#endif
}

static bool Q1_Menu_HasModEntry(const char *dir_name)
{
    for (int i = 0; i < m_browser_mod_count; i++) {
        if (!Q_stricmp(m_browser_mods[i].dir, dir_name)) {
            return true;
        }
    }
    return false;
}

static void Q1_Menu_ScanModsDir(const char *root)
{
    if (!root || !root[0]) return;

#ifdef _WIN32
    char pattern[MAX_OSPATH];
    Q_snprintf(pattern, sizeof(pattern), "%s\\*", root);
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA(pattern, &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) continue;
            const char *n = fd.cFileName;
            if (n[0] == '.' || !Q_stricmp(n, "id1") || !Q_stricmp(n, "docs") ||
                !Q_stricmp(n, "logs") || !Q_stricmp(n, "screenshots") || !Q_stricmp(n, "save")) {
                continue;
            }
            if (Q1_Menu_HasModEntry(n)) continue;
            if (m_browser_mod_count >= Q1_MAX_BROWSER_MODS) break;
            char sub[MAX_OSPATH];
            Q_snprintf(sub, sizeof(sub), "%s\\%s", root, n);
            if (!Q1_Menu_DirHasModContent(sub)) continue;
            q1_mod_entry_t *e = &m_browser_mods[m_browser_mod_count++];
            Q_strlcpy(e->dir, n, sizeof(e->dir));
            Q_strlcpy(e->label, Q1_Menu_ModFriendlyName(n), sizeof(e->label));
        } while (FindNextFileA(h, &fd));
        FindClose(h);
    }
#else
    DIR *d = opendir(root);
    if (d) {
        struct dirent *de;
        while ((de = readdir(d)) != NULL && m_browser_mod_count < Q1_MAX_BROWSER_MODS) {
            const char *n = de->d_name;
            if (n[0] == '.' || !Q_stricmp(n, "id1") || !Q_stricmp(n, "docs") ||
                !Q_stricmp(n, "logs") || !Q_stricmp(n, "screenshots") || !Q_stricmp(n, "save")) {
                continue;
            }
            if (Q1_Menu_HasModEntry(n)) continue;
            char sub[MAX_OSPATH];
            Q_snprintf(sub, sizeof(sub), "%s/%s", root, n);
            struct stat st;
            if (stat(sub, &st) != 0 || !S_ISDIR(st.st_mode)) continue;
            if (!Q1_Menu_DirHasModContent(sub)) continue;
            q1_mod_entry_t *e = &m_browser_mods[m_browser_mod_count++];
            Q_strlcpy(e->dir, n, sizeof(e->dir));
            Q_strlcpy(e->label, Q1_Menu_ModFriendlyName(n), sizeof(e->label));
        }
        closedir(d);
    }
#endif
}

static void Q1_Menu_ScanMods(void)
{
    m_browser_mod_count = 0;
    m_mods_cursor = 0;
    m_mods_scroll = 0;

    /* Base id1 is always entry 0 */
    Q_strlcpy(m_browser_mods[0].dir, "id1", sizeof(m_browser_mods[0].dir));
    Q_strlcpy(m_browser_mods[0].label, "Quake (id1)", sizeof(m_browser_mods[0].label));
    m_browser_mod_count = 1;

    cvar_t *bd = Cvar_FindVar("basedir");
    const char *base = (bd && bd->string[0]) ? bd->string : ".";
    Q1_Menu_ScanModsDir(base);

    cvar_t *hd = Cvar_FindVar("homedir");
    if (hd && hd->string[0] && Q_stricmp(hd->string, base) != 0) {
        Q1_Menu_ScanModsDir(hd->string);
    }
}

static void Q1_Menu_ScanMaps(void)
{
    m_browser_map_count = 0;
    m_maps_cursor = 0;
    m_maps_scroll = 0;

    cvar_t *sk = Cvar_FindVar("skill");
    m_maps_skill = sk ? Q_clip(sk->integer, 0, 3) : 1;

    int count = 0;
    void **list = FS_ListFiles("maps", ".bsp", FS_SEARCH_STRIPEXT | FS_SEARCH_RECURSIVE, &count);
    if (!list || count <= 0) {
        if (list) FS_FreeList(list);
        return;
    }
    for (int i = 0; i < count && m_browser_map_count < Q1_MAX_BROWSER_MAPS; i++) {
        const char *name = (const char *)list[i];
        if (!name || !name[0] || name[0] == '.' || !Q_strncasecmp(COM_SkipPath(name), "b_", 2)) continue;
        q1_map_entry_t *me = &m_browser_maps[m_browser_map_count++];
        Q_strlcpy(me->name, name, sizeof(me->name));
        if (!Q1_BSP_ReadTitleFromVFS(name, me->title, sizeof(me->title))) {
            me->title[0] = '\0';
        }
    }
    FS_FreeList(list);
}

static void Q1_Menu_ScanSaves(void)
{
    for (int i = 0; i < Q1_MAX_SAVEGAMES; i++) {
        char slot[16];
        Q_snprintf(slot, sizeof(slot), "s%d", i);
        if (Q1_SV_ReadSaveComment(slot, m_save_comments[i])) {
            m_save_loadable[i] = true;
        } else {
            Q_strlcpy(m_save_comments[i], "--- UNUSED SLOT ---", sizeof(m_save_comments[i]));
            m_save_loadable[i] = false;
        }
    }
}

void Q1_Menu_Init(void)
{
    if (Com_GameIsHexen2()) {
        H2_Menu_Init();
        return;
    }
    m_state = Q1_M_NONE;
}

void Q1_Menu_RegisterMedia(void)
{
    if (Com_GameIsHexen2()) {
        H2_Menu_RegisterMedia();
        return;
    }
    pic_qplaque  = Q1_RegisterLmpPic("gfx/qplaque.lmp", true);
    pic_ttl_main = Q1_RegisterLmpPic("gfx/ttl_main.lmp", true);
    pic_ttl_sgl  = Q1_RegisterLmpPic("gfx/ttl_sgl.lmp", true);
    pic_ttl_cstm = Q1_RegisterLmpPic("gfx/ttl_cstm.lmp", true);
    pic_mainmenu = Q1_RegisterLmpPic("gfx/mainmenu.lmp", true);
    pic_sp_menu  = Q1_RegisterLmpPic("gfx/sp_menu.lmp", true);
    pic_mp_menu  = Q1_RegisterLmpPic("gfx/mp_menu.lmp", true);
    pic_p_load   = Q1_RegisterLmpPic("gfx/p_load.lmp", true);
    pic_p_save   = Q1_RegisterLmpPic("gfx/p_save.lmp", true);
    pic_p_multi  = Q1_RegisterLmpPic("gfx/p_multi.lmp", true);
    pic_p_option = Q1_RegisterLmpPic("gfx/p_option.lmp", true);
    pic_bigbox   = Q1_RegisterLmpPic("gfx/bigbox.lmp", true);

    char path[64];
    for (int i = 0; i < 6; i++) {
        Q_snprintf(path, sizeof(path), "gfx/menudot%d.lmp", i + 1);
        pic_menudot[i] = Q1_RegisterLmpPic(path, true);
        Q_snprintf(path, sizeof(path), "gfx/help%d.lmp", i);
        pic_help[i] = Q1_RegisterLmpPic(path, true);
    }
}

void Q1_Menu_Open(int menu_id)
{
    if (Com_GameIsHexen2()) {
        H2_Menu_Open(menu_id);
        return;
    }
    m_bind_grab = false;
    m_state = (q1_menu_state_t)menu_id;

    if (m_state == Q1_M_LOAD || m_state == Q1_M_SAVE) {
        Q1_Menu_ScanSaves();
    } else if (m_state == Q1_M_MODS) {
        Q1_Menu_ScanMods();
    } else if (m_state == Q1_M_MAPS) {
        Q1_Menu_ScanMaps();
    } else if (m_state == Q1_M_JOIN) {
        m_join_cursor = 0;
        Q1_SList_SetConsolePrint(false);
        Q1_SList_Refresh(true, false);
    } else if (m_state == Q1_M_SETUP) {
        cvar_t *nm = Cvar_FindVar("_cl_name");
        cvar_t *co = Cvar_FindVar("_cl_color");
        Q_strlcpy(m_setup_name, (nm && nm->string[0]) ? nm->string : "player", sizeof(m_setup_name));
        int c = co ? co->integer : 0;
        m_setup_top = (c >> 4) & 15;
        m_setup_bottom = c & 15;
    }

    Key_SetDest((Key_GetDest() & ~KEY_CONSOLE) | KEY_MENU);
    Con_Close(true);
    S_StartLocalSound("misc/menu2.wav");
}

void Q1_Menu_Close(void)
{
    if (Com_GameIsHexen2()) {
        H2_Menu_Close();
        return;
    }
    m_state = Q1_M_NONE;
    m_bind_grab = false;
    Key_SetDest(Key_GetDest() & ~KEY_MENU);
}

bool Q1_Menu_IsOpen(void)
{
    if (Com_GameIsHexen2()) {
        return H2_Menu_IsOpen() && (Key_GetDest() & KEY_MENU) != 0;
    }
    return m_state != Q1_M_NONE && (Key_GetDest() & KEY_MENU) != 0;
}

bool Q1_Menu_IsTransparent(void)
{
    return true;
}

void Q1_Menu_Draw(void)
{
    if (Com_GameIsHexen2()) {
        H2_Menu_Draw();
        return;
    }
    if (!Q1_Menu_IsOpen()) return;

    float sc = Q1_Menu_Scale();
    int bx = (r_config.width - Q1_Menu_Px(320.0f, sc)) / 2;
    int by = (r_config.height - Q1_Menu_Px(200.0f, sc)) / 2;

    if (Q1_CL_IsActive()) {
        /* Subtle dark veil over active 3D scene */
        R_DrawFill32(0, 0, r_config.width, r_config.height, COLOR_RGBA(0, 0, 0, 128));
    } else {
        qhandle_t back = Q1_GetConbackPic();
        if (back) {
            R_DrawKeepAspectPic(0, 0, r_config.width, r_config.height, COLOR_WHITE, back);
        } else {
            R_DrawFill32(0, 0, r_config.width, r_config.height, COLOR_BLACK);
        }
        R_DrawFill32(0, 0, r_config.width, r_config.height, COLOR_RGBA(0, 0, 0, 110));
    }

    int dot_frame = (Sys_Milliseconds() / 100) % 6;

    switch (m_state) {
    case Q1_M_MAIN:
        Q1_Menu_Pic(bx, by, 16, 4, sc, pic_qplaque);
        Q1_Menu_Pic(bx, by, 54, 4, sc, pic_ttl_main);
        Q1_Menu_Pic(bx, by, 72, 32, sc, pic_mainmenu);
        Q1_Menu_Pic(bx, by, 54, 32 + m_main_cursor * 20, sc, pic_menudot[dot_frame]);
        break;

    case Q1_M_SINGLEPLAYER:
        Q1_Menu_Pic(bx, by, 16, 4, sc, pic_qplaque);
        Q1_Menu_Pic(bx, by, 54, 4, sc, pic_ttl_sgl);
        Q1_Menu_Pic(bx, by, 72, 32, sc, pic_sp_menu);
        Q1_Menu_Print(bx, by, 72, 100, sc, "MODS BROWSER", m_sp_cursor != 3);
        Q1_Menu_Print(bx, by, 72, 116, sc, "MAPS BROWSER", m_sp_cursor != 4);
        if (m_sp_cursor < 3) {
            Q1_Menu_Pic(bx, by, 54, 32 + m_sp_cursor * 20, sc, pic_menudot[dot_frame]);
        } else {
            Q1_Menu_DrawCursor(bx, by, 58, 100 + (m_sp_cursor - 3) * 16, sc);
        }
        break;

    case Q1_M_MODS: {
        Q1_Menu_Pic(bx, by, 16, 4, sc, pic_qplaque);
        Q1_Menu_Print(bx, by, 72, 10, sc, "QUAKE MODS BROWSER", false);
        const char *active = (fs_game && fs_game->string[0]) ? fs_game->string : "id1";
        Q1_Menu_Print(bx, by, 48, 24, sc, va("Active: %s", active), true);
        int end = min(m_browser_mod_count, m_mods_scroll + Q1_BROWSER_ROWS);
        for (int i = m_mods_scroll; i < end; i++) {
            int row = i - m_mods_scroll;
            bool is_cur = !Q_stricmp(m_browser_mods[i].dir, active);
            char line[64];
            Q_snprintf(line, sizeof(line), "%c %-24.24s", is_cur ? '*' : ' ', m_browser_mods[i].label);
            Q1_Menu_Print(bx, by, 44, 40 + row * 10, sc, line, i != m_mods_cursor);
        }
        if (m_browser_mod_count > 0) {
            Q1_Menu_DrawCursor(bx, by, 30, 40 + (m_mods_cursor - m_mods_scroll) * 10, sc);
        }
        Q1_Menu_Print(bx, by, 32, 174, sc, "Enter: Load Mod  Esc: Back", true);
        break;
    }

    case Q1_M_MAPS: {
        static const char *const sk_names[4] = { "Easy", "Normal", "Hard", "Nightmare" };
        Q1_Menu_Print(bx, by, 72, 8, sc, "QUAKE MAPS BROWSER", false);
        Q1_Menu_Print(bx, by, 32, 22, sc, va("Skill: %s  (%d maps)", sk_names[m_maps_skill], m_browser_map_count), true);
        int end = min(m_browser_map_count, m_maps_scroll + Q1_BROWSER_ROWS);
        for (int i = m_maps_scroll; i < end; i++) {
            int row = i - m_maps_scroll;
            char line[48];
            if (m_browser_maps[i].title[0]) {
                Q_snprintf(line, sizeof(line), "%-12.12s %.22s", m_browser_maps[i].name, m_browser_maps[i].title);
            } else {
                Q_snprintf(line, sizeof(line), "%s", m_browser_maps[i].name);
            }
            Q1_Menu_Print(bx, by, 24, 38 + row * 10, sc, line, i != m_maps_cursor);
        }
        if (m_browser_map_count > 0) {
            Q1_Menu_DrawCursor(bx, by, 10, 38 + (m_maps_cursor - m_maps_scroll) * 10, sc);
        } else {
            Q1_Menu_Print(bx, by, 48, 60, sc, "No maps found in VFS", false);
        }
        Q1_Menu_Print(bx, by, 24, 174, sc, "Enter: Play  L/R: Skill  Esc: Back", true);
        break;
    }

    case Q1_M_LOAD:
    case Q1_M_SAVE:
        Q1_Menu_Pic(bx, by, 54, 4, sc, (m_state == Q1_M_LOAD) ? pic_p_load : pic_p_save);
        for (int i = 0; i < Q1_MAX_SAVEGAMES; i++) {
            Q1_Menu_Print(bx, by, 24, 32 + i * 10, sc, m_save_comments[i], true);
        }
        Q1_Menu_DrawCursor(bx, by, 12, 32 + m_load_cursor * 10, sc);
        break;

    case Q1_M_MULTIPLAYER:
        Q1_Menu_Pic(bx, by, 16, 4, sc, pic_qplaque);
        Q1_Menu_Pic(bx, by, 54, 4, sc, pic_p_multi);
        Q1_Menu_Pic(bx, by, 72, 32, sc, pic_mp_menu);
        Q1_Menu_Pic(bx, by, 54, 32 + m_mp_cursor * 20, sc, pic_menudot[dot_frame]);
        break;

    case Q1_M_JOIN: {
        Q1_Menu_Pic(bx, by, 54, 4, sc, pic_p_multi);
        Q1_Menu_Print(bx, by, 24, 36, sc, "JOIN NETQUAKE SERVER (LAN / UDP)", false);
        Q1_Menu_Print(bx, by, 24, 52, sc, "Address:", true);
        Q1_Menu_Print(bx, by, 96, 52, sc, m_join_host, false);
        Q1_Menu_Print(bx, by, 24, 64, sc, "Connect to Address", true);
        Q1_Menu_Print(bx, by, 24, 76, sc,
                      Q1_SList_IsSearching() ? "Refresh LAN [Searching...]" : "Refresh LAN / [I] Master",
                      true);

        int scount = Q1_SList_Count();
        int visible = min(scount, 8);
        Q1_Menu_Print(bx, by, 24, 92, sc, "DISCOVERED SERVERS:", false);
        if (scount == 0) {
            Q1_Menu_Print(bx, by, 24, 104, sc,
                          Q1_SList_IsSearching() ? "  Scanning UDP 26000..." : "  (no servers found)",
                          true);
        } else {
            for (int i = 0; i < visible; i++) {
                const q1_slist_entry_t *e = Q1_SList_Get(i);
                if (!e) continue;
                char row[64];
                Q_snprintf(row, sizeof(row), "%-14.14s %-8.8s %2d/%-2d %3dms",
                           e->hostname, e->mapname, e->players, e->maxplayers, e->ping_ms);
                Q1_Menu_Print(bx, by, 24, 104 + i * 10, sc, row, (m_join_cursor == 3 + i) ? false : true);
            }
        }

        int cy = 52;
        if (m_join_cursor == 0)      cy = 52;
        else if (m_join_cursor == 1) cy = 64;
        else if (m_join_cursor == 2) cy = 76;
        else                         cy = 104 + (m_join_cursor - 3) * 10;
        Q1_Menu_DrawCursor(bx, by, 10, cy, sc);
        break;
    }

    case Q1_M_NEWGAME_MP: {
        Q1_Menu_Pic(bx, by, 54, 4, sc, pic_p_multi);
        Q1_Menu_Print(bx, by, 48, 44, sc, "START LISTEN SERVER (UDP 26000)", false);
        char line[64];
        Q_snprintf(line, sizeof(line), "Max Players : %d", m_mp_maxplayers);
        Q1_Menu_Print(bx, by, 64, 68, sc, line, true);
        Q_snprintf(line, sizeof(line), "Map         : %s", m_mp_maps[m_mp_map_idx]);
        Q1_Menu_Print(bx, by, 64, 82, sc, line, true);
        Q1_Menu_Print(bx, by, 64, 104, sc, "Begin Game", false);
        int cy = (m_newmp_cursor == 0) ? 68 : ((m_newmp_cursor == 1) ? 82 : 104);
        Q1_Menu_DrawCursor(bx, by, 50, cy, sc);
        break;
    }

    case Q1_M_SETUP: {
        Q1_Menu_Pic(bx, by, 16, 4, sc, pic_qplaque);
        Q1_Menu_Pic(bx, by, 54, 4, sc, pic_p_multi);
        Q1_Menu_Print(bx, by, 64, 40, sc, "Your Name:", true);
        Q1_Menu_Print(bx, by, 160, 40, sc, m_setup_name, false);

        const uint32_t *pal = Q1_Palette_RGBA_Opaque();
        char cbuf[32];
        Q_snprintf(cbuf, sizeof(cbuf), "Shirt Color: %d", m_setup_top);
        Q1_Menu_Print(bx, by, 64, 64, sc, cbuf, true);
        color_t ctop = { .u32 = pal[Q_clip(m_setup_top * 16 + 8, 0, 255)] };
        R_DrawFill32(bx + 208 * sc, by + 64 * sc, 24 * sc, 8 * sc, ctop);

        Q_snprintf(cbuf, sizeof(cbuf), "Pants Color: %d", m_setup_bottom);
        Q1_Menu_Print(bx, by, 64, 84, sc, cbuf, true);
        color_t cbot = { .u32 = pal[Q_clip(m_setup_bottom * 16 + 8, 0, 255)] };
        R_DrawFill32(bx + 208 * sc, by + 84 * sc, 24 * sc, 8 * sc, cbot);

        Q1_Menu_Print(bx, by, 64, 112, sc, "Accept Changes", false);
        static const int ytab[4] = { 40, 64, 84, 112 };
        Q1_Menu_DrawCursor(bx, by, 50, ytab[Q_clip(m_setup_cursor, 0, 3)], sc);
        break;
    }

    case Q1_M_OPTIONS: {
        Q1_Menu_Pic(bx, by, 16, 4, sc, pic_qplaque);
        Q1_Menu_Pic(bx, by, 54, 4, sc, pic_p_option);

        cvar_t *vs   = Cvar_FindVar("viewsize");
        cvar_t *fov  = Cvar_FindVar("fov");
        cvar_t *sens = Cvar_FindVar("sensitivity");
        cvar_t *run  = Cvar_FindVar("cl_run");
        cvar_t *vol  = Cvar_FindVar("s_volume");
        cvar_t *xh   = Cvar_FindVar("crosshair");
        cvar_t *fs   = Cvar_FindVar("vid_fullscreen");

        Q1_Menu_Print(bx, by, 64, 32, sc, "Customize Controls", true);
        Q1_Menu_Print(bx, by, 64, 42, sc, "Go to Console", true);
        Q1_Menu_Print(bx, by, 64, 52, sc, "Screen Size", true);
        Q1_Menu_DrawSlider(bx, by, 210, 52, sc, ((vs ? vs->value : 100.0f) - 30.0f) / 90.0f);

        Q1_Menu_Print(bx, by, 64, 62, sc, "Field of View", true);
        Q1_Menu_DrawSlider(bx, by, 210, 62, sc, ((fov ? fov->value : 90.0f) - 60.0f) / 70.0f);

        Q1_Menu_Print(bx, by, 64, 72, sc, "Mouse Speed", true);
        Q1_Menu_DrawSlider(bx, by, 210, 72, sc, ((sens ? sens->value : 3.0f) - 1.0f) / 10.0f);

        Q1_Menu_Print(bx, by, 64, 82, sc, "Always Run", true);
        Q1_Menu_Print(bx, by, 210, 82, sc, (run && run->integer) ? "on" : "off", false);

        Q1_Menu_Print(bx, by, 64, 92, sc, "Sound Volume", true);
        Q1_Menu_DrawSlider(bx, by, 210, 92, sc, vol ? vol->value : 0.7f);

        Q1_Menu_Print(bx, by, 64, 102, sc, "Crosshair", true);
        Q1_Menu_Print(bx, by, 210, 102, sc, (xh && xh->integer) ? "on" : "off", false);

        Q1_Menu_Print(bx, by, 64, 112, sc, "Renderer", true);
        Q1_Menu_Print(bx, by, 210, 112, sc, R_IsVulkan() ? "Vulkan" : "OpenGL", false);

        Q1_Menu_Print(bx, by, 64, 122, sc, "Fullscreen", true);
        Q1_Menu_Print(bx, by, 210, 122, sc, (fs && fs->integer) ? "on" : "off", false);

        Q1_Menu_DrawCursor(bx, by, 50, 32 + m_opt_cursor * 10, sc);
        break;
    }

    case Q1_M_KEYS: {
        Q1_Menu_Pic(bx, by, 54, 4, sc, pic_ttl_cstm);
        if (m_bind_grab) {
            Q1_Menu_Print(bx, by, 40, 28, sc, "Press a key or button for this action", false);
        } else {
            Q1_Menu_Print(bx, by, 40, 28, sc, "Enter to change, Backspace to clear", true);
        }
        int num = (int)q_countof(m_bind_names);
        for (int i = 0; i < num; i++) {
            int y = 44 + i * 10;
            Q1_Menu_Print(bx, by, 32, y, sc, m_bind_names[i].label, true);
            const char *bname = Key_GetBinding(m_bind_names[i].cmd);
            Q1_Menu_Print(bx, by, 176, y, sc, (bname && bname[0]) ? bname : "???", false);
        }
        Q1_Menu_DrawCursor(bx, by, 18, 44 + m_keys_cursor * 10, sc);
        break;
    }

    case Q1_M_HELP:
        Q1_Menu_Pic(bx, by, 0, 0, sc, pic_help[Q_clip(m_help_page, 0, 5)]);
        break;

    case Q1_M_QUIT:
        Q1_Menu_Print(bx, by, 72, 76, sc, "Are you sure you want", false);
        Q1_Menu_Print(bx, by, 84, 88, sc, "to quit Quake? (Y/N)", true);
        break;

    default:
        break;
    }
}

void Q1_Menu_CharEvent(int ch)
{
    if (Com_GameIsHexen2()) {
        H2_Menu_CharEvent(ch);
        return;
    }
    if (!Q1_Menu_IsOpen()) return;
    if (ch < 32 || ch >= 127) return;

    if (m_state == Q1_M_JOIN && m_join_cursor == 0) {
        size_t len = strlen(m_join_host);
        if (len + 1 < sizeof(m_join_host)) {
            m_join_host[len] = (char)ch;
            m_join_host[len + 1] = '\0';
        }
    } else if (m_state == Q1_M_SETUP && m_setup_cursor == 0) {
        size_t len = strlen(m_setup_name);
        if (len + 1 < sizeof(m_setup_name) && len < 15) {
            m_setup_name[len] = (char)ch;
            m_setup_name[len + 1] = '\0';
        }
    }
}

void Q1_Menu_KeyEvent(int key, bool down)
{
    if (Com_GameIsHexen2()) {
        H2_Menu_KeyEvent(key, down);
        return;
    }
    if (!down || !Q1_Menu_IsOpen()) return;

    if (m_state == Q1_M_KEYS && m_bind_grab) {
        if (key != K_ESCAPE && key != '`') {
            Key_SetBinding(key, m_bind_names[m_keys_cursor].cmd);
            S_StartLocalSound("misc/menu2.wav");
        }
        m_bind_grab = false;
        return;
    }

    switch (m_state) {
    case Q1_M_MAIN:
        if (key == K_ESCAPE) {
            if (Q1_CL_IsActive()) Q1_Menu_Close();
        } else if (key == K_UPARROW) {
            S_StartLocalSound("misc/menu1.wav");
            m_main_cursor = (m_main_cursor + 4) % 5;
        } else if (key == K_DOWNARROW) {
            S_StartLocalSound("misc/menu1.wav");
            m_main_cursor = (m_main_cursor + 1) % 5;
        } else if (key == K_ENTER || key == K_KP_ENTER) {
            if (m_main_cursor == 0) Q1_Menu_Open(Q1_M_SINGLEPLAYER);
            else if (m_main_cursor == 1) Q1_Menu_Open(Q1_M_MULTIPLAYER);
            else if (m_main_cursor == 2) Q1_Menu_Open(Q1_M_OPTIONS);
            else if (m_main_cursor == 3) { m_help_page = 0; Q1_Menu_Open(Q1_M_HELP); }
            else if (m_main_cursor == 4) Q1_Menu_Open(Q1_M_QUIT);
        }
        break;

    case Q1_M_SINGLEPLAYER:
        if (key == K_ESCAPE) {
            Q1_Menu_Open(Q1_M_MAIN);
        } else if (key == K_UPARROW) {
            S_StartLocalSound("misc/menu1.wav");
            m_sp_cursor = (m_sp_cursor + 4) % 5;
        } else if (key == K_DOWNARROW) {
            S_StartLocalSound("misc/menu1.wav");
            m_sp_cursor = (m_sp_cursor + 1) % 5;
        } else if (key == K_ENTER || key == K_KP_ENTER) {
            if (m_sp_cursor == 0) {
                Q1_Menu_Close();
                Cbuf_AddText(&cmd_buffer, "disconnect\nmaxplayers 1\nmap start\n");
            } else if (m_sp_cursor == 1) {
                Q1_Menu_Open(Q1_M_LOAD);
            } else if (m_sp_cursor == 2) {
                Q1_Menu_Open(Q1_M_SAVE);
            } else if (m_sp_cursor == 3) {
                Q1_Menu_Open(Q1_M_MODS);
            } else if (m_sp_cursor == 4) {
                Q1_Menu_Open(Q1_M_MAPS);
            }
        }
        break;

    case Q1_M_MODS:
        if (key == K_ESCAPE) {
            Q1_Menu_Open(Q1_M_SINGLEPLAYER);
        } else if (key == K_UPARROW && m_browser_mod_count > 0) {
            S_StartLocalSound("misc/menu1.wav");
            m_mods_cursor = (m_mods_cursor + m_browser_mod_count - 1) % m_browser_mod_count;
            if (m_mods_cursor < m_mods_scroll) m_mods_scroll = m_mods_cursor;
            if (m_mods_cursor >= m_mods_scroll + Q1_BROWSER_ROWS) m_mods_scroll = m_mods_cursor - Q1_BROWSER_ROWS + 1;
        } else if (key == K_DOWNARROW && m_browser_mod_count > 0) {
            S_StartLocalSound("misc/menu1.wav");
            m_mods_cursor = (m_mods_cursor + 1) % m_browser_mod_count;
            if (m_mods_cursor < m_mods_scroll) m_mods_scroll = m_mods_cursor;
            if (m_mods_cursor >= m_mods_scroll + Q1_BROWSER_ROWS) m_mods_scroll = m_mods_cursor - Q1_BROWSER_ROWS + 1;
        } else if ((key == K_ENTER || key == K_KP_ENTER) && m_browser_mod_count > 0) {
            char cmd[128];
            Q_snprintf(cmd, sizeof(cmd), "game %s\nmenu_maps\n", m_browser_mods[m_mods_cursor].dir);
            Q1_Menu_Close();
            Cbuf_AddText(&cmd_buffer, cmd);
        }
        break;

    case Q1_M_MAPS:
        if (key == K_ESCAPE) {
            Q1_Menu_Open(Q1_M_SINGLEPLAYER);
        } else if (key == K_UPARROW && m_browser_map_count > 0) {
            S_StartLocalSound("misc/menu1.wav");
            m_maps_cursor = (m_maps_cursor + m_browser_map_count - 1) % m_browser_map_count;
            if (m_maps_cursor < m_maps_scroll) m_maps_scroll = m_maps_cursor;
            if (m_maps_cursor >= m_maps_scroll + Q1_BROWSER_ROWS) m_maps_scroll = m_maps_cursor - Q1_BROWSER_ROWS + 1;
        } else if (key == K_DOWNARROW && m_browser_map_count > 0) {
            S_StartLocalSound("misc/menu1.wav");
            m_maps_cursor = (m_maps_cursor + 1) % m_browser_map_count;
            if (m_maps_cursor < m_maps_scroll) m_maps_scroll = m_maps_cursor;
            if (m_maps_cursor >= m_maps_scroll + Q1_BROWSER_ROWS) m_maps_scroll = m_maps_cursor - Q1_BROWSER_ROWS + 1;
        } else if (key == K_PGUP && m_browser_map_count > 0) {
            m_maps_cursor = max(0, m_maps_cursor - Q1_BROWSER_ROWS);
            m_maps_scroll = max(0, m_maps_scroll - Q1_BROWSER_ROWS);
        } else if (key == K_PGDN && m_browser_map_count > 0) {
            m_maps_cursor = min(m_browser_map_count - 1, m_maps_cursor + Q1_BROWSER_ROWS);
            if (m_maps_cursor >= m_maps_scroll + Q1_BROWSER_ROWS) m_maps_scroll = m_maps_cursor - Q1_BROWSER_ROWS + 1;
        } else if (key == K_LEFTARROW) {
            S_StartLocalSound("misc/menu3.wav");
            m_maps_skill = (m_maps_skill + 3) % 4;
        } else if (key == K_RIGHTARROW) {
            S_StartLocalSound("misc/menu3.wav");
            m_maps_skill = (m_maps_skill + 1) % 4;
        } else if ((key == K_ENTER || key == K_KP_ENTER) && m_browser_map_count > 0) {
            char cmd[160];
            Q_snprintf(cmd, sizeof(cmd), "disconnect\nmaxplayers 1\nskill %d\nmap %s\n",
                       m_maps_skill, m_browser_maps[m_maps_cursor].name);
            Q1_Menu_Close();
            Cbuf_AddText(&cmd_buffer, cmd);
        }
        break;

    case Q1_M_LOAD:
    case Q1_M_SAVE:
        if (key == K_ESCAPE) {
            Q1_Menu_Open(Q1_M_SINGLEPLAYER);
        } else if (key == K_UPARROW) {
            S_StartLocalSound("misc/menu1.wav");
            m_load_cursor = (m_load_cursor + Q1_MAX_SAVEGAMES - 1) % Q1_MAX_SAVEGAMES;
        } else if (key == K_DOWNARROW) {
            S_StartLocalSound("misc/menu1.wav");
            m_load_cursor = (m_load_cursor + 1) % Q1_MAX_SAVEGAMES;
        } else if (key == K_ENTER || key == K_KP_ENTER) {
            char cmd[64];
            if (m_state == Q1_M_LOAD) {
                if (m_save_loadable[m_load_cursor]) {
                    Q1_Menu_Close();
                    Q_snprintf(cmd, sizeof(cmd), "load s%d\n", m_load_cursor);
                    Cbuf_AddText(&cmd_buffer, cmd);
                }
            } else {
                Q1_Menu_Close();
                Q_snprintf(cmd, sizeof(cmd), "save s%d\n", m_load_cursor);
                Cbuf_AddText(&cmd_buffer, cmd);
            }
        }
        break;

    case Q1_M_MULTIPLAYER:
        if (key == K_ESCAPE) {
            Q1_Menu_Open(Q1_M_MAIN);
        } else if (key == K_UPARROW) {
            S_StartLocalSound("misc/menu1.wav");
            m_mp_cursor = (m_mp_cursor + 2) % 3;
        } else if (key == K_DOWNARROW) {
            S_StartLocalSound("misc/menu1.wav");
            m_mp_cursor = (m_mp_cursor + 1) % 3;
        } else if (key == K_ENTER || key == K_KP_ENTER) {
            if (m_mp_cursor == 0) Q1_Menu_Open(Q1_M_JOIN);
            else if (m_mp_cursor == 1) Q1_Menu_Open(Q1_M_NEWGAME_MP);
            else if (m_mp_cursor == 2) Q1_Menu_Open(Q1_M_SETUP);
        }
        break;

    case Q1_M_JOIN: {
        int total_items = 3 + min(Q1_SList_Count(), 8);
        if (m_join_cursor >= total_items) m_join_cursor = total_items - 1;
        if (key == K_ESCAPE) {
            Q1_Menu_Open(Q1_M_MULTIPLAYER);
        } else if (key == K_UPARROW) {
            S_StartLocalSound("misc/menu1.wav");
            m_join_cursor = (m_join_cursor + total_items - 1) % total_items;
        } else if (key == K_DOWNARROW) {
            S_StartLocalSound("misc/menu1.wav");
            m_join_cursor = (m_join_cursor + 1) % total_items;
        } else if (key == K_BACKSPACE && m_join_cursor == 0) {
            size_t len = strlen(m_join_host);
            if (len > 0) m_join_host[len - 1] = '\0';
        } else if ((key == 'r' || key == 'R') && m_join_cursor != 0) {
            S_StartLocalSound("misc/menu2.wav");
            Q1_SList_SetConsolePrint(false);
            Q1_SList_Refresh(true, false);
        } else if ((key == 'i' || key == 'I') && m_join_cursor != 0) {
            S_StartLocalSound("misc/menu2.wav");
            Q1_SList_SetConsolePrint(false);
            Q1_SList_Refresh(true, true);
        } else if (key == K_ENTER || key == K_KP_ENTER) {
            if (m_join_cursor == 2) {
                S_StartLocalSound("misc/menu2.wav");
                Q1_SList_SetConsolePrint(false);
                Q1_SList_Refresh(true, false);
            } else {
                const char *target = m_join_host;
                if (m_join_cursor >= 3) {
                    const q1_slist_entry_t *e = Q1_SList_Get(m_join_cursor - 3);
                    if (e && e->address[0]) target = e->address;
                }
                char cmd[128];
                Q1_Menu_Close();
                Q_snprintf(cmd, sizeof(cmd), "connect %s\n", target);
                Cbuf_AddText(&cmd_buffer, cmd);
            }
        }
        break;
    }

    case Q1_M_NEWGAME_MP:
        if (key == K_ESCAPE) {
            Q1_Menu_Open(Q1_M_MULTIPLAYER);
        } else if (key == K_UPARROW) {
            S_StartLocalSound("misc/menu1.wav");
            m_newmp_cursor = (m_newmp_cursor + 2) % 3;
        } else if (key == K_DOWNARROW) {
            S_StartLocalSound("misc/menu1.wav");
            m_newmp_cursor = (m_newmp_cursor + 1) % 3;
        } else if (key == K_LEFTARROW || key == K_RIGHTARROW) {
            int dir = (key == K_RIGHTARROW) ? 1 : -1;
            S_StartLocalSound("misc/menu3.wav");
            if (m_newmp_cursor == 0) {
                m_mp_maxplayers = Q_clip(m_mp_maxplayers + dir, 2, 16);
            } else if (m_newmp_cursor == 1) {
                int n = (int)q_countof(m_mp_maps);
                m_mp_map_idx = (m_mp_map_idx + n + dir) % n;
            }
        } else if (key == K_ENTER || key == K_KP_ENTER) {
            char cmd[128];
            Q1_Menu_Close();
            Q_snprintf(cmd, sizeof(cmd), "disconnect\ndeathmatch 1\nmaxplayers %d\nlisten 1\nmap %s\n",
                       m_mp_maxplayers, m_mp_maps[m_mp_map_idx]);
            Cbuf_AddText(&cmd_buffer, cmd);
        }
        break;

    case Q1_M_SETUP:
        if (key == K_ESCAPE) {
            Q1_Menu_Open(Q1_M_MULTIPLAYER);
        } else if (key == K_UPARROW) {
            S_StartLocalSound("misc/menu1.wav");
            m_setup_cursor = (m_setup_cursor + 3) % 4;
        } else if (key == K_DOWNARROW) {
            S_StartLocalSound("misc/menu1.wav");
            m_setup_cursor = (m_setup_cursor + 1) % 4;
        } else if (key == K_BACKSPACE && m_setup_cursor == 0) {
            size_t len = strlen(m_setup_name);
            if (len > 0) m_setup_name[len - 1] = '\0';
        } else if (key == K_LEFTARROW || key == K_RIGHTARROW) {
            int dir = (key == K_RIGHTARROW) ? 1 : -1;
            S_StartLocalSound("misc/menu3.wav");
            if (m_setup_cursor == 1) m_setup_top = (m_setup_top + 14 + dir) % 14;
            else if (m_setup_cursor == 2) m_setup_bottom = (m_setup_bottom + 14 + dir) % 14;
        } else if (key == K_ENTER || key == K_KP_ENTER) {
            char cmd[128];
            Q_snprintf(cmd, sizeof(cmd), "name \"%s\"\ncolor %d %d\n",
                       m_setup_name, m_setup_top, m_setup_bottom);
            Cbuf_AddText(&cmd_buffer, cmd);
            Q1_Menu_Open(Q1_M_MULTIPLAYER);
        }
        break;

    case Q1_M_OPTIONS: {
        const int opt_items = 10;
        if (key == K_ESCAPE) {
            Q1_Menu_Open(Q1_M_MAIN);
        } else if (key == K_UPARROW) {
            S_StartLocalSound("misc/menu1.wav");
            m_opt_cursor = (m_opt_cursor + opt_items - 1) % opt_items;
        } else if (key == K_DOWNARROW) {
            S_StartLocalSound("misc/menu1.wav");
            m_opt_cursor = (m_opt_cursor + 1) % opt_items;
        } else if (key == K_LEFTARROW || key == K_RIGHTARROW || key == K_ENTER || key == K_KP_ENTER) {
            int dir = (key == K_LEFTARROW) ? -1 : 1;
            S_StartLocalSound("misc/menu3.wav");
            if (m_opt_cursor == 0 && (key == K_ENTER || key == K_KP_ENTER)) {
                Q1_Menu_Open(Q1_M_KEYS);
            } else if (m_opt_cursor == 1 && (key == K_ENTER || key == K_KP_ENTER)) {
                Q1_Menu_Close();
                Con_ToggleConsole_f();
            } else if (m_opt_cursor == 2) {
                cvar_t *v = Cvar_FindVar("viewsize");
                if (v) Cvar_SetValue(v, Q_clipf(v->value + dir * 10.0f, 30.0f, 120.0f), FROM_MENU);
            } else if (m_opt_cursor == 3) {
                cvar_t *v = Cvar_FindVar("fov");
                if (v) Cvar_SetValue(v, Q_clipf(v->value + dir * 5.0f, 60.0f, 130.0f), FROM_MENU);
            } else if (m_opt_cursor == 4) {
                cvar_t *v = Cvar_FindVar("sensitivity");
                if (v) Cvar_SetValue(v, Q_clipf(v->value + dir * 0.5f, 1.0f, 11.0f), FROM_MENU);
            } else if (m_opt_cursor == 5) {
                cvar_t *v = Cvar_FindVar("cl_run");
                if (v) Cvar_SetInteger(v, !v->integer, FROM_MENU);
            } else if (m_opt_cursor == 6) {
                cvar_t *v = Cvar_FindVar("s_volume");
                if (v) Cvar_SetValue(v, Q_clipf(v->value + dir * 0.1f, 0.0f, 1.0f), FROM_MENU);
            } else if (m_opt_cursor == 7) {
                cvar_t *v = Cvar_FindVar("crosshair");
                if (v) Cvar_SetInteger(v, !v->integer, FROM_MENU);
            } else if (m_opt_cursor == 8) {
                const char *next = R_IsVulkan() ? "opengl" : "vulkan";
                Cbuf_AddText(&cmd_buffer, va("set r_renderer %s\nvid_restart force\n", next));
            } else if (m_opt_cursor == 9) {
                Cbuf_AddText(&cmd_buffer, "toggle vid_fullscreen\n");
            }
        }
        break;
    }

    case Q1_M_KEYS: {
        int num = (int)q_countof(m_bind_names);
        if (key == K_ESCAPE) {
            Q1_Menu_Open(Q1_M_OPTIONS);
        } else if (key == K_UPARROW) {
            S_StartLocalSound("misc/menu1.wav");
            m_keys_cursor = (m_keys_cursor + num - 1) % num;
        } else if (key == K_DOWNARROW) {
            S_StartLocalSound("misc/menu1.wav");
            m_keys_cursor = (m_keys_cursor + 1) % num;
        } else if (key == K_ENTER || key == K_KP_ENTER) {
            S_StartLocalSound("misc/menu2.wav");
            m_bind_grab = true;
        } else if (key == K_BACKSPACE || key == K_DEL) {
            int k = Key_EnumBindings(0, m_bind_names[m_keys_cursor].cmd);
            if (k >= 0) Key_SetBinding(k, "");
            S_StartLocalSound("misc/menu3.wav");
        }
        break;
    }

    case Q1_M_HELP:
        if (key == K_ESCAPE) {
            Q1_Menu_Open(Q1_M_MAIN);
        } else if (key == K_UPARROW || key == K_RIGHTARROW || key == K_ENTER || key == K_KP_ENTER) {
            S_StartLocalSound("misc/menu2.wav");
            m_help_page = (m_help_page + 1) % 6;
        } else if (key == K_DOWNARROW || key == K_LEFTARROW) {
            S_StartLocalSound("misc/menu2.wav");
            m_help_page = (m_help_page + 5) % 6;
        }
        break;

    case Q1_M_QUIT:
        if (key == 'n' || key == 'N' || key == K_ESCAPE) {
            Q1_Menu_Open(Q1_M_MAIN);
        } else if (key == 'y' || key == 'Y' || key == K_ENTER || key == K_KP_ENTER) {
            Cbuf_AddText(&cmd_buffer, "quit\n");
        }
        break;

    default:
        if (key == K_ESCAPE) Q1_Menu_Close();
        break;
    }
}
