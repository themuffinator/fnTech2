/*
Copyright (C) 2003-2006 Andrey Nazarov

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
#include "client/input.h"
#include "client/presets.h"
#include "client/ui_modern.h"
#include "common/game_profile.h"
#include "common/prompt.h"
#include "server/server.h"
#include "q1/q1_client.h"
#include "q1/q1_csqc.h"
#include "ufoai/ufoai_bridge.h"

uiStatic_t    uis;

LIST_DECL(ui_menus);

cvar_t    *ui_debug;
static cvar_t    *ui_open;
static cvar_t    *ui_scale;
static cvar_t    *ui_mouse;
static bool      ui_classic_loaded;
static bool      ui_classic_loading;

static qhandle_t career_icons[3];
static qhandle_t flights_card, flights_vignette;

// The title page and the smaller in-game card use the same three wordmarks.
// Derive hit targets from the visible sheet, including on ultrawide screens.
static void FlightsMain_Size(menuFrameWork_t *menu)
{
    const int w = min(uis.width, uis.height * 40 / 33);
    const int h = min(uis.height, w * 33 / 40);
    const int left = (uis.width - w) / 2, top = (uis.height - h) / 2;
    const bool card = menu->transparent && flights_card;
    const int size = h * 35 / 100;
    menu->plaque_rc = card ? (vrect_t){ left + w * 60 / 100, top + h * 54 / 100, size, size }
                           : (vrect_t){ left, top, w, h };
    for (int i = 0; i < menu->nitems; i++) {
        menuCommon_t *item = menu->items[i];
        item->x = left + w * 61 / 100;
        item->y = top + h * (600 + 84 * i) / 1000;
        item->width = w * 25 / 100;
        item->height = h * 8 / 100;
    }
}

static void FlightsMain_Draw(menuFrameWork_t *menu)
{
    const vrect_t *r = &menu->plaque_rc;
    const bool card = menu->transparent && flights_card;
    if (card) {
        R_DrawFill32(0, 0, uis.width, uis.height, menu->color);
    } else {
        R_DrawFill32(0, 0, uis.width, uis.height, COLOR_RGB(52, 47, 0));
        for (int i = 0; i < 10; ++i)
            R_DrawFill32(0, i * uis.height / 10, uis.width, uis.height / 15, COLOR_RGBA(0, 0, 0, 64));
    }
    R_DrawStretchPic(r->x, r->y, r->width, r->height, COLOR_WHITE, card ? flights_card : menu->plaque);
    if (!card && flights_vignette)
        R_DrawStretchPic(0, 0, uis.width, uis.height, COLOR_WHITE, flights_vignette);
    for (int i = 0; i < menu->nitems; ++i) {
        menuBitmap_t *item = menu->items[i];
        const vrect_t *b = &item->generic.rect;
        bool focus = (item->generic.flags & QMF_HASFOCUS) != 0;
        R_DrawStretchPic(b->x, b->y, b->width, b->height,
                         COLOR_RGBA(255, 255, 255, focus ? 255 : 128), item->pics[focus]);
    }
}

// The standalone retail plaque is horizontal. Place the three bitmap buttons
// in a separate column and use their scaled bounds for mouse hit testing too.
static void CareerMain_Size(menuFrameWork_t *menu)
{
    int width = min(uis.width, uis.height * 2);
    int left = (uis.width - width) / 2;
    int top = (uis.height - width / 4) / 2;
    menu->plaque_rc = (vrect_t){ left + width / 16, top, width * 2 / 5, width / 10 };
    for (int i = 0; i < menu->nitems; i++) {
        menuCommon_t *item = menu->items[i];
        item->x = left + width * 18 / 25;
        item->y = top + i * width / 16;
        item->width = width / 5;
        item->height = width / 20;
    }
}

static void CareerMain_Draw(menuFrameWork_t *menu)
{
    const vrect_t *r = &menu->plaque_rc;
    R_DrawFill32(0, 0, uis.width, uis.height, menu->color);
    R_DrawStretchPic(r->x, r->y, r->width, r->height, COLOR_WHITE, menu->plaque);
    for (int i = 0; i < menu->nitems; i++) {
        menuBitmap_t *item = menu->items[i];
        const vrect_t *b = &item->generic.rect;
        bool focus = (item->generic.flags & QMF_HASFOCUS) != 0;
        color_t tint = focus ? COLOR_WHITE : COLOR_RGB(155, 155, 155);
        R_DrawStretchPic(b->x, b->y, b->width, b->height, tint, item->pics[focus]);
        if (focus && !menu->transparent && career_icons[i])
            R_DrawStretchPic(r->x + r->width / 4, r->y + r->height * 3 / 2,
                             r->width / 2, r->height, COLOR_WHITE, career_icons[i]);
    }
}

static void CareerQuit_Size(menuFrameWork_t *menu)
{
    // The transparent poster has its Y/N prompt across the middle quarter.
    int size = min(uis.width, uis.height);
    menu->plaque_rc = (vrect_t){ (uis.width - size) / 2, (uis.height - size) / 2, size, size };
    if (Com_GameIsTFOL()) {
        int w = min(uis.width, size * 4 / 5);
        menu->plaque_rc = (vrect_t){ (uis.width - w) / 2, (uis.height / 2) - w / 8, w, w / 8 };
        menu->logo_rc = (vrect_t){ (uis.width - w) / 2, uis.height / 2, w, w / 8 };
    }
    for (int i = 0; i < menu->nitems; i++) {
        menuCommon_t *item = menu->items[i];
        item->x = uis.width / 2;
        item->y = uis.height / 2 + size / 6 + i * MENU_SPACING;
    }
}

static void CareerMenus_Init(void)
{
    menuFrameWork_t *menu = UI_FindMenu("quit");
    if (menu && menu->plaque && menu->nitems == 2) {
        Z_Free(menu->title);
        menu->title = NULL;
        menu->size = CareerQuit_Size;
    }

    menu = UI_FindMenu("main");
    if (!menu || !menu->plaque || menu->nitems != q_countof(career_icons))
        return;
    for (int i = 0; i < menu->nitems; i++) {
        menuCommon_t *item = menu->items[i];
        if (item->type != MTYPE_BITMAP) return; // text fallback or custom menu
    }
    if (Com_GameIsTFOL()) {
        flights_card = R_RegisterPic("m_main_minibox");
        flights_vignette = R_RegisterPic("vignette");
        menu->size = FlightsMain_Size;
        menu->draw = FlightsMain_Draw;
        return;
    }
    for (int i = 0; i < menu->nitems; i++)
        career_icons[i] = R_RegisterImage(va("/pics/m_icon%d.jpg", i + 1), IT_PIC, IF_PERMANENT | IF_OPTIONAL);
    menu->size = CareerMain_Size;
    menu->draw = CareerMain_Draw;
}

static bool CareerInGame(void)
{
    return sv_running && sv_running->integer == ss_game;
}

static void UI_EnsureClassicLoaded(void)
{
    if (ui_classic_loaded || ui_classic_loading || !uis.initialized) {
        return;
    }
    if (Com_GameIsUfoAI() || Com_GameUsesQ1Runtime()) {
        return;
    }

    ui_classic_loading = true;

    if (!Com_GameIsSoF() && !Com_GameIsBlendo()) {
        for (int i = 0; i < NUM_CURSOR_FRAMES; i++) {
            uis.bitmapCursors[i] = R_RegisterPic(va("m_cursor%d", i));
        }
    }

    // load custom menus
    UI_LoadScript();

    // load built-in menus
    if (Com_GameIsBlendo()) {
        CareerMenus_Init();
    } else {
        M_Menu_PlayerConfig();
        M_Menu_Servers();
        M_Menu_Demos();
        M_Menu_Mods();
        M_Menu_Maps();
    }

    Com_DPrintf("Registered %d menus.\n", List_Count(&ui_menus));

    ui_classic_loading = false;
    ui_classic_loaded = true;
}

// ===========================================================================

/*
=================
UI_PushMenu
=================
*/
void UI_PushMenu(menuFrameWork_t *menu)
{
    int i, j;

    if (!menu) {
        return;
    }

    if (Com_GameIsBlendo()) {
        bool playing = CareerInGame();
        if (!playing && !strcmp(menu->name, "savegame")) return;
        if (Com_GameIsTFOL() && !menu->image) {
            // Retail leaves 40% of the scene visible behind its menus.
            menu->transparent = playing;
            menu->color = COLOR_RGBA(0, 0, 0, playing ? 153 : 255);
        } else if (menu->draw == CareerMain_Draw) {
            menu->transparent = playing;
            menu->color = COLOR_RGBA(0, 0, 0, playing ? 150 : 255);
        }
        if (!strcmp(menu->name, "singleplayer")) {
            for (int k = 0; k < menu->nitems; k++) {
                menuCommon_t *item = menu->items[k];
                if (item->type == MTYPE_ACTION && !strcmp(((menuAction_t *)item)->cmd, "pushmenu savegame")) {
                    if (playing) item->flags &= ~QMF_GRAYED;
                    else item->flags = (item->flags & ~QMF_HASFOCUS) | QMF_GRAYED;
                }
            }
        }
    }

    // if this menu is already present, drop back to that level
    // to avoid stacking menus by hotkeys
    for (i = 0; i < uis.menuDepth; i++) {
        if (uis.layers[i] == menu) {
            break;
        }
    }

    if (i == uis.menuDepth) {
        if (uis.menuDepth >= MAX_MENU_DEPTH) {
            Com_EPrintf("UI_PushMenu: MAX_MENU_DEPTH exceeded\n");
            return;
        }
        uis.layers[uis.menuDepth++] = menu;
    } else {
        for (j = i; j < uis.menuDepth; j++) {
            UI_PopMenu();
        }
        uis.menuDepth = i + 1;
    }

    if (menu->push && !menu->push(menu)) {
        uis.menuDepth--;
        return;
    }

    Menu_Init(menu);

    Key_SetDest((Key_GetDest() & ~KEY_CONSOLE) | KEY_MENU);

    Con_Close(true);

    if (!uis.activeMenu) {
        if (!uis.mouseInWindow) {
            uis.mouseCoords[0] = -1;
            uis.mouseCoords[1] = -1;
        }

        uis.entersound = true;
    }

    uis.activeMenu = menu;

    UI_DoHitTest();

    if (menu->expose) {
        menu->expose(menu);
    }
}

static void UI_Resize(void)
{
    int i;

    if (r_config.width < 1 || r_config.height < 1) {
        return;
    }

    uis.scale = R_ClampScale(ui_scale);
    // Keep both bindings and the longest retail item names on screen at 640x480.
    if (Com_GameIsBlendo() && !ui_scale->value)
        uis.scale = max(uis.scale, 1.0f / max(1, r_config.width / 480));
    uis.width = max(1, Q_rint(r_config.width * uis.scale));
    uis.height = max(1, Q_rint(r_config.height * uis.scale));

    for (i = 0; i < uis.menuDepth; i++) {
        Menu_Init(uis.layers[i]);
    }

    //CL_WarpMouse(0, 0);
}


/*
=================
UI_ForceMenuOff
=================
*/
void UI_ForceMenuOff(void)
{
    UI_Modern_ForceMenuOff();

    if (Com_GameUsesQ1Runtime()) {
        Q1_Menu_Close();
        Key_SetDest(Key_GetDest() & ~KEY_MENU);
        return;
    }

    menuFrameWork_t *menu;
    int i;

    for (i = 0; i < uis.menuDepth; i++) {
        menu = uis.layers[i];
        if (menu->pop) {
            menu->pop(menu);
        }
    }

    Key_SetDest(Key_GetDest() & ~KEY_MENU);
    uis.menuDepth = 0;
    uis.activeMenu = NULL;
    uis.mouseTracker = NULL;
    uis.transparent = false;
}

/*
=================
UI_PopMenu
=================
*/
void UI_PopMenu(void)
{
    menuFrameWork_t *menu;

    Q_assert(uis.menuDepth > 0);

    menu = uis.layers[--uis.menuDepth];
    if (menu->pop) {
        menu->pop(menu);
    }

    if (!uis.menuDepth) {
        const settings_tx_t *tx = Presets_GetDisplayTx();
        if (tx && tx->awaiting_confirm) {
            uis.activeMenu = NULL;
            uis.mouseTracker = NULL;
            uis.transparent = true;
            return;
        }
        UI_ForceMenuOff();
        return;
    }

    uis.activeMenu = uis.layers[uis.menuDepth - 1];
    uis.mouseTracker = NULL;

    UI_DoHitTest();
}

/*
=================
UI_IsTransparent
=================
*/
bool UI_IsTransparent(void)
{
    if (Com_GameIsUfoAI()) {
        return true;
    }

    if (UI_Modern_IsActive()) {
        return UI_Modern_IsTransparent();
    }

    if (Com_GameUsesQ1Runtime()) {
        return Q1_Menu_IsTransparent();
    }

    if (!(Key_GetDest() & KEY_MENU)) {
        return true;
    }

    if (!uis.activeMenu) {
        return true;
    }

    return uis.activeMenu->transparent;
}

menuFrameWork_t *UI_FindMenu(const char *name)
{
    menuFrameWork_t *menu;

    UI_EnsureClassicLoaded();

    LIST_FOR_EACH(menuFrameWork_t, menu, &ui_menus, entry) {
        if (!strcmp(menu->name, name)) {
            return menu;
        }
    }

    return NULL;
}

/*
=================
UI_OpenMenu
=================
*/
void UI_OpenMenu(uiMenu_t type)
{
    if (Com_GameIsUfoAI()) {
        return;
    }

    if (type != UIMENU_NONE) {
        SCR_EndLoadingPlaque();
    }

    if (UI_Modern_Enabled()) {
        UI_ForceMenuOff();
        if (UI_Modern_OpenMenu(type)) {
            if (UI_Modern_IsActive()) {
                Key_SetDest((Key_GetDest() & ~KEY_CONSOLE) | KEY_MENU);
                Con_Close(true);
            }
            return;
        }
    }

    if (Com_GameUsesQ1Runtime()) {
        if (type == UIMENU_NONE) {
            Q1_Menu_Close();
        } else if (type == UIMENU_DEFAULT) {
            if (ui_open && ui_open->integer) {
                Q1_Menu_Open(0);
            }
        } else {
            Q1_Menu_Open(0);
        }
        return;
    }

    menuFrameWork_t *menu = NULL;

    if (!uis.initialized) {
        return;
    }

    // close any existing menus
    UI_ForceMenuOff();

    switch (type) {
    case UIMENU_DEFAULT:
        if (ui_open->integer) {
            menu = UI_FindMenu("main");
        }
        break;
    case UIMENU_MAIN:
        menu = UI_FindMenu("main");
        break;
    case UIMENU_GAME:
        menu = UI_FindMenu("game");
        if (!menu) {
            menu = UI_FindMenu("main");
        }
        break;
    case UIMENU_NONE:
        break;
    default:
        Q_assert(!"bad menu");
    }

    UI_PushMenu(menu);
}

//=============================================================================

/*
=================
UI_FormatColumns
=================
*/
void *UI_FormatColumns(int extrasize, ...)
{
    va_list argptr;
    char *buffer, *p;
    int i, j;
    size_t total = 0;
    char *strings[MAX_COLUMNS];
    size_t lengths[MAX_COLUMNS];

    va_start(argptr, extrasize);
    for (i = 0; i < MAX_COLUMNS; i++) {
        if ((p = va_arg(argptr, char *)) == NULL) {
            break;
        }
        strings[i] = p;
        total += lengths[i] = strlen(p) + 1;
    }
    va_end(argptr);

    buffer = UI_Malloc(extrasize + total + 1);
    p = buffer + extrasize;
    for (j = 0; j < i; j++) {
        memcpy(p, strings[j], lengths[j]);
        p += lengths[j];
    }
    *p = 0;

    return buffer;
}

char *UI_GetColumn(char *s, int n)
{
    int i;

    for (i = 0; i < n && *s; i++) {
        s += strlen(s) + 1;
    }

    return s;
}

/*
=================
UI_CursorInRect
=================
*/
bool UI_CursorInRect(const vrect_t *rect)
{
    if (uis.mouseCoords[0] < rect->x) {
        return false;
    }
    if (uis.mouseCoords[0] >= rect->x + rect->width) {
        return false;
    }
    if (uis.mouseCoords[1] < rect->y) {
        return false;
    }
    if (uis.mouseCoords[1] >= rect->y + rect->height) {
        return false;
    }
    return true;
}

// nb: all UI strings are drawn at full alpha
void UI_DrawString(int x, int y, int flags, color_t color, const char *string)
{
    if ((flags & UI_ALTCOLOR) && Com_GameIsBlendo()) {
        flags &= ~UI_ALTCOLOR;
        color = COLOR_RGB(219, 180, 98);
    }
    if ((flags & UI_CENTER) == UI_CENTER) {
        x -= strlen(string) * CONCHAR_WIDTH / 2;
    } else if (flags & UI_RIGHT) {
        x -= strlen(string) * CONCHAR_WIDTH;
    }

    R_DrawString(x, y, flags, MAX_STRING_CHARS, string, COLOR_SETA_U8(color, 255), uis.fontHandle);
}

// nb: all UI chars are drawn at full alpha
void UI_DrawChar(int x, int y, int flags, color_t color, int ch)
{
    R_DrawChar(x, y, flags, ch, COLOR_SETA_U8(color, 255), uis.fontHandle);
}

void UI_StringDimensions(vrect_t *rc, int flags, const char *string)
{
    rc->height = CONCHAR_HEIGHT;
    rc->width = CONCHAR_WIDTH * strlen(string);

    if ((flags & UI_CENTER) == UI_CENTER) {
        rc->x -= rc->width / 2;
    } else if (flags & UI_RIGHT) {
        rc->x -= rc->width;
    }
}

void UI_DrawRect8(const vrect_t *rc, int border, int c)
{
    R_DrawFill8(rc->x, rc->y, border, rc->height, c);   // left
    R_DrawFill8(rc->x + rc->width - border, rc->y, border, rc->height, c);   // right
    R_DrawFill8(rc->x + border, rc->y, rc->width - border * 2, border, c);   // top
    R_DrawFill8(rc->x + border, rc->y + rc->height - border, rc->width - border * 2, border, c);   // bottom
}

//=============================================================================
/* Menu Subsystem */

/*
=================
UI_DoHitTest
=================
*/
bool UI_DoHitTest(void)
{
    menuCommon_t *item;

    if (!uis.activeMenu) {
        return false;
    }

    if (uis.mouseTracker) {
        item = uis.mouseTracker;
    } else {
        if (!(item = Menu_HitTest(uis.activeMenu))) {
            return false;
        }
    }

    if (!UI_IsItemSelectable(item)) {
        return false;
    }

    Menu_MouseMove(item);

    if (item->flags & QMF_HASFOCUS) {
        return false;
    }

    Menu_SetFocus(item);

    return true;
}

/*
=================
UI_MouseEvent
=================
*/
void UI_MouseEvent(int x, int y)
{
    if (r_config.width < 1 || r_config.height < 1) {
        return;
    }

    x -= r_config.crop_x;
    y -= r_config.crop_y;

    if (Com_GameIsUfoAI()) {
        static int ufo_last_x = -1;
        static int ufo_last_y = -1;
        int rel_x = (ufo_last_x >= 0) ? (x - ufo_last_x) : 0;
        int rel_y = (ufo_last_y >= 0) ? (y - ufo_last_y) : 0;
        ufo_last_x = x;
        ufo_last_y = y;
        if (!(Key_GetDest() & KEY_CONSOLE)) {
            UFOAI_MouseMove(x, y, rel_x, rel_y);
        } else {
            Con_MouseMoveEvent(x, y);
        }
        return;
    }

    if (Com_GameIsQ1() && Key_GetDest() == KEY_GAME && Q1_CSQC_IsActive()) {
        Q1_CSQC_InputEvent(Q1_IE_MOUSEABS, (float)x, (float)y, 0);
    }

    SCR_DemoBar_MouseMove(x, y);

    uis.mouseInWindow = IN_PointerInBounds(x, y, r_config.width, r_config.height);
    if (Key_GetDest() & KEY_CONSOLE) {
        Con_MouseMoveEvent(x, y);
        return;
    }
    if (UI_Modern_IsActive()) {
        UI_Modern_MouseEvent(x, y);
        return;
    }

    if (ui_mouse && !ui_mouse->integer) {
        uis.mouseCoords[0] = -1;
        uis.mouseCoords[1] = -1;
        return;
    }

    if (Com_GameUsesQ1Runtime()) {
        if (Q1_Menu_IsOpen()) {
            Q1_Menu_MouseEvent(x, y);
        }
        return;
    }

    uis.mouseCoords[0] = Q_rint(x * uis.scale);
    uis.mouseCoords[1] = Q_rint(y * uis.scale);

    if (uis.mouseTracker || uis.mouseInWindow) {
        UI_DoHitTest();
    }
}

void UI_MouseEnter(void)
{
    uis.mouseInWindow = true;
    UI_Modern_MouseEnter();
}

void UI_MouseLeave(void)
{
    uis.mouseInWindow = false;
    Con_MouseLeaveEvent();
    UI_Modern_MouseLeave();
    if (!uis.mouseTracker) {
        uis.mouseCoords[0] = -1;
        uis.mouseCoords[1] = -1;
    }
}

static void UI_DrawClassicDisplayConfirm(void)
{
    const settings_tx_t *tx = Presets_GetDisplayTx();
    if (!tx || !tx->awaiting_confirm)
        return;

    uint32_t rem = SettingsTx_RemainingSeconds(tx, Sys_Microseconds() / 1000ULL);
    int box_w = 344;
    int box_h = 68;
    int bx = (uis.width - box_w) / 2;
    int by = (uis.height - box_h) / 2;

    R_DrawFill32(bx - 2, by - 2, box_w + 4, box_h + 4, COLOR_RGBA(245, 158, 11, 220));
    R_DrawFill32(bx, by, box_w, box_h, COLOR_RGBA(12, 18, 26, 240));
    UI_DrawString(uis.width / 2, by + 10, UI_CENTER | UI_ALTCOLOR,
                  COLOR_WHITE, "KEEP DISPLAY CHANGES?");
    UI_DrawString(uis.width / 2, by + 26, UI_CENTER,
                  COLOR_WHITE, va("Reverting automatically in %u second%s...", rem, rem == 1 ? "" : "s"));
    UI_DrawString(uis.width / 2, by + 46, UI_CENTER | UI_ALTCOLOR,
                  COLOR_WHITE, "[Y / ENTER] Keep    [N / ESC] Revert");
}

/*
=================
UI_Draw
=================
*/
void UI_Draw(unsigned realtime)
{
    int i;

    uis.realtime = realtime;

    if (Com_GameIsUfoAI()) {
        return;
    }

    if (UI_Modern_IsActive()) {
        if (Key_GetDest() & KEY_MENU) {
            UI_Modern_Draw(realtime);
        }
        return;
    }

    if (Com_GameUsesQ1Runtime()) {
        Q1_Menu_Draw();
        return;
    }

    const settings_tx_t *tx = Presets_GetDisplayTx();
    bool confirm_active = (tx && tx->awaiting_confirm);

    if (!(Key_GetDest() & KEY_MENU)) {
        if (confirm_active) {
            R_SetScale(uis.scale);
            UI_DrawClassicDisplayConfirm();
            R_SetScale(1.0f);
        }
        return;
    }

    if (!uis.activeMenu) {
        if (confirm_active) {
            R_SetScale(uis.scale);
            UI_DrawClassicDisplayConfirm();
            R_SetScale(1.0f);
        } else if (uis.menuDepth == 0) {
            Key_SetDest(Key_GetDest() & ~KEY_MENU);
        }
        return;
    }

    R_SetScale(uis.scale);

    if (1) {
        // draw top menu
        if (uis.activeMenu->draw) {
            uis.activeMenu->draw(uis.activeMenu);
        } else {
            Menu_Draw(uis.activeMenu);
        }
    } else {
        // draw all layers
        for (i = 0; i < uis.menuDepth; i++) {
            if (uis.layers[i]->draw) {
                uis.layers[i]->draw(uis.layers[i]);
            } else {
                Menu_Draw(uis.layers[i]);
            }
        }
    }

    if (confirm_active) {
        UI_DrawClassicDisplayConfirm();
    }

    // draw custom cursor in fullscreen mode while pointer is inside the window
    if ((r_config.flags & QVF_FULLSCREEN) && uis.mouseInWindow &&
        (!ui_mouse || ui_mouse->integer)) {
        R_DrawPic(uis.mouseCoords[0] - uis.cursorWidth / 2,
                  uis.mouseCoords[1] - uis.cursorHeight / 2,
                  COLOR_WHITE, uis.cursorHandle);
    }

    if (ui_debug->integer) {
        UI_DrawString(uis.width - 4, 4, UI_RIGHT,
                      COLOR_WHITE, va("%3i %3i", uis.mouseCoords[0], uis.mouseCoords[1]));
    }

    // delay playing the enter sound until after the
    // menu has been drawn, to avoid delay while
    // caching images
    if (uis.entersound) {
        uis.entersound = false;
        S_StartLocalSound("misc/menu1.wav");
    }

    R_SetScale(1.0f);
}

void UI_StartSound(menuSound_t sound)
{
    switch (sound) {
    case QMS_IN:
        S_StartLocalSound("misc/menu1.wav");
        break;
    case QMS_MOVE:
        S_StartLocalSound("misc/menu2.wav");
        break;
    case QMS_OUT:
        S_StartLocalSound("misc/menu3.wav");
        break;
    case QMS_BEEP:
        S_StartLocalSound("misc/talk1.wav");
        break;
    default:
        break;
    }
}

/*
=================
UI_KeyEvent
=================
*/
void UI_KeyEvent(int key, bool down)
{
    menuSound_t sound;

    if (UI_Modern_IsActive()) {
        UI_Modern_KeyEvent(key, down);
        return;
    }

    if (Com_GameUsesQ1Runtime()) {
        Q1_Menu_KeyEvent(key, down);
        return;
    }

    const settings_tx_t *tx = Presets_GetDisplayTx();
    if (tx && tx->awaiting_confirm) {
        if (!down)
            return;
        if (key == K_ENTER || key == K_KP_ENTER || key == 'y' || key == 'Y') {
            Presets_ConfirmDisplayChanges();
            if (!uis.activeMenu && uis.menuDepth == 0) {
                Key_SetDest(Key_GetDest() & ~KEY_MENU);
            }
            UI_StartSound(QMS_IN);
        } else if (key == K_ESCAPE || key == 'n' || key == 'N') {
            Presets_RevertDisplayChanges();
            if (uis.activeMenu) {
                Menu_Push(uis.activeMenu);
                Menu_RefreshDisplays(uis.activeMenu);
            } else if (uis.menuDepth == 0) {
                Key_SetDest(Key_GetDest() & ~KEY_MENU);
            }
            UI_StartSound(QMS_OUT);
        }
        return;
    }

    if (!uis.activeMenu) {
        return;
    }

    if (!down) {
        if (key == K_MOUSE1) {
            uis.mouseTracker = NULL;
        }
        return;
    }

    if (Com_GameIsBlendo() && !strcmp(uis.activeMenu->name, "quit")) {
        if (key == 'y' || key == 'Y') {
            Cbuf_AddText(&cmd_buffer, "quit\n");
            return;
        }
        if (key == 'n' || key == 'N') key = K_ESCAPE;
    }
    sound = Menu_Keydown(uis.activeMenu, key);

    UI_StartSound(sound);
}

/*
=================
UI_CharEvent
=================
*/
void UI_CharEvent(int key)
{
    menuCommon_t *item;
    menuSound_t sound;

    if (UI_Modern_IsActive()) {
        UI_Modern_CharEvent(key);
        return;
    }

    if (Com_GameUsesQ1Runtime()) {
        Q1_Menu_CharEvent(key);
        return;
    }

    if (!uis.activeMenu) {
        return;
    }

    if (uis.activeMenu->char_event &&
        (sound = uis.activeMenu->char_event(uis.activeMenu, key)) != QMS_NOTHANDLED) {
        UI_StartSound(sound);
        return;
    }

    if ((item = Menu_ItemAtCursor(uis.activeMenu)) == NULL ||
        (sound = Menu_CharEvent(item, key)) == QMS_NOTHANDLED) {
        return;
    }

    UI_StartSound(sound);
}

static void UI_Menu_g(genctx_t *ctx)
{
    menuFrameWork_t *menu;

    UI_EnsureClassicLoaded();

    LIST_FOR_EACH(menuFrameWork_t, menu, &ui_menus, entry)
        Prompt_AddMatch(ctx, menu->name);
}

static void UI_PushMenu_c(genctx_t *ctx, int argnum)
{
    if (argnum == 1) {
        UI_Menu_g(ctx);
    }
}

static void UI_PushMenu_f(void)
{
    menuFrameWork_t *menu;
    char *s;

    if (Cmd_Argc() < 2) {
        Com_Printf("Usage: %s <menu>\n", Cmd_Argv(0));
        return;
    }
    s = Cmd_Argv(1);
    menu = UI_FindMenu(s);
    if (menu) {
        UI_PushMenu(menu);
    } else {
        Com_Printf("No such menu: %s\n", s);
    }
}

static void UI_PopMenu_f(void)
{
    if (uis.activeMenu) {
        UI_PopMenu();
    }
}


static void UI_OpenNamedMenu(const char *name)
{
    menuFrameWork_t *menu = UI_FindMenu(name);
    if (menu)
        UI_PushMenu(menu);
}

static void UI_OpenModernOrClassic(const char *modern_screen, const char *classic_name)
{
    if (UI_Modern_Enabled() && modern_screen && UI_Modern_OpenScreen(modern_screen)) {
        Key_SetDest((Key_GetDest() & ~KEY_CONSOLE) | KEY_MENU);
        Con_Close(true);
        return;
    }
    UI_OpenNamedMenu(classic_name);
}

static void UI_MenuMain_f(void)     { UI_OpenModernOrClassic("title", "main"); }
static void UI_MenuGame_f(void)
{
    if (UI_Modern_Enabled() && UI_Modern_OpenScreen("campaigns")) {
        Key_SetDest((Key_GetDest() & ~KEY_CONSOLE) | KEY_MENU);
        Con_Close(true);
        return;
    }
    UI_OpenNamedMenu(UI_FindMenu("singleplayer") ? "singleplayer" : "game");
}
static void UI_MenuLoadGame_f(void) { UI_OpenModernOrClassic(Com_GameIsBlendo() ? "loadgame" : "saves", "loadgame"); }
static void UI_MenuSaveGame_f(void)
{
    if (Com_GameIsBlendo() && !CareerInGame()) return;
    UI_OpenModernOrClassic(Com_GameIsBlendo() ? "savegame" : "saves", "savegame");
}
static void UI_MenuOptions_f(void)  { UI_OpenModernOrClassic(Com_GameIsBlendo() ? "options" : "settings", "options"); }
static void UI_MenuVideo_f(void)    { UI_OpenModernOrClassic(Com_GameIsBlendo() ? "video" : "settings", "video"); }
static void UI_MenuQuit_f(void)
{
    if (Com_GameIsBlendo()) UI_OpenModernOrClassic("quit", "quit");
    else Cbuf_AddText(&cmd_buffer, "quit\n");
}

static void UI_CareerMenu_f(void)
{
    const char *page = Cmd_Argv(0) + strlen("menu_");
    UI_OpenModernOrClassic(page, page);
}

static const cmdreg_t c_career[] = {
    { "menu_credits", UI_CareerMenu_f },
    { "menu_sound", UI_CareerMenu_f },
    { "menu_controls", UI_CareerMenu_f },
    { "menu_keys", UI_CareerMenu_f },
    { NULL }
};

static const cmdreg_t c_ui[] = {
    { "forcemenuoff", UI_ForceMenuOff },
    { "pushmenu", UI_PushMenu_f, UI_PushMenu_c },
    { "popmenu", UI_PopMenu_f },
    { "menu_main", UI_MenuMain_f },
    { "menu_game", UI_MenuGame_f },
    { "menu_loadgame", UI_MenuLoadGame_f },
    { "menu_savegame", UI_MenuSaveGame_f },
    { "menu_options", UI_MenuOptions_f },
    { "menu_video", UI_MenuVideo_f },
    { "menu_quit", UI_MenuQuit_f },

    { NULL, NULL }
};

static void ui_scale_changed(cvar_t *self)
{
    UI_Resize();
}

void UI_ModeChanged(void)
{
    ui_scale = Cvar_Get("ui_scale", "0", 0);
    ui_scale->changed = ui_scale_changed;
    UI_Resize();
    UI_Modern_ModeChanged();
}

void UI_OnDisplaysChanged(void)
{
    for (int i = 0; i < uis.menuDepth; i++) {
        Menu_RefreshDisplays(uis.layers[i]);
    }
    UI_Modern_OnDisplaysChanged();
}

static void UI_FreeMenus(void)
{
    menuFrameWork_t *menu, *next;

    LIST_FOR_EACH_SAFE(menuFrameWork_t, menu, next, &ui_menus, entry) {
        if (menu->free) {
            menu->free(menu);
        }
    }
    List_Init(&ui_menus);
}


/*
=================
UI_Init
=================
*/
void UI_Init(void)
{
    if (Com_GameIsUfoAI()) {
        ui_debug = Cvar_Get("ui_debug", "0", 0);
        ui_open = Cvar_Get("ui_open", "0", 0);
        uis.initialized = true;
        return;
    }

    if (Com_GameUsesQ1Runtime()) {
        ui_debug = Cvar_Get("ui_debug", "0", 0);
        ui_open = Cvar_Get("ui_open", "0", 0);
        ui_mouse = Cvar_Get("ui_mouse", "1", CVAR_ARCHIVE);
        UI_Modern_Init();
        UI_ModeChanged();
        uis.initialized = true;
        return;
    }

    Cmd_Register(c_ui);
    if (Com_GameIsBlendo()) Cmd_Register(c_career);

    ui_debug = Cvar_Get("ui_debug", "0", 0);
    ui_open = Cvar_Get("ui_open", "0", 0);
    ui_mouse = Cvar_Get("ui_mouse", "1", CVAR_ARCHIVE);

    UI_Modern_Init();
    UI_ModeChanged();

    if (Com_GameIsSoF()) {
        uis.fontHandle = R_RegisterImage("/pics/console/conchars.m32", IT_FONT, IF_PERMANENT | IF_OPTIONAL);
        if (!uis.fontHandle) {
            uis.fontHandle = R_RegisterFont("/fonts/default.tga");
        }
        uis.cursorHandle = 0;
        uis.cursorWidth = 0;
        uis.cursorHeight = 0;
        memset(uis.bitmapCursors, 0, sizeof(uis.bitmapCursors));
    } else {
        if (Com_GameIsBlendo()) {
            uis.fontHandle = R_RegisterFont("/fonts/default.tga");
        } else if (Com_GameIsHeretic2()) {
            uis.fontHandle = R_RegisterFont("misc/conchars");
        } else if (Com_GameIsDaikatana()) {
            uis.fontHandle = R_RegisterFont("dkchars");
        }
        if (!uis.fontHandle) {
            uis.fontHandle = R_RegisterFont("conchars");
        }
        if (!uis.fontHandle) {
            uis.fontHandle = R_RegisterFont("/fonts/default.tga");
        }
        uis.cursorHandle = Com_GameIsHeretic2()
            ? R_RegisterPic("misc/dot")
            : Com_GameIsDaikatana()
            ? R_RegisterImage("crosshair/ch_center", IT_PIC, IF_PERMANENT | IF_OPTIONAL)
            : R_RegisterPic("ch1");
        R_GetPicSize(&uis.cursorWidth, &uis.cursorHeight, uis.cursorHandle);
        memset(uis.bitmapCursors, 0, sizeof(uis.bitmapCursors));
    }

    uis.color.background    = COLOR_RGBA(0,   0,   0,   255);
    uis.color.normal        = COLOR_RGBA(15,  128, 235, 100);
    uis.color.active        = COLOR_RGBA(15,  128, 235, 100);
    uis.color.selection     = COLOR_RGBA(15,  128, 235, 100);
    uis.color.disabled      = COLOR_RGBA(127, 127, 127, 255);

    strcpy(uis.weaponModel, "w_railgun.md2");

    // register mapdb command/cvars (does not parse mapdb.json until queried)
    UI_MapDB_Init();

    ui_classic_loaded = false;
    ui_classic_loading = false;
    uis.initialized = true;

    /* When modern RmlUi is active at boot, defer classic cursor pics, menu
     * scripts, and built-in classic menus until a classic menu is requested. */
    if (!UI_Modern_Enabled()) {
        UI_EnsureClassicLoaded();
    }
}

/*
=================
UI_Shutdown
=================
*/
void UI_Shutdown(void)
{
    if (!uis.initialized) {
        return;
    }
    if (Com_GameIsUfoAI()) {
        memset(&uis, 0, sizeof(uis));
        return;
    }
    if (Com_GameUsesQ1Runtime()) {
        UI_Modern_Shutdown();
        Q1_Menu_Close();
        if (ui_scale) ui_scale->changed = NULL;
        memset(&uis, 0, sizeof(uis));
        return;
    }
    UI_ForceMenuOff();
    UI_Modern_Shutdown();

    ui_scale->changed = NULL;

    PlayerModel_Free();

    UI_FreeMenus();
    ui_classic_loaded = false;
    ui_classic_loading = false;

    Cmd_Deregister(c_ui);
    if (Com_GameIsBlendo()) Cmd_Deregister(c_career);

    memset(&uis, 0, sizeof(uis));

    UI_MapDB_Shutdown();

    Z_LeakTest(TAG_UI);
}
