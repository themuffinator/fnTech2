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

#pragma once

#include <stdbool.h>
#include "client/ui.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    FNTECH2_HUD_LAYOUT_SPLIT = 0,
    FNTECH2_HUD_LAYOUT_CENTERED = 1,
    FNTECH2_HUD_LAYOUT_COMPACT = 2,
    FNTECH2_HUD_LAYOUT_COMPETITIVE = 3,
    FNTECH2_HUD_LAYOUT_MINIMAL = 4,
} fntech2_hud_layout_kind_t;

/*
 * Spatial occupancy exported by the active retained HUD each frame (in logical
 * HUD coordinates scaled by scr.hud_scale) so engine 2D overlays (weapon bars,
 * killfeed, lagometer, showkeys, chat HUD, match stats, practice timers, caster
 * HUD, console notify) arrange around the HUD with zero overdraw or clipping.
 */
typedef struct {
    bool    modern_hud_active;
    bool    modern_owns_telemetry;
    bool    modern_owns_net_pill;
    bool    modern_owns_chat;
    bool    modern_owns_notify;
    int     layout_mode;        /* fntech2_hud_layout_kind_t */
    int     top_left_h;
    int     top_right_h;
    int     bottom_left_h;
    int     bottom_left_w;
    int     bottom_center_h;
    int     bottom_right_h;
    int     bottom_right_w;
    int     safe_pad_x;
    int     safe_pad_y;
    int     demo_bar_h;
} fntech2_hud_clearance_t;

#if USE_RMLUI
void UI_Modern_Init(void);
void UI_Modern_Shutdown(void);
void UI_Modern_ModeChanged(void);
void UI_Modern_OnDisplaysChanged(void);
bool UI_Modern_Enabled(void);
bool UI_Modern_IsActive(void);
bool UI_Modern_IsTransparent(void);
bool UI_Modern_OpenMenu(uiMenu_t menu);
bool UI_Modern_OpenScreen(const char *screen_name);
void UI_Modern_ForceMenuOff(void);
void UI_Modern_Frame(int msec);
void UI_Modern_Draw(unsigned realtime);
bool UI_Modern_DrawHud(unsigned realtime);
bool UI_Modern_HudActive(void);
bool UI_Modern_HudOwnsChat(void);
void UI_Modern_GetHudClearance(fntech2_hud_clearance_t *out);
bool UI_Modern_KeyEvent(int key, bool down);
bool UI_Modern_CharEvent(int ch);
bool UI_Modern_MouseEvent(int x, int y);
void UI_Modern_MouseEnter(void);
void UI_Modern_MouseLeave(void);
void UI_Modern_StatusEvent(const serverStatus_t *status);
void UI_Modern_ErrorEvent(const netadr_t *from);

/* Retained in-game console & on-screen keyboard integration */
bool UI_Modern_ConsoleDraw(unsigned realtime);
bool UI_Modern_ConsoleKeyEvent(int key, bool down);
bool UI_Modern_ConsoleCharEvent(int ch);
bool UI_Modern_ConsoleMouseMove(int x, int y);
void UI_Modern_ConsoleMouseLeave(void);
bool UI_Modern_ConsoleHandleEscape(void);
bool UI_Modern_ConsoleIsActive(void);
void UI_Modern_ConsoleOnOpenStateChanged(bool open);
void UI_Modern_ConsolePointerTest(int x, int y, bool has_drag, int end_x, int end_y);
void UI_Modern_ConsoleReport(void);
bool UI_Modern_OwnsPointer(void);
void UI_Modern_DrawOverlays(void);
bool UI_Modern_OskIsActive(void);
bool UI_Modern_OskServingConsole(void);
bool UI_Modern_OskKeyEvent(int key, bool down);
#else
static inline void UI_Modern_Init(void) {}
static inline void UI_Modern_Shutdown(void) {}
static inline void UI_Modern_ModeChanged(void) {}
static inline void UI_Modern_OnDisplaysChanged(void) {}
static inline bool UI_Modern_Enabled(void) { return false; }
static inline bool UI_Modern_IsActive(void) { return false; }
static inline bool UI_Modern_IsTransparent(void) { return true; }
static inline bool UI_Modern_OpenMenu(uiMenu_t menu) { (void)menu; return false; }
static inline bool UI_Modern_OpenScreen(const char *screen_name) { (void)screen_name; return false; }
static inline void UI_Modern_ForceMenuOff(void) {}
static inline void UI_Modern_Frame(int msec) { (void)msec; }
static inline void UI_Modern_Draw(unsigned realtime) { (void)realtime; }
static inline bool UI_Modern_DrawHud(unsigned realtime) { (void)realtime; return false; }
static inline bool UI_Modern_HudActive(void) { return false; }
static inline bool UI_Modern_HudOwnsChat(void) { return false; }
static inline void UI_Modern_GetHudClearance(fntech2_hud_clearance_t *out) {
    if (out) {
        out->modern_hud_active = false;
        out->modern_owns_telemetry = false;
        out->modern_owns_net_pill = false;
        out->modern_owns_chat = false;
        out->modern_owns_notify = false;
        out->layout_mode = FNTECH2_HUD_LAYOUT_SPLIT;
        out->top_left_h = 0;
        out->top_right_h = 0;
        out->bottom_left_h = 0;
        out->bottom_left_w = 0;
        out->bottom_center_h = 0;
        out->bottom_right_h = 0;
        out->bottom_right_w = 0;
        out->safe_pad_x = 0;
        out->safe_pad_y = 0;
        out->demo_bar_h = 0;
    }
}
static inline bool UI_Modern_KeyEvent(int key, bool down) { (void)key; (void)down; return false; }
static inline bool UI_Modern_CharEvent(int ch) { (void)ch; return false; }
static inline bool UI_Modern_MouseEvent(int x, int y) { (void)x; (void)y; return false; }
static inline void UI_Modern_MouseEnter(void) {}
static inline void UI_Modern_MouseLeave(void) {}
static inline void UI_Modern_StatusEvent(const serverStatus_t *status) { (void)status; }
static inline void UI_Modern_ErrorEvent(const netadr_t *from) { (void)from; }

static inline bool UI_Modern_ConsoleDraw(unsigned realtime) { (void)realtime; return false; }
static inline bool UI_Modern_ConsoleKeyEvent(int key, bool down) { (void)key; (void)down; return false; }
static inline bool UI_Modern_ConsoleCharEvent(int ch) { (void)ch; return false; }
static inline bool UI_Modern_ConsoleMouseMove(int x, int y) { (void)x; (void)y; return false; }
static inline void UI_Modern_ConsoleMouseLeave(void) {}
static inline bool UI_Modern_ConsoleHandleEscape(void) { return false; }
static inline bool UI_Modern_ConsoleIsActive(void) { return false; }
static inline void UI_Modern_ConsoleOnOpenStateChanged(bool open) { (void)open; }
static inline void UI_Modern_ConsolePointerTest(int x, int y, bool has_drag, int end_x, int end_y) {
    (void)x; (void)y; (void)has_drag; (void)end_x; (void)end_y;
}
static inline void UI_Modern_ConsoleReport(void) {}
static inline bool UI_Modern_OwnsPointer(void) { return false; }
static inline void UI_Modern_DrawOverlays(void) {}
static inline bool UI_Modern_OskIsActive(void) { return false; }
static inline bool UI_Modern_OskServingConsole(void) { return false; }
static inline bool UI_Modern_OskKeyEvent(int key, bool down) { (void)key; (void)down; return false; }
#endif

#ifdef __cplusplus
}
#endif
