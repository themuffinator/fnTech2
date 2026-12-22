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

//
// client.h -- Win32 client stuff
//

#pragma once

#include "shared/shared.h"
#include "common/common.h"
#include "common/cvar.h"
#include "common/files.h"
#if USE_CLIENT
#include "client/client.h"
#include "client/input.h"
#include "client/keys.h"
#include "client/ui.h"
#include "client/video.h"
#include "refresh/refresh.h"
#endif
#include "system/system.h"

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#if USE_CLIENT

#define WINDOW_CLASS_NAME   "Quake 2 Pro"

#define IDI_APP 100

#define MOUSE_BUTTONS   5

// supported in Vista or greater
#ifndef WM_MOUSEHWHEEL
#define WM_MOUSEHWHEEL  0x020E
#endif
#ifndef WM_INPUT_DEVICE_CHANGE
#define WM_INPUT_DEVICE_CHANGE 0x00FE
#endif
#ifndef GIDC_REMOVAL
#define GIDC_REMOVAL    2
#endif
#ifndef RIDEV_DEVNOTIFY
#define RIDEV_DEVNOTIFY 0x00002000
#endif
#ifndef RI_MOUSE_HWHEEL
#define RI_MOUSE_HWHEEL 0x0800
#endif
#ifndef WM_UNICHAR
#define WM_UNICHAR      0x0109
#endif
#ifndef UNICODE_NOCHAR
#define UNICODE_NOCHAR  0xFFFF
#endif

#ifndef WM_DPICHANGED
#define WM_DPICHANGED   0x02E0
#endif

#ifndef USER_DEFAULT_SCREEN_DPI
#define USER_DEFAULT_SCREEN_DPI 96
#endif

#ifndef __LPCGUID_DEFINED__
#define __LPCGUID_DEFINED__
typedef const GUID *LPCGUID;
#endif

// MinGW-w64 doesn't define these...
#ifndef DM_GRAYSCALE
#define DM_GRAYSCALE    1
#endif
#ifndef DM_INTERLACED
#define DM_INTERLACED   2
#endif

#define WIN_TIMER_TOPMOST   1
#define WIN_TIMER_GAMMA     2

typedef struct {
    HWND    wnd;
    HDC     dc;
    ATOM    window_class;

    DEVMODE  dm;

    DWORD   lastMsgTime;
    HHOOK   kbdHook;

    vidFlags_t flags;

    SHORT   gamma_cust[3][256];
    SHORT   gamma_orig[3][256];
    char    gamma_device[CCHDEVICENAME];
    bool    gamma_baseline_valid;
    bool    gamma_applied;

    char    fullscreen_device[CCHDEVICENAME];
    bool    exclusive_fullscreen;

    HICON   icon_big;
    HICON   icon_small;

    // x and y specify position of non-client area on the screen
    // width and height specify size of client area
    vrect_t rc;

    // rectangle of client area in screen coordinates
    RECT    screen_rc;

    // center of client area in screen coordinates
    int     center_x, center_y;

    bool    alttab_disabled;
    bool    screensaver_inhibited;
    bool    headless;
    bool    in_sizemove;
    bool    display_topology_dirty;
    active_t active;

    enum {
        MODE_SIZE       = BIT(0),
        MODE_POS        = BIT(1),
        MODE_STYLE      = BIT(2),
        MODE_REPOSITION = BIT(3),
        MODE_RECOVER    = BIT(4),
    } mode_changed;

    struct {
        bool                initialized;
        bool                grabbed;
        bool                raw_registered;
        bool                raw_no_legacy;
        bool                cursor_hidden;
        bool                temp_capture;
        bool                in_window;
        bool                tracking_leave;
        bool                outside_capture;
        bool                has_last_abs;
        LONG                last_abs_x;
        LONG                last_abs_y;
        int                 mx, my;
        int                 wheel_v_rem;
        int                 wheel_h_rem;
        in_pointer_mode_t   mode;
        in_utf16_decoder_t  utf16;
        BYTE                dbcs_lead;
    } mouse;

    UINT (WINAPI *GetDpiForWindow)(HWND hwnd);
    BOOL (WINAPI *AdjustWindowRectExForDpi)(LPRECT lpRect, DWORD dwStyle, BOOL bMenu, DWORD dwExStyle, UINT dpi);
    HRESULT (WINAPI *GetDpiForMonitor)(HMONITOR hmonitor, int dpiType, UINT *dpiX, UINT *dpiY);
    HMODULE shcore_module;
} win_state_t;

extern win_state_t      win;

bool Win_Init(void);
void Win_Shutdown(void);
void Win_FatalShutdown(void);
char *Win_GetModeList(void);
int  Win_GetDisplays(vid_display_info_t *out, int max_displays);
int  Win_GetDpiScale(void);
float Win_GetDpiScaleFloat(void);
void Win_SetMode(void);
void Win_Minimize(void);
void Win_UpdateGamma(const byte *table);
void Win_UpdateIcon(void);
void Win_SetScreenSaverInhibit(bool inhibit);
void Win_FlashWindow(bool urgent);
void Win_CenterWindow(void);
void Win_SetMaximized(bool maximized);
bool Win_IsMaximized(void);
bool Win_GetWindowHdrState(bool *hdr_enabled, float *sdr_white_nits, float *hdr_headroom);
void Win_PumpEvents(void);
char *Win_GetClipboardData(void);
void Win_SetClipboardData(const char *data);
bool Win_InitMouse(void);
void Win_ShutdownMouse(void);
void Win_GrabMouse(bool grab);
void Win_ApplyPointerMode(const in_pointer_mode_t *mode);
void Win_SetTextInput(bool active);
const char *Win_GetMouseMode(void);
void Win_WarpMouse(int x, int y);
bool Win_GetMouseMotion(int *dx, int *dy);
bool Win_IsHeadless(void);

#endif // USE_CLIENT

extern HINSTANCE                    hGlobalInstance;

#if USE_DBGHELP
void Sys_InstallExceptionFilter(void);
#endif
