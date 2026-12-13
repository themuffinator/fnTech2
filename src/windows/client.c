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

#include "client.h"
#include <hidusage.h>

win_state_t     win;

static cvar_t   *vid_flip_on_switch;
static cvar_t   *vid_hwgamma;
static cvar_t   *win_noalttab;
static cvar_t   *win_disablewinkey;
static cvar_t   *win_noresize;
static cvar_t   *win_notitle;
static cvar_t   *win_alwaysontop;
static cvar_t   *win_noborder;

/*
===============================================================================

COMMON WIN32 VIDEO RELATED ROUTINES

===============================================================================
*/

static void Win_SetPosition(void)
{
    RECT            r;
    LONG            style;
    int             x, y, w, h;
    HWND            after;

    // get previous window style
    style = GetWindowLong(win.wnd, GWL_STYLE);
    style &= ~(WS_OVERLAPPEDWINDOW | WS_POPUP | WS_DLGFRAME);

    // set new style bits
    if (win.flags & QVF_FULLSCREEN) {
        after = HWND_TOPMOST;
        style |= WS_POPUP;
    } else {
        if (win_alwaysontop->integer) {
            after = HWND_TOPMOST;
        } else {
            after = HWND_NOTOPMOST;
        }
        style |= WS_OVERLAPPED;
        if (win_noborder->integer) {
            style |= WS_POPUP | WS_MINIMIZEBOX | WS_MAXIMIZEBOX; // allow minimize and maximize hotkeys.
        } else if (win_notitle->integer) {
            if (win_noresize->integer) {
                style |= WS_DLGFRAME;
            } else {
                style |= WS_THICKFRAME;
            }
        } else {
            style |= WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_MAXIMIZEBOX;
            if (!win_noresize->integer) {
                style |= WS_THICKFRAME;
            }
        }
    }

    // adjust for non-client area
    r.left = 0;
    r.top = 0;
    r.right = win.rc.width;
    r.bottom = win.rc.height;

    AdjustWindowRect(&r, style, FALSE);

    // figure out position
    x = win.rc.x;
    y = win.rc.y;
    w = r.right - r.left;
    h = r.bottom - r.top;

    // clip to monitor work area
    if (!(win.flags & QVF_FULLSCREEN)) {
        OffsetRect(&r, x, y);
        MONITORINFO mi = { .cbSize = sizeof(mi) };
        if (GetMonitorInfoA(MonitorFromRect(&r, MONITOR_DEFAULTTONEAREST), &mi)) {
            x = max(mi.rcWork.left, min(mi.rcWork.right  - w, x));
            y = max(mi.rcWork.top,  min(mi.rcWork.bottom - h, y));
        }
    }

    // set new window style and position
    SetWindowLong(win.wnd, GWL_STYLE, style);
    if (Com_IsHeadless()) {
        SetWindowPos(win.wnd, HWND_BOTTOM, x, y, w, h,
                     SWP_FRAMECHANGED | SWP_NOACTIVATE | SWP_NOZORDER);
        return;
    }
    SetWindowPos(win.wnd, after, x, y, w, h, SWP_FRAMECHANGED | SWP_SHOWWINDOW);
    UpdateWindow(win.wnd);
    SetForegroundWindow(win.wnd);
    SetFocus(win.wnd);

    if (win.mouse.mode.relative_motion && win.mouse.mode.confine_to_window) {
        ClipCursor(&win.screen_rc);
    }
}

/*
============
Win_ModeChanged
============
*/
static void Win_ModeChanged(void)
{
    R_ModeChanged(win.rc.width, win.rc.height, win.flags);
    SCR_ModeChanged();
}

static int modecmp(const void *p1, const void *p2)
{
    const DEVMODE *dm1 = (const DEVMODE *)p1;
    const DEVMODE *dm2 = (const DEVMODE *)p2;
    DWORD size1 = dm1->dmPelsWidth * dm1->dmPelsHeight;
    DWORD size2 = dm2->dmPelsWidth * dm2->dmPelsHeight;

    // sort from highest resolution to lowest
    if (size1 < size2)
        return 1;
    if (size1 > size2)
        return -1;

    // sort from highest frequency to lowest
    if (dm1->dmDisplayFrequency < dm2->dmDisplayFrequency)
        return 1;
    if (dm1->dmDisplayFrequency > dm2->dmDisplayFrequency)
        return -1;

    return 0;
}

static bool mode_is_sane(const DEVMODE *dm)
{
    // should have all these flags set
    if (~dm->dmFields & (DM_BITSPERPEL | DM_PELSWIDTH | DM_PELSHEIGHT | DM_DISPLAYFLAGS | DM_DISPLAYFREQUENCY))
        return false;

    // grayscale and interlaced modes are not supported
    if (dm->dmDisplayFlags & (DM_GRAYSCALE | DM_INTERLACED))
        return false;

    // according to MSDN, frequency can be 0 or 1 for some weird hardware
    if (dm->dmDisplayFrequency == 0 || dm->dmDisplayFrequency == 1)
        return false;

    return true;
}

static bool modes_are_equal(const DEVMODE *base, const DEVMODE *compare)
{
    if (!mode_is_sane(base))
        return false;

    if ((compare->dmFields & DM_PELSWIDTH) && base->dmPelsWidth != compare->dmPelsWidth)
        return false;

    if ((compare->dmFields & DM_PELSHEIGHT) && base->dmPelsHeight != compare->dmPelsHeight)
        return false;

    if ((compare->dmFields & DM_BITSPERPEL) && base->dmBitsPerPel != compare->dmBitsPerPel)
        return false;

    if ((compare->dmFields & DM_DISPLAYFREQUENCY) && base->dmDisplayFrequency != compare->dmDisplayFrequency)
        return false;

    return true;
}

/*
============
Win_GetModeList
============
*/
char *Win_GetModeList(void)
{
    DEVMODE desktop, dm, *modes;
    int i, j, num_modes, max_modes;
    size_t size, len;
    char *buf;

    memset(&desktop, 0, sizeof(desktop));
    desktop.dmSize = sizeof(desktop);

    if (!EnumDisplaySettings(NULL, ENUM_REGISTRY_SETTINGS, &desktop))
        return Z_CopyString(VID_MODELIST);

    modes = NULL;
    num_modes = 0;
    max_modes = 0;
    for (i = 0; i < 4096; i++) {
        memset(&dm, 0, sizeof(dm));
        dm.dmSize = sizeof(dm);
        if (!EnumDisplaySettings(NULL, i, &dm))
            break;

        // sanity check
        if (!mode_is_sane(&dm))
            continue;

        // completely ignore non-desktop bit depths for now
        if (dm.dmBitsPerPel != desktop.dmBitsPerPel)
            continue;

        // skip duplicate modes
        for (j = 0; j < num_modes; j++)
            if (modes_are_equal(&modes[j], &dm))
                break;
        if (j != num_modes)
            continue;

        if (num_modes == max_modes) {
            max_modes += 32;
            modes = Z_Realloc(modes, sizeof(modes[0]) * max_modes);
        }

        modes[num_modes++] = dm;
    }

    if (!num_modes)
        return Z_CopyString(VID_MODELIST);

    qsort(modes, num_modes, sizeof(modes[0]), modecmp);

    size = 8 + num_modes * 32 + 1;
    buf = Z_Malloc(size);

    len = Q_strlcpy(buf, "desktop ", size);
    for (i = 0; i < num_modes; i++) {
        len += Q_scnprintf(buf + len, size - len, "%lux%lu@%lu ",
                           modes[i].dmPelsWidth,
                           modes[i].dmPelsHeight,
                           modes[i].dmDisplayFrequency);
    }
    buf[len - 1] = 0;

    Z_Free(modes);

    return buf;
}

// avoid doing CDS to the same fullscreen mode to reduce flickering
static bool mode_is_current(const DEVMODE *dm)
{
    DEVMODE current;

    memset(&current, 0, sizeof(current));
    current.dmSize = sizeof(current);

    if (!EnumDisplaySettings(NULL, ENUM_CURRENT_SETTINGS, &current))
        return false;

    return modes_are_equal(&current, dm);
}

static LONG set_fullscreen_mode(void)
{
    DEVMODE desktop, dm;
    LONG ret;
    int freq, depth;

    memset(&desktop, 0, sizeof(desktop));
    desktop.dmSize = sizeof(desktop);

    EnumDisplaySettings(NULL, ENUM_REGISTRY_SETTINGS, &desktop);

    // parse vid_modelist specification
    if (VID_GetFullscreen(&win.rc, &freq, &depth)) {
        Com_DPrintf("...setting fullscreen mode: %dx%d\n",
                    win.rc.width, win.rc.height);
    } else if (mode_is_sane(&desktop)) {
        win.rc.width = desktop.dmPelsWidth;
        win.rc.height = desktop.dmPelsHeight;
        Com_DPrintf("...falling back to desktop mode: %dx%d\n",
                    win.rc.width, win.rc.height);
    } else {
        Com_DPrintf("...falling back to default mode: %dx%d\n",
                    win.rc.width, win.rc.height);
    }

    memset(&dm, 0, sizeof(dm));
    dm.dmSize       = sizeof(dm);
    dm.dmPelsWidth  = win.rc.width;
    dm.dmPelsHeight = win.rc.height;
    dm.dmFields     = DM_PELSWIDTH | DM_PELSHEIGHT;

    if (freq) {
        dm.dmDisplayFrequency = freq;
        dm.dmFields |= DM_DISPLAYFREQUENCY;
        Com_DPrintf("...using display frequency of %d\n", freq);
    } else if (modes_are_equal(&desktop, &dm)) {
        dm.dmDisplayFrequency = desktop.dmDisplayFrequency;
        dm.dmFields |= DM_DISPLAYFREQUENCY;
        Com_DPrintf("...using desktop display frequency of %lu\n", desktop.dmDisplayFrequency);
    }

    if (depth) {
        dm.dmBitsPerPel = depth;
        dm.dmFields |= DM_BITSPERPEL;
        Com_DPrintf("...using bitdepth of %d\n", depth);
    } else if (mode_is_sane(&desktop)) {
        dm.dmBitsPerPel = desktop.dmBitsPerPel;
        dm.dmFields |= DM_BITSPERPEL;
        Com_DPrintf("...using desktop bitdepth of %lu\n", desktop.dmBitsPerPel);
    }

    if (mode_is_current(&dm)) {
        Com_DPrintf("...skipping CDS\n");
        ret = DISP_CHANGE_SUCCESSFUL;
    } else {
        Com_DPrintf("...calling CDS: ");
        ret = ChangeDisplaySettings(&dm, CDS_FULLSCREEN);
        if (ret != DISP_CHANGE_SUCCESSFUL) {
            Com_DPrintf("failed with error %ld\n", ret);
            return ret;
        }
        Com_DPrintf("ok\n");
    }

    win.dm = dm;
    win.flags |= QVF_FULLSCREEN;
    Win_SetPosition();
    Win_ModeChanged();
    win.mode_changed = 0;

    return ret;
}

int Win_GetDpiScale(void)
{
    if (win.GetDpiForWindow) {
        int dpi = win.GetDpiForWindow(win.wnd);
        if (dpi) {
            int scale = (dpi + USER_DEFAULT_SCREEN_DPI / 2) / USER_DEFAULT_SCREEN_DPI;
            return Q_clip(scale, 1, 10);
        }
    }
    return 1;
}

/*
============
Win_SetMode
============
*/
void Win_SetMode(void)
{
    // set full screen mode if requested (never switch display modes in headless runs)
    if (vid_fullscreen->integer > 0 && !Com_IsHeadless()) {
        LONG ret;

        ret = set_fullscreen_mode();
        switch (ret) {
        case DISP_CHANGE_SUCCESSFUL:
            return;
        case DISP_CHANGE_FAILED:
            Com_EPrintf("Display driver failed the %dx%d video mode.\n", win.rc.width, win.rc.height);
            break;
        case DISP_CHANGE_BADMODE:
            Com_EPrintf("Video mode %dx%d is not supported.\n", win.rc.width, win.rc.height);
            break;
        default:
            Com_EPrintf("Video mode %dx%d failed with error %ld.\n",  win.rc.width, win.rc.height, ret);
            break;
        }

        // fall back to windowed mode
        Cvar_Reset(vid_fullscreen);
    }

    ChangeDisplaySettings(NULL, 0);

    // parse vid_geometry specification
    VID_GetGeometry(&win.rc);

    Com_DPrintf("...setting windowed mode: %dx%d%+d%+d\n",
                win.rc.width, win.rc.height, win.rc.x, win.rc.y);

    memset(&win.dm, 0, sizeof(win.dm));
    win.flags &= ~QVF_FULLSCREEN;
    Win_SetPosition();
    Win_ModeChanged();
    win.mode_changed = 0;
}

/*
============
Win_UpdateGamma
============
*/
void Win_UpdateGamma(const byte *table)
{
    WORD v;
    int i;

    if (win.flags & QVF_GAMMARAMP) {
        for (i = 0; i < 256; i++) {
            // Map 0..255 across the full 16-bit DAC range 0..65535 (table[i]*257)
            // instead of << 8 which capped pure white at 65280.
            v = (WORD)((unsigned)table[i] * 257u);
            win.gamma_cust[0][i] = v;
            win.gamma_cust[1][i] = v;
            win.gamma_cust[2][i] = v;
        }

        SetDeviceGammaRamp(win.dc, win.gamma_cust);
    }
}

static void Win_DisableAltTab(void)
{
    if (Com_IsHeadless())
        return;

    if (!win.alttab_disabled) {
        RegisterHotKey(0, 0, MOD_ALT, VK_TAB);
        RegisterHotKey(0, 1, MOD_ALT, VK_RETURN);
        win.alttab_disabled = true;
    }
}

static void Win_EnableAltTab(void)
{
    if (win.alttab_disabled) {
        UnregisterHotKey(0, 0);
        UnregisterHotKey(0, 1);
        win.alttab_disabled = false;
    }
}

static void win_noalttab_changed(cvar_t *self)
{
    if (self->integer) {
        Win_DisableAltTab();
    } else {
        Win_EnableAltTab();
    }
}

static void Win_Activate(WPARAM wParam)
{
    active_t active;

    if (HIWORD(wParam)) {
        // we don't want to act like we're active if we're minimized
        active = ACT_MINIMIZED;
    } else if (LOWORD(wParam)) {
        active = ACT_ACTIVATED;
    } else {
        active = ACT_RESTORED;
    }

    win.active = active;
    CL_Activate(active);

    if (win_noalttab->integer) {
        if (active == ACT_ACTIVATED) {
            Win_EnableAltTab();
        } else {
            Win_DisableAltTab();
        }
    }

    if (win.flags & QVF_GAMMARAMP) {
        if (active == ACT_ACTIVATED) {
            SetDeviceGammaRamp(win.dc, win.gamma_cust);
        } else {
            SetDeviceGammaRamp(win.dc, win.gamma_orig);
        }
    }

    if (win.flags & QVF_FULLSCREEN) {
        if (active == ACT_ACTIVATED) {
            ShowWindow(win.wnd, SW_RESTORE);
        } else {
            ShowWindow(win.wnd, SW_MINIMIZE);
        }

        if (vid_flip_on_switch->integer) {
            if (active == ACT_ACTIVATED) {
                if (!mode_is_current(&win.dm)) {
                    ChangeDisplaySettings(&win.dm, CDS_FULLSCREEN);
                }
            } else {
                ChangeDisplaySettings(NULL, 0);
            }
        }
    }

    if (active == ACT_ACTIVATED) {
        if (!Com_IsHeadless()) {
            SetForegroundWindow(win.wnd);
        }
        IN_Utf16Decoder_Reset(&win.mouse.utf16);
        win.mouse.wheel_v_rem = 0;
        win.mouse.wheel_h_rem = 0;
        win.mouse.outside_capture = false;
        if (!Com_IsHeadless() && win.wnd) {
            POINT pt;
            bool in_bounds = false;
            if (GetCursorPos(&pt) && ScreenToClient(win.wnd, &pt)) {
                in_bounds = IN_PointerInBounds(pt.x, pt.y, win.rc.width, win.rc.height);
            }
            win.mouse.in_window = in_bounds;
            IN_NotifyPointerWindowState(in_bounds);
        }
        Key_SyncModifiers(
            (GetAsyncKeyState(VK_LSHIFT) & 0x8000) != 0,
            (GetAsyncKeyState(VK_RSHIFT) & 0x8000) != 0,
            (GetAsyncKeyState(VK_LCONTROL) & 0x8000) != 0,
            (GetAsyncKeyState(VK_RCONTROL) & 0x8000) != 0,
            (GetAsyncKeyState(VK_LMENU) & 0x8000) != 0,
            (GetAsyncKeyState(VK_RMENU) & 0x8000) != 0,
            win.lastMsgTime);
    } else {
        IN_Utf16Decoder_Reset(&win.mouse.utf16);
        win.mouse.wheel_v_rem = 0;
        win.mouse.wheel_h_rem = 0;
        win.mouse.has_last_abs = false;
        if (win.mouse.temp_capture && GetCapture() == win.wnd) {
            ReleaseCapture();
        }
        win.mouse.temp_capture = false;
        win.mouse.outside_capture = false;
        win.mouse.tracking_leave = false;
        win.mouse.in_window = false;
        IN_NotifyPointerWindowState(false);
        UI_MouseLeave();
    }
}

static LRESULT CALLBACK LowLevelKeyboardProc(int nCode, WPARAM wParam, LPARAM lParam)
{
    PKBDLLHOOKSTRUCT kb = (PKBDLLHOOKSTRUCT)lParam;
    unsigned key;

    if (nCode != HC_ACTION) {
        goto ignore;
    }

    switch (kb->vkCode) {
    case VK_LWIN:
        key = K_LWINKEY;
        break;
    case VK_RWIN:
        key = K_RWINKEY;
        break;
    default:
        goto ignore;
    }

    switch (wParam) {
    case WM_KEYDOWN:
        Key_Event(key, true, kb->time);
        return TRUE;
    case WM_KEYUP:
        Key_Event(key, false, kb->time);
        return TRUE;
    default:
        break;
    }

ignore:
    return CallNextHookEx(NULL, nCode, wParam, lParam);
}

static void win_disablewinkey_changed(cvar_t *self)
{
    if (Com_IsHeadless()) {
        if (win.kbdHook) {
            UnhookWindowsHookEx(win.kbdHook);
            win.kbdHook = NULL;
        }
        return;
    }

    if (self->integer) {
        win.kbdHook = SetWindowsHookEx(WH_KEYBOARD_LL, LowLevelKeyboardProc, hGlobalInstance, 0);
        if (!win.kbdHook) {
            Com_EPrintf("Couldn't set low-level keyboard hook, error %#lX\n", GetLastError());
            Cvar_Set("win_disablewinkey", "0");
        }
    } else {
        if (win.kbdHook) {
            UnhookWindowsHookEx(win.kbdHook);
            win.kbdHook = NULL;
        }
    }
}

static const byte scantokey[2][96] = {
    {
//      0               1           2           3               4           5               6           7
//      8               9           A           B               C           D               E           F
        0,              K_ESCAPE,   '1',        '2',            '3',        '4',            '5',        '6',
        '7',            '8',        '9',        '0',            '-',        '=',            K_BACKSPACE,K_TAB,      // 0
        'q',            'w',        'e',        'r',            't',        'y',            'u',        'i',
        'o',            'p',        '[',        ']',            K_ENTER,    K_LCTRL,        'a',        's',        // 1
        'd',            'f',        'g',        'h',            'j',        'k',            'l',        ';',
        '\'',           '`',        K_LSHIFT,   '\\',           'z',        'x',            'c',        'v',        // 2
        'b',            'n',        'm',        ',',            '.',        '/',            K_RSHIFT,   K_KP_MULTIPLY,
        K_LALT,         K_SPACE,    K_CAPSLOCK, K_F1,           K_F2,       K_F3,           K_F4,       K_F5,       // 3
        K_F6,           K_F7,       K_F8,       K_F9,           K_F10,      K_PAUSE,        K_SCROLLOCK,K_KP_HOME,
        K_KP_UPARROW,   K_KP_PGUP,  K_KP_MINUS, K_KP_LEFTARROW, K_KP_5,     K_KP_RIGHTARROW,K_KP_PLUS,  K_KP_END,   // 4
        K_KP_DOWNARROW, K_KP_PGDN,  K_KP_INS,   K_KP_DEL,       0,          0,              K_102ND,    K_F11,
        K_F12,          0,          0,          0,              0,          0,              0,          0,          // 5
    },
    {
        0,              0,          0,          0,              0,          0,              0,          0,
        0,              0,          0,          0,              0,          0,              0,          0,          // 0
        0,              0,          0,          0,              0,          0,              0,          0,
        0,              0,          0,          0,              K_KP_ENTER, K_RCTRL,        0,          0,          // 1
        0,              0,          0,          0,              0,          0,              0,          0,
        0,              0,          0,          0,              0,          0,              0,          0,          // 2
        0,              0,          0,          0,              0,          K_KP_SLASH,     0,          K_PRINTSCREEN,
        K_RALT,         0,          0,          0,              0,          0,              0,          0,          // 3
        0,              0,          0,          0,              0,          K_NUMLOCK,      0,          K_HOME,
        K_UPARROW,      K_PGUP,     0,          K_LEFTARROW,    0,          K_RIGHTARROW,   0,          K_END,      // 4
        K_DOWNARROW,    K_PGDN,     K_INS,      K_DEL,          0,          0,              0,          0,
        0,              0,          0,          K_LWINKEY,      K_RWINKEY,  K_MENU,         0,          0,          // 5
    }
};

// Suppress Windows' synthetic Left-Control message paired with AltGr (Right Alt).
static bool Win_SkipAltGrLeftControl(WPARAM wParam, LPARAM lParam, UINT uMsg)
{
    if (wParam != VK_CONTROL || (lParam & (1 << 24)))
        return false;

    DWORD msg_time = GetMessageTime();
    MSG next;
    if (PeekMessage(&next, NULL, WM_KEYFIRST, WM_KEYLAST, PM_NOREMOVE)) {
        UINT expected_msg = (uMsg == WM_KEYUP || uMsg == WM_SYSKEYUP) ? WM_KEYUP : WM_KEYDOWN;
        UINT expected_sys = (uMsg == WM_KEYUP || uMsg == WM_SYSKEYUP) ? WM_SYSKEYUP : WM_SYSKEYDOWN;
        if ((next.message == expected_msg || next.message == expected_sys) &&
            next.wParam == VK_MENU &&
            (next.lParam & (1 << 24)) &&
            next.time == msg_time) {
            return true;
        }
    }
    return false;
}

// Map from windows to quake keynums
static void legacy_key_event(WPARAM wParam, LPARAM lParam, UINT uMsg, bool down)
{
    if (Win_SkipAltGrLeftControl(wParam, lParam, uMsg))
        return;

    int scancode = (lParam >> 16) & 255;
    int extended = (lParam >> 24) & 1;
    int result = 0;

    if (scancode < 96)
        result = scantokey[extended][scancode];

    if (!result) {
        Com_DPrintf("%s: unknown %sscancode %d\n",
                    __func__, extended ? "extended " : "", scancode);
        return;
    }

    Key_Event2(result, down, win.lastMsgTime);
}

static void mouse_wheel_event(int delta)
{
    if (!delta)
        return;

    // Reset accumulated remainder on direction reversal for crisp wheel feel.
    if ((delta > 0 && win.mouse.wheel_v_rem < 0) ||
        (delta < 0 && win.mouse.wheel_v_rem > 0)) {
        win.mouse.wheel_v_rem = 0;
    }

    win.mouse.wheel_v_rem = IN_SaturatingAddInt(win.mouse.wheel_v_rem, delta);

    int detents = win.mouse.wheel_v_rem / WHEEL_DELTA;
    if (!detents)
        return;

    win.mouse.wheel_v_rem -= detents * WHEEL_DELTA;

    UINT key = (detents > 0) ? K_MWHEELUP : K_MWHEELDOWN;
    int count = (detents > 0) ? detents : -detents;
    if (count > 16)
        count = 16;

    UINT lines = 1;
    if (Key_GetDest() & KEY_CONSOLE) {
        SystemParametersInfo(SPI_GETWHEELSCROLLLINES, 0, &lines, 0);
        lines = Q_clip(lines, 1, 9);
    }

    int total = min(count * (int)lines, 32);
    for (int i = 0; i < total; i++) {
        Key_Event(key, true, win.lastMsgTime);
        Key_Event(key, false, win.lastMsgTime);
    }
}

static void mouse_hwheel_event(int delta)
{
    if (!delta)
        return;

    if ((delta > 0 && win.mouse.wheel_h_rem < 0) ||
        (delta < 0 && win.mouse.wheel_h_rem > 0)) {
        win.mouse.wheel_h_rem = 0;
    }

    win.mouse.wheel_h_rem = IN_SaturatingAddInt(win.mouse.wheel_h_rem, delta);

    int detents = win.mouse.wheel_h_rem / WHEEL_DELTA;
    if (!detents)
        return;

    win.mouse.wheel_h_rem -= detents * WHEEL_DELTA;

    UINT key = (detents > 0) ? K_MWHEELRIGHT : K_MWHEELLEFT;
    int count = (detents > 0) ? detents : -detents;
    if (count > 16)
        count = 16;

    for (int i = 0; i < count; i++) {
        Key_Event(key, true, win.lastMsgTime);
        Key_Event(key, false, win.lastMsgTime);
    }
}

static void Win_ArmMouseLeaveTracking(HWND hWnd)
{
    if (!win.mouse.tracking_leave) {
        TRACKMOUSEEVENT tme = {
            .cbSize = sizeof(tme),
            .dwFlags = TME_LEAVE,
            .hwndTrack = hWnd,
        };
        if (TrackMouseEvent(&tme)) {
            win.mouse.tracking_leave = true;
        }
    }
}

static void Win_UpdateTemporaryMouseCapture(HWND hWnd, WPARAM wParam)
{
    if (Com_IsHeadless() || win.mouse.mode.relative_motion)
        return;

    bool any_down = (wParam & (MK_LBUTTON | MK_RBUTTON | MK_MBUTTON | MK_XBUTTON1 | MK_XBUTTON2)) != 0;
    if (any_down && !win.mouse.temp_capture) {
        SetCapture(hWnd);
        win.mouse.temp_capture = true;
    } else if (!any_down && win.mouse.temp_capture) {
        win.mouse.temp_capture = false;
        if (GetCapture() == hWnd)
            ReleaseCapture();
        if (win.mouse.outside_capture) {
            win.mouse.outside_capture = false;
            win.mouse.in_window = false;
            IN_NotifyPointerWindowState(false);
            UI_MouseLeave();
        }
    }
}

static void Win_DispatchAbsolutePointer(LPARAM lParam)
{
    in_pointer_pos_t pos = IN_ProjectPointerToDrawable(
        (short)LOWORD(lParam), (short)HIWORD(lParam),
        win.rc.width, win.rc.height,
        r_config.width, r_config.height);
    UI_MouseEvent(pos.x, pos.y);
}

static void Win_HandleLegacyMouseButton(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
    if (Com_IsHeadless())
        return;

    if (win.mouse.raw_registered && win.mouse.raw_no_legacy)
        return;

    in_pointer_mode_t mode = IN_GetPointerMode();
    if (!mode.drive_input && win.active != ACT_ACTIVATED)
        return;

    unsigned key = 0;
    bool down = false;
    switch (uMsg) {
    case WM_LBUTTONDOWN: key = K_MOUSE1; down = true;  break;
    case WM_LBUTTONUP:   key = K_MOUSE1; down = false; break;
    case WM_RBUTTONDOWN: key = K_MOUSE2; down = true;  break;
    case WM_RBUTTONUP:   key = K_MOUSE2; down = false; break;
    case WM_MBUTTONDOWN: key = K_MOUSE3; down = true;  break;
    case WM_MBUTTONUP:   key = K_MOUSE3; down = false; break;
    case WM_XBUTTONDOWN:
        key = (GET_XBUTTON_WPARAM(wParam) == XBUTTON1) ? K_MOUSE4 : K_MOUSE5;
        down = true;
        break;
    case WM_XBUTTONUP:
        key = (GET_XBUTTON_WPARAM(wParam) == XBUTTON1) ? K_MOUSE4 : K_MOUSE5;
        down = false;
        break;
    default:
        return;
    }

    if (mode.report_absolute) {
        int cx = (short)LOWORD(lParam);
        int cy = (short)HIWORD(lParam);
        bool in_bounds = IN_PointerInBounds(cx, cy, win.rc.width, win.rc.height);
        if (in_bounds && !win.mouse.in_window) {
            Win_ArmMouseLeaveTracking(hWnd);
            win.mouse.outside_capture = false;
            win.mouse.in_window = true;
            IN_NotifyPointerWindowState(true);
            UI_MouseEnter();
        }
        // Maintain position-before-click ordering even without a prior WM_MOUSEMOVE.
        Win_DispatchAbsolutePointer(lParam);
        Win_UpdateTemporaryMouseCapture(hWnd, wParam);
    }

    Key_Event(key, down, win.lastMsgTime);
}

#define BTN_DN(i)   BIT((i) * 2 + 0)
#define BTN_UP(i)   BIT((i) * 2 + 1)

static void raw_mouse_event(const RAWMOUSE *rm)
{
    int i;

    if (!win.mouse.mode.relative_motion) {
        // Release any stuck mouse button if raw packet arrives during transition.
        for (i = 0; i < MOUSE_BUTTONS; i++) {
            if (rm->usButtonFlags & BTN_UP(i)) {
                Key_Event(K_MOUSE1 + i, false, win.lastMsgTime);
            }
        }
        return;
    }

    if (rm->usButtonFlags) {
        for (i = 0; i < MOUSE_BUTTONS; i++) {
            if (rm->usButtonFlags & BTN_DN(i)) {
                Key_Event(K_MOUSE1 + i, true, win.lastMsgTime);
            }
            if (rm->usButtonFlags & BTN_UP(i)) {
                Key_Event(K_MOUSE1 + i, false, win.lastMsgTime);
            }
        }

        if (rm->usButtonFlags & RI_MOUSE_WHEEL) {
            mouse_wheel_event((short)rm->usButtonData);
        }

        if (rm->usButtonFlags & RI_MOUSE_HWHEEL) {
            mouse_hwheel_event((short)rm->usButtonData);
        }
    }

    if (rm->usFlags & MOUSE_MOVE_ABSOLUTE) {
        // Support absolute raw mouse streams (RDP, VMs, tablets) by converting
        // normalized 0..65535 desktop coordinates into relative pixel deltas.
        bool virt = (rm->usFlags & MOUSE_VIRTUAL_DESKTOP) != 0;
        int screen_w = GetSystemMetrics(virt ? SM_CXVIRTUALSCREEN : SM_CXSCREEN);
        int screen_h = GetSystemMetrics(virt ? SM_CYVIRTUALSCREEN : SM_CYSCREEN);
        LONG px = (screen_w > 0) ? (LONG)(((int64_t)rm->lLastX * screen_w) / 65535) : rm->lLastX;
        LONG py = (screen_h > 0) ? (LONG)(((int64_t)rm->lLastY * screen_h) / 65535) : rm->lLastY;
        if (win.mouse.has_last_abs) {
            win.mouse.mx = IN_SaturatingAddInt(win.mouse.mx, (int)(px - win.mouse.last_abs_x));
            win.mouse.my = IN_SaturatingAddInt(win.mouse.my, (int)(py - win.mouse.last_abs_y));
        }
        win.mouse.last_abs_x = px;
        win.mouse.last_abs_y = py;
        win.mouse.has_last_abs = true;
    } else {
        win.mouse.has_last_abs = false;
        win.mouse.mx = IN_SaturatingAddInt(win.mouse.mx, (int)rm->lLastX);
        win.mouse.my = IN_SaturatingAddInt(win.mouse.my, (int)rm->lLastY);
    }
}

static void raw_input_event(HRAWINPUT handle)
{
    BYTE buffer[64];
    UINT len, ret;
    PRAWINPUT ri;

    len = sizeof(buffer);
    ret = GetRawInputData(handle, RID_INPUT, buffer, &len, sizeof(RAWINPUTHEADER));
    if (ret == (UINT)-1) {
        Com_EPrintf("GetRawInputData failed with error %#lx\n", GetLastError());
        return;
    }

    ri = (PRAWINPUT)buffer;
    if (ri->header.dwType == RIM_TYPEMOUSE) {
        raw_mouse_event(&ri->data.mouse);
    }
}

static int get_window_dpi(void)
{
    if (win.GetDpiForWindow) {
        int dpi = win.GetDpiForWindow(win.wnd);
        if (dpi)
            return dpi;
    }
    return USER_DEFAULT_SCREEN_DPI;
}

static void pos_changing_event(HWND wnd, WINDOWPOS *pos)
{
    LONG style;
    RECT rc;
    int dpi;

    if (win.flags & QVF_FULLSCREEN)
        return;

    if (pos->flags & SWP_NOSIZE)
        return;

    style = GetWindowLong(wnd, GWL_STYLE);
    dpi = get_window_dpi();

    // calculate size of non-client area
    rc.left = 0;
    rc.top = 0;
    rc.right = MulDiv(320, dpi, USER_DEFAULT_SCREEN_DPI);
    rc.bottom = MulDiv(240, dpi, USER_DEFAULT_SCREEN_DPI);

    AdjustWindowRect(&rc, style, FALSE);

    // don't allow too small size
    pos->cx = max(pos->cx, rc.right - rc.left);
    pos->cy = max(pos->cy, rc.bottom - rc.top);
}

static void pos_changed_event(HWND wnd, const WINDOWPOS *pos)
{
    RECT rc;

    // get window position
    GetWindowRect(wnd, &rc);
    win.rc.x = rc.left;
    win.rc.y = rc.top;

    // get size of client area
    GetClientRect(wnd, &rc);
    win.rc.width = rc.right - rc.left;
    win.rc.height = rc.bottom - rc.top;

    // get rectangle of client area in screen coordinates
    MapWindowPoints(wnd, NULL, (POINT *)&rc, 2);
    win.screen_rc = rc;
    win.center_x = (rc.right + rc.left) / 2;
    win.center_y = (rc.top + rc.bottom) / 2;

    // set mode_changed flags unless in full screen
    if (win.flags & QVF_FULLSCREEN)
        return;

    if (!pos) {
        win.mode_changed |= MODE_STYLE;
        return;
    }

    if (!(pos->flags & SWP_NOSIZE))
        win.mode_changed |= MODE_SIZE;

    if (!(pos->flags & SWP_NOMOVE))
        win.mode_changed |= MODE_POS;
}

// main window procedure
static LRESULT WINAPI Win_MainWndProc(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
    switch (uMsg) {
    case WM_MOUSEMOVE:
        if (win.mouse.initialized && !Com_IsHeadless()) {
            int cx = (short)LOWORD(lParam);
            int cy = (short)HIWORD(lParam);
            bool in_bounds = IN_PointerInBounds(cx, cy, win.rc.width, win.rc.height);

            if (in_bounds) {
                Win_ArmMouseLeaveTracking(hWnd);
                win.mouse.outside_capture = false;
                if (!win.mouse.in_window) {
                    win.mouse.in_window = true;
                    IN_NotifyPointerWindowState(true);
                    UI_MouseEnter();
                }
            } else if (win.mouse.temp_capture) {
                win.mouse.outside_capture = true;
                if (win.mouse.in_window) {
                    win.mouse.in_window = false;
                    IN_NotifyPointerWindowState(false);
                }
            }

            if (IN_GetPointerMode().report_absolute && (in_bounds || win.mouse.temp_capture)) {
                Win_DispatchAbsolutePointer(lParam);
            }
        }
        break;

    case WM_MOUSELEAVE:
        win.mouse.tracking_leave = false;
        if (win.mouse.temp_capture) {
            win.mouse.outside_capture = true;
            win.mouse.in_window = false;
            IN_NotifyPointerWindowState(false);
        } else {
            win.mouse.outside_capture = false;
            win.mouse.in_window = false;
            if (win.mouse.mode.relative_motion) {
                CL_ResetMouseInputState(0);
            }
            IN_NotifyPointerWindowState(false);
            UI_MouseLeave();
        }
        break;

    case WM_SETCURSOR:
        if (LOWORD(lParam) == HTCLIENT) {
            if (!Com_IsHeadless() && win.mouse.initialized &&
                !win.mouse.mode.show_system_cursor &&
                (win.mouse.mode.relative_motion || win.mouse.in_window)) {
                SetCursor(NULL);
                return TRUE;
            }
        }
        break;

    case WM_LBUTTONDOWN:
    case WM_LBUTTONUP:
    case WM_RBUTTONDOWN:
    case WM_RBUTTONUP:
    case WM_MBUTTONDOWN:
    case WM_MBUTTONUP:
    case WM_XBUTTONDOWN:
    case WM_XBUTTONUP:
        if (win.mouse.initialized) {
            Win_HandleLegacyMouseButton(hWnd, uMsg, wParam, lParam);
            if (uMsg == WM_XBUTTONDOWN || uMsg == WM_XBUTTONUP)
                return TRUE;
            return 0;
        }
        break;

    case WM_MOUSEWHEEL:
        if (win.mouse.initialized && !(win.mouse.raw_registered && win.mouse.raw_no_legacy)) {
            mouse_wheel_event(GET_WHEEL_DELTA_WPARAM(wParam));
            return 0;
        }
        break;

    case WM_MOUSEHWHEEL:
        if (win.mouse.initialized && !(win.mouse.raw_registered && win.mouse.raw_no_legacy)) {
            mouse_hwheel_event(GET_WHEEL_DELTA_WPARAM(wParam));
            return 0;
        }
        break;

    case WM_CAPTURECHANGED:
    case WM_CANCELMODE:
        if (win.mouse.temp_capture) {
            win.mouse.temp_capture = false;
            if (win.mouse.outside_capture) {
                win.mouse.outside_capture = false;
                win.mouse.in_window = false;
                IN_NotifyPointerWindowState(false);
                UI_MouseLeave();
            }
            CL_ResetMouseInputState(0);
        }
        break;

    case WM_INPUT_DEVICE_CHANGE:
        if (wParam == GIDC_REMOVAL) {
            CL_ResetMouseInputState(0);
        }
        return 0;

    case WM_HOTKEY:
        return FALSE;

    case WM_INPUT:
        if (wParam == RIM_INPUT && win.mouse.initialized && win.mouse.raw_registered) {
            raw_input_event((HRAWINPUT)lParam);
            return DefWindowProc(hWnd, uMsg, wParam, lParam);
        }
        break;

    case WM_CLOSE:
        PostQuitMessage(0);
        return FALSE;

    case WM_ACTIVATE:
        Win_Activate(wParam);
        break;

    case WM_KILLFOCUS:
        CL_ResetInputState();
        IN_Activate();
        break;

    case WM_WINDOWPOSCHANGING:
        pos_changing_event(hWnd, (WINDOWPOS *)lParam);
        break;

    case WM_WINDOWPOSCHANGED:
        pos_changed_event(hWnd, (WINDOWPOS *)lParam);
        return FALSE;

    case WM_STYLECHANGED:
    case WM_THEMECHANGED:
        pos_changed_event(hWnd, NULL);
        break;

    case WM_SYSCOMMAND:
        switch (wParam & 0xFFF0) {
        case SC_KEYMENU:
            return FALSE;
        case SC_SCREENSAVE:
        case SC_MONITORPOWER:
            return FALSE;
        case SC_MAXIMIZE:
            if (win_noborder->integer)
                break; // default maximize
            if (!vid_fullscreen->integer)
                VID_ToggleFullscreen();
            return FALSE;
        }
        break;

    case WM_KEYDOWN:
    case WM_SYSKEYDOWN:
        legacy_key_event(wParam, lParam, uMsg, true);
        return FALSE;

    case WM_KEYUP:
    case WM_SYSKEYUP:
        legacy_key_event(wParam, lParam, uMsg, false);
        return FALSE;

    case WM_SYSCHAR:
        if (wParam == VK_RETURN)
            return FALSE;
        return FALSE;

    case WM_CHAR: {
        uint32_t codepoint = 0;
        if (IN_Utf16Decoder_Consume(&win.mouse.utf16, (uint16_t)wParam, &codepoint) &&
            codepoint >= 32u && codepoint < 127u) {
            Key_CharEvent((int)codepoint);
        }
        return FALSE;
    }

    case WM_UNICHAR:
        if (wParam == UNICODE_NOCHAR)
            return TRUE;
        if (wParam >= 32u && wParam < 127u) {
            Key_CharEvent((int)wParam);
        }
        return FALSE;

    case WM_ERASEBKGND:
        if (win.flags & QVF_FULLSCREEN)
            return FALSE;
        break;

    case WM_DPICHANGED:
        win.mode_changed |= MODE_SIZE;
        break;

    default:
        break;
    }

    // pass all unhandled messages to DefWindowProc
    return DefWindowProc(hWnd, uMsg, wParam, lParam);
}

/*
============
Win_PumpEvents
============
*/
void Win_PumpEvents(void)
{
    MSG        msg;

    win.lastMsgTime = Sys_Milliseconds();
    while (PeekMessage(&msg, NULL, 0, 0, PM_REMOVE)) {
        if (msg.message == WM_QUIT) {
            Com_Quit(NULL, ERR_DISCONNECT);
            break;
        }
        TranslateMessage(&msg);
        DispatchMessage(&msg);
    }

    if (win.mode_changed) {
        if (win.mode_changed & MODE_REPOSITION) {
            Win_SetPosition();
        }
        if (win.mode_changed & (MODE_SIZE | MODE_POS | MODE_STYLE)) {
            VID_SetGeometry(&win.rc);
            if (!Com_IsHeadless() &&
                win.mouse.mode.relative_motion &&
                win.mouse.mode.confine_to_window) {
                ClipCursor(&win.screen_rc);
            }
        }
        if (win.mode_changed & MODE_SIZE) {
            Win_ModeChanged();
        }
        win.mode_changed = 0;
    }
}

static void win_style_changed(cvar_t *self)
{
    if (win.wnd && !(win.flags & QVF_FULLSCREEN)) {
        win.mode_changed |= MODE_REPOSITION;
    }
}

bool Win_IsHeadless(void)
{
    return win.headless;
}

/*
============
Win_Init
============
*/
void Win_Init(void)
{
    WNDCLASSEXA wc;

    win.headless = Com_IsHeadless();

    // register variables
    vid_flip_on_switch = Cvar_Get("vid_flip_on_switch", "0", 0);
    vid_hwgamma = Cvar_Get("vid_hwgamma", "0", CVAR_REFRESH);
    win_noalttab = Cvar_Get("win_noalttab", "0", CVAR_ARCHIVE);
    win_noalttab->changed = win_noalttab_changed;
    win_disablewinkey = Cvar_Get("win_disablewinkey", "0", 0);
    win_disablewinkey->changed = win_disablewinkey_changed;
    win_noresize = Cvar_Get("win_noresize", "0", 0);
    win_noresize->changed = win_style_changed;
    win_notitle = Cvar_Get("win_notitle", "0", 0);
    win_notitle->changed = win_style_changed;
    win_alwaysontop = Cvar_Get("win_alwaysontop", "0", 0);
    win_alwaysontop->changed = win_style_changed;
    win_noborder = Cvar_Get("win_noborder", "0", 0);
    win_noborder->changed = win_style_changed;

    win_disablewinkey_changed(win_disablewinkey);

    win.GetDpiForWindow = (PVOID)GetProcAddress(GetModuleHandle("user32"), "GetDpiForWindow");

    // register the frame class
    memset(&wc, 0, sizeof(wc));
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = Win_MainWndProc;
    wc.hInstance = hGlobalInstance;
    wc.hIcon = LoadImage(hGlobalInstance, MAKEINTRESOURCE(IDI_APP),
                         IMAGE_ICON, 32, 32, LR_CREATEDIBSECTION);
    wc.hIconSm = LoadImage(hGlobalInstance, MAKEINTRESOURCE(IDI_APP),
                           IMAGE_ICON, 16, 16, LR_CREATEDIBSECTION);
    wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    wc.hbrBackground = GetStockObject(BLACK_BRUSH);
    wc.lpszClassName = WINDOW_CLASS_NAME;

    if (!RegisterClassExA(&wc)) {
        Com_Error(ERR_FATAL, "Couldn't register main window class");
    }

    // create the window
    win.wnd = CreateWindowA(WINDOW_CLASS_NAME, PRODUCT, 0, 0, 0, 0, 0, NULL,
                            NULL, hGlobalInstance, NULL);
    if (!win.wnd) {
        Com_Error(ERR_FATAL, "Couldn't create main window");
    }

    win.dc = GetDC(win.wnd);
    if (!win.dc) {
        Com_Error(ERR_FATAL, "Couldn't get DC of the main window");
    }

    // init gamma ramp
    if (vid_hwgamma->integer) {
        if (GetDeviceGammaRamp(win.dc, win.gamma_orig)) {
            Com_DPrintf("...enabling hardware gamma\n");
            win.flags |= QVF_GAMMARAMP;
            memcpy(win.gamma_cust, win.gamma_orig, sizeof(win.gamma_cust));
        } else {
            Com_DPrintf("...hardware gamma not supported\n");
            Cvar_Set("vid_hwgamma", "0");
        }
    }
}

/*
============
Win_Shutdown
============
*/
void Win_Shutdown(void)
{
    if (win.flags & QVF_GAMMARAMP) {
        SetDeviceGammaRamp(win.dc, win.gamma_orig);
    }

    if (win.dc) {
        ReleaseDC(win.wnd, win.dc);
    }

    if (win.wnd) {
        DestroyWindow(win.wnd);
    }

    UnregisterClassA(WINDOW_CLASS_NAME, hGlobalInstance);

    if (win.kbdHook) {
        UnhookWindowsHookEx(win.kbdHook);
    }

    if (win.flags & QVF_FULLSCREEN) {
        ChangeDisplaySettings(NULL, 0);
    }

    memset(&win, 0, sizeof(win));
}

/*
===============================================================================

MOUSE

===============================================================================
*/

static void Win_SetSystemCursorVisible(bool visible)
{
    if (visible) {
        if (win.mouse.cursor_hidden) {
            while (ShowCursor(TRUE) < 0)
                ;
            win.mouse.cursor_hidden = false;
        }
    } else {
        if (!win.mouse.cursor_hidden) {
            while (ShowCursor(FALSE) >= 0)
                ;
            win.mouse.cursor_hidden = true;
        }
    }
}

static BOOL register_raw_mouse(bool enable, bool no_legacy)
{
    RAWINPUTDEVICE rid = {
        .usUsagePage = HID_USAGE_PAGE_GENERIC,
        .usUsage = HID_USAGE_GENERIC_MOUSE,
    };

    if (!enable) {
        rid.dwFlags = RIDEV_REMOVE;
        BOOL ok = RegisterRawInputDevices(&rid, 1, sizeof(rid));
        win.mouse.raw_registered = false;
        win.mouse.raw_no_legacy = false;
        return ok;
    }

    rid.hwndTarget = win.wnd;
    if (no_legacy) {
        rid.dwFlags = RIDEV_NOLEGACY | RIDEV_DEVNOTIFY;
        if (RegisterRawInputDevices(&rid, 1, sizeof(rid))) {
            win.mouse.raw_registered = true;
            win.mouse.raw_no_legacy = true;
            return TRUE;
        }
        rid.dwFlags = RIDEV_NOLEGACY;
        if (RegisterRawInputDevices(&rid, 1, sizeof(rid))) {
            win.mouse.raw_registered = true;
            win.mouse.raw_no_legacy = true;
            return TRUE;
        }
    }

    rid.dwFlags = RIDEV_DEVNOTIFY;
    if (RegisterRawInputDevices(&rid, 1, sizeof(rid))) {
        win.mouse.raw_registered = true;
        win.mouse.raw_no_legacy = false;
        return TRUE;
    }

    rid.dwFlags = 0;
    if (RegisterRawInputDevices(&rid, 1, sizeof(rid))) {
        win.mouse.raw_registered = true;
        win.mouse.raw_no_legacy = false;
        return TRUE;
    }

    win.mouse.raw_registered = false;
    win.mouse.raw_no_legacy = false;
    return FALSE;
}

bool Win_GetMouseMotion(int *dx, int *dy)
{
    if (!win.mouse.initialized || !win.mouse.mode.relative_motion) {
        win.mouse.mx = 0;
        win.mouse.my = 0;
        return false;
    }

    *dx = win.mouse.mx;
    *dy = win.mouse.my;
    win.mouse.mx = 0;
    win.mouse.my = 0;
    return true;
}

void Win_ApplyPointerMode(const in_pointer_mode_t *mode)
{
    if (!win.mouse.initialized || !mode)
        return;

    if (Com_IsHeadless()) {
        if (win.mouse.raw_registered) {
            register_raw_mouse(false, false);
        }
        if (win.mouse.mode.confine_to_window) {
            ClipCursor(NULL);
        }
        if (GetCapture() == win.wnd) {
            ReleaseCapture();
        }
        Win_SetSystemCursorVisible(true);
        memset(&win.mouse.mode, 0, sizeof(win.mouse.mode));
        win.mouse.mode.show_system_cursor = true;
        win.mouse.grabbed = false;
        win.mouse.temp_capture = false;
        win.mouse.outside_capture = false;
        win.mouse.mx = 0;
        win.mouse.my = 0;
        return;
    }

    bool prev_relative = win.mouse.mode.relative_motion;
    bool prev_confine = win.mouse.mode.confine_to_window;
    bool want_confine = mode->relative_motion && mode->confine_to_window;

    if (mode->relative_motion) {
        if (!win.mouse.raw_registered || !win.mouse.raw_no_legacy) {
            register_raw_mouse(true, true);
        }
        if (mode->recenter_pointer && !prev_relative) {
            SetCursorPos(win.center_x, win.center_y);
        }
        SetCapture(win.wnd);
        win.mouse.temp_capture = false;
        win.mouse.outside_capture = false;
    } else {
        if (win.mouse.raw_registered) {
            register_raw_mouse(false, false);
        }
        if (prev_relative && GetCapture() == win.wnd) {
            ReleaseCapture();
        }
        if (prev_relative && win.active == ACT_ACTIVATED && mode->drive_input) {
            SetCursorPos(win.center_x, win.center_y);
        }
    }

    if (want_confine) {
        ClipCursor(&win.screen_rc);
    } else if (prev_confine) {
        ClipCursor(NULL);
    }

    // Keep thread-wide ShowCursor visible for free absolute pointers so titlebars,
    // resize borders, and other monitors never lose the OS cursor; WM_SETCURSOR
    // hides the cursor strictly over HTCLIENT when inside a fullscreen menu/console.
    Win_SetSystemCursorVisible(!mode->relative_motion);

    win.mouse.mode = *mode;
    win.mouse.mode.confine_to_window = want_confine;
    win.mouse.grabbed = mode->relative_motion;
    win.mouse.mx = 0;
    win.mouse.my = 0;
    win.mouse.has_last_abs = false;
    win.mouse.wheel_v_rem = 0;
    win.mouse.wheel_h_rem = 0;

    if (!mode->relative_motion && win.wnd && win.mouse.in_window) {
        SetCursor(mode->show_system_cursor ? LoadCursor(NULL, IDC_ARROW) : NULL);
    }
}

void Win_SetTextInput(bool active)
{
    (void)active;
}

const char *Win_GetMouseMode(void)
{
    if (!win.mouse.initialized)
        return "disabled";
    if (win.mouse.raw_registered)
        return win.mouse.raw_no_legacy ? "win32-raw-nolegacy" : "win32-raw";
    return "win32-absolute";
}

void Win_ShutdownMouse(void)
{
    if (!win.mouse.initialized) {
        return;
    }

    ClipCursor(NULL);
    if (GetCapture() == win.wnd) {
        ReleaseCapture();
    }
    Win_SetSystemCursorVisible(true);
    register_raw_mouse(false, false);

    memset(&win.mouse, 0, sizeof(win.mouse));
}

bool Win_InitMouse(void)
{
    if (Com_IsHeadless() || !win.wnd) {
        return false;
    }

    // Probe Raw Input availability once on startup, then unregister until
    // gameplay enters relative mode so desktop/menu clicks stay native.
    if (!register_raw_mouse(true, false)) {
        Com_EPrintf("RegisterRawInputDevices failed with error %#lx\n", GetLastError());
        return false;
    }
    register_raw_mouse(false, false);

    Com_Printf("Win32 raw mouse initialized.\n");
    win.mouse.initialized = true;
    return true;
}

void Win_GrabMouse(bool grab)
{
    in_pointer_mode_t mode = IN_GetPointerMode();
    if (!grab) {
        mode.relative_motion = false;
        mode.confine_to_window = false;
        mode.show_system_cursor = true;
        mode.recenter_pointer = false;
    }
    Win_ApplyPointerMode(&mode);
}

void Win_WarpMouse(int x, int y)
{
    if (Com_IsHeadless() || !win.wnd)
        return;

    SetCursorPos(win.screen_rc.left + x, win.screen_rc.top + y);
}

/*
================
Win_GetClipboardData
================
*/
char *Win_GetClipboardData(void)
{
    HANDLE clipdata;
    WCHAR *cliptext;
    char *data;

    if (!OpenClipboard(NULL)) {
        Com_DPrintf("Couldn't open clipboard.\n");
        return NULL;
    }

    data = NULL;
    if (!(clipdata = GetClipboardData(CF_UNICODETEXT)))
        goto fail;
    if (!(cliptext = GlobalLock(clipdata)))
        goto fail;

    int len = WideCharToMultiByte(CP_UTF8, 0, cliptext, -1, NULL, 0, NULL, NULL);
    if (len > 0) {
        char *text = Z_Malloc(len);
        if (WideCharToMultiByte(CP_UTF8, 0, cliptext, -1, text, len, NULL, NULL) == len)
            data = UTF8_TranslitString(text);
        Z_Free(text);
    }
    GlobalUnlock(clipdata);

fail:
    CloseClipboard();
    return data;
}

/*
================
Win_SetClipboardData
================
*/
void Win_SetClipboardData(const char *data)
{
    HANDLE clipdata;

    if (!data || !*data) {
        return;
    }

    if (!OpenClipboard(win.wnd)) {
        Com_DPrintf("Couldn't open clipboard.\n");
        return;
    }

    EmptyClipboard();

    int wide_len = MultiByteToWideChar(CP_UTF8, 0, data, -1, NULL, 0);
    if (wide_len > 0) {
        clipdata = GlobalAlloc(GMEM_MOVEABLE, (size_t)wide_len * sizeof(WCHAR));
        if (clipdata) {
            WCHAR *cliptext = (WCHAR *)GlobalLock(clipdata);
            if (cliptext) {
                if (MultiByteToWideChar(CP_UTF8, 0, data, -1, cliptext, wide_len) == wide_len) {
                    GlobalUnlock(clipdata);
                    if (!SetClipboardData(CF_UNICODETEXT, clipdata)) {
                        GlobalFree(clipdata);
                    }
                } else {
                    GlobalUnlock(clipdata);
                    GlobalFree(clipdata);
                }
            } else {
                GlobalFree(clipdata);
            }
        }
    }

    CloseClipboard();
}
