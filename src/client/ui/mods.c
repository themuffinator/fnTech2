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

#include "ui.h"
#include "common/arena.h"
#include "common/files.h"
#include "common/mapdb.h"

/*
=======================================================================

MODS BROWSER MENU

=======================================================================
*/

#define MOD_COL_TITLE   0
#define MOD_COL_DIR     1
#define MOD_COL_STATUS  2
#define MOD_COL_MAX     3

typedef struct {
    char        dir[MAX_QPATH];
    bool        is_base;
    bool        arch_compatible;
    char        arch_note[64];
    color_t     color;
    char        name[];
} modEntry_t;

#define MOD_EXTRASIZE offsetof(modEntry_t, name)

typedef struct {
    menuFrameWork_t menu;
    menuList_t      list;
    char            status[96];
} m_mods_t;

static m_mods_t m_mods;

static void Mods_FreeList(void)
{
    if (m_mods.list.items) {
        for (int i = 0; i < m_mods.list.numItems; i++)
            Z_Free(m_mods.list.items[i]);
        Z_Free(m_mods.list.items);
        m_mods.list.items = NULL;
    }
    m_mods.list.numItems = 0;
}

static void Mods_UpdateStatus(void)
{
    if (m_mods.list.numItems <= 0) {
        Q_strlcpy(m_mods.status, "No mods found; Space to rescan", sizeof(m_mods.status));
        return;
    }
    int idx = Q_clip(m_mods.list.curvalue, 0, m_mods.list.numItems - 1);
    const modEntry_t *e = m_mods.list.items[idx];
    if (!e->arch_compatible) {
        Q_snprintf(m_mods.status, sizeof(m_mods.status),
                   "Module arch mismatch (%s) - switch may not load native DLL", e->arch_note);
    } else {
        Q_snprintf(m_mods.status, sizeof(m_mods.status),
                   "Enter to switch mod (%d found) | Space: rescan", m_mods.list.numItems);
    }
}

static void Mods_BuildList(void)
{
    fs_mod_info_t *infos = NULL;
    int count = FS_ListMods(&infos);
    const char *active_game = (fs_game && fs_game->string) ? fs_game->string : "";
    int active_idx = 0;

    Mods_FreeList();

    if (count > 0 && infos) {
        m_mods.list.items = UI_Malloc(sizeof(void *) * (size_t)count);
        for (int i = 0; i < count; i++) {
            const fs_mod_info_t *info = &infos[i];
            bool is_active = info->is_base ? !active_game[0] : !Q_stricmp(active_game, info->dir);
            char status_col[48];

            if (is_active) {
                Q_snprintf(status_col, sizeof(status_col), "ACTIVE (%s)", info->arch_note);
                active_idx = i;
            } else {
                Q_strlcpy(status_col, info->arch_note, sizeof(status_col));
            }

            modEntry_t *e = UI_FormatColumns(MOD_EXTRASIZE,
                                             info->title,
                                             info->is_base ? FS_BaseGame() : info->dir,
                                             status_col,
                                             NULL);
            Q_strlcpy(e->dir, info->dir, sizeof(e->dir));
            e->is_base = info->is_base;
            e->arch_compatible = info->arch_compatible;
            Q_strlcpy(e->arch_note, info->arch_note, sizeof(e->arch_note));
            if (!info->arch_compatible) {
                e->color.u32 = uis.color.disabled.u32;
            } else if (is_active) {
                e->color.u32 = COLOR_U32_GREEN;
            } else {
                e->color.u32 = COLOR_U32_WHITE;
            }
            m_mods.list.items[m_mods.list.numItems++] = e;
        }
    }

    FS_FreeMods(infos);
    MenuList_Init(&m_mods.list);
    MenuList_SetValue(&m_mods.list, active_idx);
    Mods_UpdateStatus();
}

static menuSound_t Mods_Activate(menuCommon_t *self)
{
    if (m_mods.list.numItems <= 0)
        return QMS_BEEP;
    int idx = Q_clip(m_mods.list.curvalue, 0, m_mods.list.numItems - 1);
    const modEntry_t *e = m_mods.list.items[idx];
    if (e->is_base || !e->dir[0]) {
        Cbuf_AddText(&cmd_buffer, "mod_switch base\n");
    } else {
        Cbuf_AddText(&cmd_buffer, va("mod_switch \"%s\"\n", e->dir));
    }
    return QMS_IN;
}

static menuSound_t Mods_Change(menuCommon_t *self)
{
    Mods_UpdateStatus();
    return QMS_SILENT;
}

static void Mods_Size(menuFrameWork_t *self)
{
    int w = uis.width - MLIST_PADDING * 2;
    m_mods.list.generic.x      = 0;
    m_mods.list.generic.y      = CONCHAR_HEIGHT;
    m_mods.list.generic.height = uis.height - CONCHAR_HEIGHT * 2 - 1;
    m_mods.list.columns[MOD_COL_DIR].width    = 14 * CONCHAR_WIDTH + MLIST_PADDING;
    m_mods.list.columns[MOD_COL_STATUS].width = 18 * CONCHAR_WIDTH + MLIST_PADDING;
    m_mods.list.columns[MOD_COL_TITLE].width  = w - MLIST_SCROLLBAR_WIDTH -
                                                m_mods.list.columns[MOD_COL_DIR].width -
                                                m_mods.list.columns[MOD_COL_STATUS].width;
    if (m_mods.list.columns[MOD_COL_TITLE].width < 12 * CONCHAR_WIDTH) {
        m_mods.list.columns[MOD_COL_TITLE].width = w - MLIST_SCROLLBAR_WIDTH;
        m_mods.list.columns[MOD_COL_DIR].width = 0;
        m_mods.list.columns[MOD_COL_STATUS].width = 0;
        m_mods.list.numcolumns = 1;
    } else {
        m_mods.list.numcolumns = MOD_COL_MAX;
    }
}

static menuSound_t Mods_Keydown(menuFrameWork_t *self, int key)
{
    if (key == K_SPACE || key == K_F5) {
        Mods_BuildList();
        return QMS_IN;
    }
    return QMS_NOTHANDLED;
}

static void Mods_Draw(menuFrameWork_t *self)
{
    Menu_Draw(self);
    UI_DrawString(uis.width / 2, uis.height - CONCHAR_HEIGHT,
                  UI_CENTER, COLOR_WHITE, m_mods.status);
}

static void Mods_Expose(menuFrameWork_t *self)
{
    Mods_BuildList();
}

static void Mods_Pop(menuFrameWork_t *self)
{
    Mods_FreeList();
}

static void Mods_Free(menuFrameWork_t *self)
{
    Mods_FreeList();
    Z_Free(m_mods.menu.items);
    memset(&m_mods, 0, sizeof(m_mods));
}

void M_Menu_Mods(void)
{
    m_mods.menu.name        = "mods";
    m_mods.menu.title       = "Mods & Expansions";
    m_mods.menu.draw        = Mods_Draw;
    m_mods.menu.expose      = Mods_Expose;
    m_mods.menu.pop         = Mods_Pop;
    m_mods.menu.size        = Mods_Size;
    m_mods.menu.keydown     = Mods_Keydown;
    m_mods.menu.free        = Mods_Free;
    m_mods.menu.image       = uis.backgroundHandle;
    m_mods.menu.color.u32   = uis.color.background.u32;
    m_mods.menu.transparent = uis.transparent;

    m_mods.list.generic.type     = MTYPE_LIST;
    m_mods.list.generic.flags    = QMF_HASFOCUS;
    m_mods.list.generic.activate = Mods_Activate;
    m_mods.list.generic.change   = Mods_Change;
    m_mods.list.numcolumns       = MOD_COL_MAX;
    m_mods.list.extrasize        = MOD_EXTRASIZE;
    m_mods.list.mlFlags          = MLF_HEADER | MLF_SCROLLBAR | MLF_COLOR;

    m_mods.list.columns[MOD_COL_TITLE].name     = "Mod / Expansion";
    m_mods.list.columns[MOD_COL_TITLE].uiFlags  = UI_LEFT;
    m_mods.list.columns[MOD_COL_DIR].name       = "Folder";
    m_mods.list.columns[MOD_COL_DIR].uiFlags    = UI_LEFT;
    m_mods.list.columns[MOD_COL_STATUS].name    = "Status";
    m_mods.list.columns[MOD_COL_STATUS].uiFlags = UI_RIGHT;

    Menu_AddItem(&m_mods.menu, &m_mods.list);
    List_Append(&ui_menus, &m_mods.menu.entry);
}

/*
=======================================================================

CUSTOM MAPS BROWSER MENU

=======================================================================
*/

#define MAP_COL_NAME    0
#define MAP_COL_TITLE   1
#define MAP_COL_SOURCE  2
#define MAP_COL_MAX     3

typedef struct {
    char        bsp[MAX_QPATH];
    char        title[64];
    char        types[32];
    char        levelshot[MAX_QPATH];
    bool        from_mod;
    color_t     color;
    char        name[];
} mapEntry_t;

#define MAP_EXTRASIZE offsetof(mapEntry_t, name)

typedef enum {
    MAP_LAUNCH_SP = 0,
    MAP_LAUNCH_DM = 1,
    MAP_LAUNCH_COOP = 2,
    MAP_LAUNCH_COUNT = 3
} mapLaunchMode_t;

typedef struct {
    menuFrameWork_t menu;
    menuList_t      list;
    mapEntry_t      **all_items;
    int             num_all;
    char            filter[64];
    bool            filter_active;
    bool            mod_only;
    mapLaunchMode_t launch_mode;
    char            status[128];
    char            preview_path[MAX_QPATH];
    qhandle_t       preview_pic;
    int             preview_x;
    int             preview_y;
    int             preview_w;
    int             preview_h;
} m_maps_t;

static m_maps_t m_maps;

static const char *Maps_ModeLabel(mapLaunchMode_t mode)
{
    switch (mode) {
    case MAP_LAUNCH_DM:   return "DM";
    case MAP_LAUNCH_COOP: return "Co-op";
    default:              return "SP";
    }
}

static void Maps_FreeAll(void)
{
    if (m_maps.all_items) {
        for (int i = 0; i < m_maps.num_all; i++)
            Z_Free(m_maps.all_items[i]);
        Z_Free(m_maps.all_items);
        m_maps.all_items = NULL;
    }
    m_maps.num_all = 0;
    Z_Free(m_maps.list.items);
    m_maps.list.items = NULL;
    m_maps.list.numItems = 0;
    m_maps.preview_path[0] = '\0';
    m_maps.preview_pic = 0;
}

static void Maps_RefreshPreview(void)
{
    if (m_maps.list.numItems <= 0) {
        m_maps.preview_path[0] = '\0';
        m_maps.preview_pic = 0;
        return;
    }
    int idx = Q_clip(m_maps.list.curvalue, 0, m_maps.list.numItems - 1);
    const mapEntry_t *e = m_maps.list.items[idx];
    if (!e || !e->levelshot[0]) {
        m_maps.preview_path[0] = '\0';
        m_maps.preview_pic = 0;
        return;
    }
    if (!Q_stricmp(m_maps.preview_path, e->levelshot))
        return;

    Q_strlcpy(m_maps.preview_path, e->levelshot, sizeof(m_maps.preview_path));
    char reg_path[MAX_QPATH + 2];
    if (e->levelshot[0] == '/' || e->levelshot[0] == '\\')
        Q_strlcpy(reg_path, e->levelshot, sizeof(reg_path));
    else
        Q_snprintf(reg_path, sizeof(reg_path), "/%s", e->levelshot);
    m_maps.preview_pic = R_RegisterImage(reg_path, IT_PIC,
        (imageflags_t)(IF_OPTIONAL | IF_NO_COLOR_ADJUST | IF_LINEAR));
}

static void Maps_UpdateStatus(void)
{
    if (m_maps.filter_active) {
        Q_snprintf(m_maps.status, sizeof(m_maps.status),
                   "Filter: %s_  (%d/%d) | Enter: done | Esc: clear",
                   m_maps.filter, m_maps.list.numItems, m_maps.num_all);
    } else if (m_maps.filter[0]) {
        Q_snprintf(m_maps.status, sizeof(m_maps.status),
                   "[%d/%d] Filter:'%s' | Mode:%s(M) | ModOnly:%s(O) | /:search",
                   m_maps.list.numItems, m_maps.num_all, m_maps.filter,
                   Maps_ModeLabel(m_maps.launch_mode),
                   m_maps.mod_only ? "ON" : "OFF");
    } else {
        Q_snprintf(m_maps.status, sizeof(m_maps.status),
                   "[%d maps] Enter:play | Mode:%s(M) | ModOnly:%s(O) | /:search | F5:rescan",
                   m_maps.list.numItems,
                   Maps_ModeLabel(m_maps.launch_mode),
                   m_maps.mod_only ? "ON" : "OFF");
    }
}

static void Maps_RebuildFiltered(void)
{
    Z_Free(m_maps.list.items);
    m_maps.list.items = NULL;
    m_maps.list.numItems = 0;

    if (m_maps.num_all > 0) {
        m_maps.list.items = UI_Malloc(sizeof(void *) * (size_t)m_maps.num_all);
        for (int i = 0; i < m_maps.num_all; i++) {
            mapEntry_t *e = m_maps.all_items[i];
            if (m_maps.mod_only && !e->from_mod)
                continue;
            if (m_maps.filter[0] &&
                !Q_stristr(e->bsp, m_maps.filter) &&
                !Q_stristr(e->title, m_maps.filter)) {
                continue;
            }
            m_maps.list.items[m_maps.list.numItems++] = e;
        }
    }

    MenuList_Init(&m_maps.list);
    Maps_RefreshPreview();
    Maps_UpdateStatus();
}

static bool Maps_ListContains(void **list, int count, const char *stem)
{
    for (int i = 0; i < count; i++) {
        if (!Q_stricmp((const char *)list[i], stem))
            return true;
    }
    return false;
}

static void Maps_BuildList(void)
{
    int all_count = 0;
    void **all_bsps = FS_ListFiles("maps", ".bsp", FS_SEARCH_STRIPEXT, &all_count);
    int mod_count = 0;
    void **mod_bsps = NULL;
    const bool has_mod = fs_game && fs_game->string[0] != '\0';
    const mapdb_t *db = MapDB_Get();

    Arena_Reload();

    if (has_mod)
        mod_bsps = FS_ListFiles("maps", ".bsp", FS_SEARCH_STRIPEXT | FS_PATH_GAME, &mod_count);

    Maps_FreeAll();

    if (all_bsps && all_count > 0) {
        m_maps.all_items = UI_Malloc(sizeof(mapEntry_t *) * (size_t)all_count);
        for (int i = 0; i < all_count; i++) {
            const char *stem = (const char *)all_bsps[i];
            bool from_mod = has_mod && mod_bsps && Maps_ListContains(mod_bsps, mod_count, stem);
            const char *title = "";
            char type_tags[32] = "";
            char levelshot[MAX_QPATH] = "";

            const arena_info_t *arena = Arena_FindByMap(stem);
            if (arena) {
                if (arena->longname[0])
                    title = arena->longname;
                if (arena->types)
                    Arena_FormatTypes(arena->types, type_tags, sizeof(type_tags));
            }

            if (!title[0] && db && db->maps) {
                for (size_t m = 0; m < db->num_maps; m++) {
                    if (!Q_stricmp(db->maps[m].bsp, stem)) {
                        title = db->maps[m].title;
                        break;
                    }
                }
            }

            Arena_FindLevelshot(stem, levelshot, sizeof(levelshot));

            char title_col[96];
            if (type_tags[0]) {
                Q_snprintf(title_col, sizeof(title_col), "%s [%s]",
                           title[0] ? title : stem, type_tags);
            } else {
                Q_strlcpy(title_col, title[0] ? title : stem, sizeof(title_col));
            }

            mapEntry_t *e = UI_FormatColumns(MAP_EXTRASIZE,
                                             stem,
                                             title_col,
                                             from_mod ? "MOD" : "BASE",
                                             NULL);
            Q_strlcpy(e->bsp, stem, sizeof(e->bsp));
            Q_strlcpy(e->title, title[0] ? title : stem, sizeof(e->title));
            Q_strlcpy(e->types, type_tags, sizeof(e->types));
            Q_strlcpy(e->levelshot, levelshot, sizeof(e->levelshot));
            e->from_mod = from_mod;
            e->color.u32 = from_mod ? COLOR_U32_GREEN : COLOR_U32_WHITE;
            m_maps.all_items[m_maps.num_all++] = e;
        }
    }

    if (mod_bsps)
        FS_FreeList(mod_bsps);
    if (all_bsps)
        FS_FreeList(all_bsps);

    Maps_RebuildFiltered();
}

static menuSound_t Maps_Activate(menuCommon_t *self)
{
    if (m_maps.list.numItems <= 0)
        return QMS_BEEP;
    int idx = Q_clip(m_maps.list.curvalue, 0, m_maps.list.numItems - 1);
    const mapEntry_t *e = m_maps.list.items[idx];
    if (m_maps.launch_mode == MAP_LAUNCH_DM) {
        Cbuf_AddText(&cmd_buffer, va("forcemenuoff; deathmatch 1; coop 0; map \"%s\" force\n", e->bsp));
    } else if (m_maps.launch_mode == MAP_LAUNCH_COOP) {
        Cbuf_AddText(&cmd_buffer, va("forcemenuoff; deathmatch 0; coop 1; map \"%s\" force\n", e->bsp));
    } else {
        Cbuf_AddText(&cmd_buffer, va("forcemenuoff; deathmatch 0; coop 0; maxclients 1; map \"%s\" force\n", e->bsp));
    }
    return QMS_IN;
}

static menuSound_t Maps_Change(menuCommon_t *self)
{
    Maps_RefreshPreview();
    Maps_UpdateStatus();
    return QMS_SILENT;
}

static void Maps_Size(menuFrameWork_t *self)
{
    int preview_panel = 0;
    if (uis.width >= 480) {
        preview_panel = Q_clip(uis.width / 3, 144, 240);
        m_maps.preview_w = preview_panel - 16;
        m_maps.preview_h = (m_maps.preview_w * 3) / 4;
        m_maps.preview_x = uis.width - preview_panel + 8;
        m_maps.preview_y = CONCHAR_HEIGHT * 2 + 8;
    } else {
        m_maps.preview_w = 0;
        m_maps.preview_h = 0;
    }

    int w = uis.width - preview_panel - MLIST_PADDING * 2;
    m_maps.list.generic.x      = 0;
    m_maps.list.generic.y      = CONCHAR_HEIGHT;
    m_maps.list.generic.height = uis.height - CONCHAR_HEIGHT * 2 - 1;
    m_maps.list.columns[MAP_COL_NAME].width   = 16 * CONCHAR_WIDTH + MLIST_PADDING;
    m_maps.list.columns[MAP_COL_SOURCE].width = 6 * CONCHAR_WIDTH + MLIST_PADDING;
    m_maps.list.columns[MAP_COL_TITLE].width  = w - MLIST_SCROLLBAR_WIDTH -
                                                m_maps.list.columns[MAP_COL_NAME].width -
                                                m_maps.list.columns[MAP_COL_SOURCE].width;
    if (m_maps.list.columns[MAP_COL_TITLE].width < 12 * CONCHAR_WIDTH) {
        m_maps.list.columns[MAP_COL_NAME].width = w - MLIST_SCROLLBAR_WIDTH;
        m_maps.list.columns[MAP_COL_TITLE].width = 0;
        m_maps.list.columns[MAP_COL_SOURCE].width = 0;
        m_maps.list.numcolumns = 1;
    } else {
        m_maps.list.numcolumns = MAP_COL_MAX;
    }
}

static menuSound_t Maps_Keydown(menuFrameWork_t *self, int key)
{
    if (m_maps.filter_active) {
        if (key == K_ESCAPE) {
            m_maps.filter[0] = '\0';
            m_maps.filter_active = false;
            Maps_RebuildFiltered();
            return QMS_OUT;
        }
        if (key == K_ENTER || key == K_KP_ENTER) {
            m_maps.filter_active = false;
            Maps_UpdateStatus();
            return QMS_IN;
        }
        if (key == K_BACKSPACE) {
            size_t len = strlen(m_maps.filter);
            if (len > 0) {
                m_maps.filter[len - 1] = '\0';
                Maps_RebuildFiltered();
            }
            return QMS_MOVE;
        }
        if (key >= 32 && key < 127) {
            size_t len = strlen(m_maps.filter);
            if (len + 1 < sizeof(m_maps.filter)) {
                m_maps.filter[len] = (char)key;
                m_maps.filter[len + 1] = '\0';
                Maps_RebuildFiltered();
            }
            return QMS_MOVE;
        }
        return QMS_SILENT;
    }

    if (key == '/') {
        m_maps.filter_active = true;
        Maps_UpdateStatus();
        return QMS_MOVE;
    }
    if (key == 'm' || key == 'M') {
        m_maps.launch_mode = (mapLaunchMode_t)((m_maps.launch_mode + 1) % MAP_LAUNCH_COUNT);
        Maps_UpdateStatus();
        return QMS_MOVE;
    }
    if (key == 'o' || key == 'O') {
        m_maps.mod_only = !m_maps.mod_only;
        Maps_RebuildFiltered();
        return QMS_MOVE;
    }
    if (key == K_F5 || key == K_SPACE) {
        Maps_BuildList();
        return QMS_IN;
    }
    return QMS_NOTHANDLED;
}

static void Maps_Draw(menuFrameWork_t *self)
{
    Menu_Draw(self);

    if (m_maps.preview_w > 0 && m_maps.list.numItems > 0) {
        int idx = Q_clip(m_maps.list.curvalue, 0, m_maps.list.numItems - 1);
        const mapEntry_t *e = m_maps.list.items[idx];
        Maps_RefreshPreview();

        int px = m_maps.preview_x;
        int py = m_maps.preview_y;
        int pw = m_maps.preview_w;
        int ph = m_maps.preview_h;

        R_DrawFill32(px - 2, py - 2, pw + 4, ph + 4, COLOR_RGBA(220, 220, 220, 180));
        R_DrawFill32(px, py, pw, ph, COLOR_RGBA(16, 18, 22, 235));
        if (m_maps.preview_pic) {
            R_DrawStretchPic(px, py, pw, ph, COLOR_WHITE, m_maps.preview_pic);
        } else {
            UI_DrawString(px + pw / 2, py + ph / 2 - CONCHAR_HEIGHT / 2,
                          UI_CENTER, COLOR_RGB(160, 160, 160), "No Levelshot");
        }

        int cy = py + ph + 8;
        if (e) {
            UI_DrawString(px + pw / 2, cy, UI_CENTER | UI_ALTCOLOR, COLOR_WHITE, e->title);
            cy += CONCHAR_HEIGHT + 3;
            UI_DrawString(px + pw / 2, cy, UI_CENTER, COLOR_RGB(200, 200, 200), e->bsp);
            if (e->types[0]) {
                cy += CONCHAR_HEIGHT + 3;
                UI_DrawString(px + pw / 2, cy, UI_CENTER, COLOR_RGB(130, 220, 140), e->types);
            }
        }
    }

    UI_DrawString(uis.width / 2, uis.height - CONCHAR_HEIGHT,
                  UI_CENTER, COLOR_WHITE, m_maps.status);
}

static void Maps_Expose(menuFrameWork_t *self)
{
    m_maps.filter_active = false;
    Maps_BuildList();
}

static void Maps_Pop(menuFrameWork_t *self)
{
    m_maps.filter_active = false;
    Maps_FreeAll();
}

static void Maps_Free(menuFrameWork_t *self)
{
    Maps_FreeAll();
    Z_Free(m_maps.menu.items);
    memset(&m_maps, 0, sizeof(m_maps));
}

void M_Menu_Maps(void)
{
    m_maps.menu.name        = "maps";
    m_maps.menu.title       = "Map Browser";
    m_maps.menu.draw        = Maps_Draw;
    m_maps.menu.expose      = Maps_Expose;
    m_maps.menu.pop         = Maps_Pop;
    m_maps.menu.size        = Maps_Size;
    m_maps.menu.keydown     = Maps_Keydown;
    m_maps.menu.free        = Maps_Free;
    m_maps.menu.image       = uis.backgroundHandle;
    m_maps.menu.color.u32   = uis.color.background.u32;
    m_maps.menu.transparent = uis.transparent;

    m_maps.list.generic.type     = MTYPE_LIST;
    m_maps.list.generic.flags    = QMF_HASFOCUS;
    m_maps.list.generic.activate = Maps_Activate;
    m_maps.list.generic.change   = Maps_Change;
    m_maps.list.numcolumns       = MAP_COL_MAX;
    m_maps.list.extrasize        = MAP_EXTRASIZE;
    m_maps.list.mlFlags          = MLF_HEADER | MLF_SCROLLBAR | MLF_COLOR;

    m_maps.list.columns[MAP_COL_NAME].name      = "Map";
    m_maps.list.columns[MAP_COL_NAME].uiFlags   = UI_LEFT;
    m_maps.list.columns[MAP_COL_TITLE].name     = "Title";
    m_maps.list.columns[MAP_COL_TITLE].uiFlags  = UI_LEFT;
    m_maps.list.columns[MAP_COL_SOURCE].name    = "Source";
    m_maps.list.columns[MAP_COL_SOURCE].uiFlags = UI_RIGHT;

    Menu_AddItem(&m_maps.menu, &m_maps.list);
    List_Append(&ui_menus, &m_maps.menu.entry);
}
