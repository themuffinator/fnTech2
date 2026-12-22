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
#include "client/ui_modern.h"
#include "common/game_icon.h"
#include "common/game_profile.h"
#include <hidusage.h>
#include <stdlib.h>

win_state_t     win;

/* Prefer the discrete GPU on NVIDIA Optimus and AMD PowerXpress hybrid systems. */
__declspec(dllexport) DWORD NvOptimusEnablement = 0x00000001;
__declspec(dllexport) int AmdPowerXpressRequestHighPerformance = 1;

static void Win_ApplyWindowCornerPreference(HWND wnd, bool disable_rounding)
{
    typedef HRESULT (WINAPI *pfnDwmSetWindowAttribute)(HWND, DWORD, LPCVOID, DWORD);
    static bool loaded = false;
    static pfnDwmSetWindowAttribute set_attr = NULL;

    if (!wnd)
        return;

    if (!loaded) {
        loaded = true;
        HMODULE dwm = LoadLibraryA("dwmapi.dll");
        if (dwm) {
            set_attr = (pfnDwmSetWindowAttribute)(uintptr_t)GetProcAddress(
                dwm, "DwmSetWindowAttribute");
        }
    }

    if (set_attr) {
        /* DWMWA_USE_IMMERSIVE_DARK_MODE (20, Win10 1903 fallback 19): match dark
         * game chrome instead of a stark white titlebar in windowed mode. */
        const BOOL dark = TRUE;
        if (FAILED(set_attr(wnd, 20u, &dark, sizeof(dark))))
            set_attr(wnd, 19u, &dark, sizeof(dark));

        /* DWMWA_WINDOW_CORNER_PREFERENCE (33): DWMWCP_DONOTROUND (1) vs DWMWCP_DEFAULT (0).
         * Fails benignly on Windows 10 and earlier releases. */
        const DWORD pref = disable_rounding ? 1u : 0u;
        set_attr(wnd, 33u, &pref, sizeof(pref));
    }
}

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

/*
===============================================================================

MULTI-MONITOR & SAFE HARDWARE GAMMA HELPERS

===============================================================================
*/

#define WIN_GAMMA_READBACK_TOLERANCE 0x0400

typedef struct {
    vid_display_info_t *out;
    int count;
    int max_count;
} win_enum_displays_ctx_t;

static bool Win_IsBorderlessWindowed(void)
{
    return (r_noborder && r_noborder->integer != 0) ||
           (win_noborder && win_noborder->integer != 0);
}

static UINT Win_GetDpiForMonitorHandle(HMONITOR mon)
{
    if (mon && win.GetDpiForMonitor) {
        UINT dpi_x = 0, dpi_y = 0;
        if (SUCCEEDED(win.GetDpiForMonitor(mon, 0 /* MDT_EFFECTIVE_DPI */, &dpi_x, &dpi_y)) && dpi_x > 0)
            return dpi_x;
    }
    if (win.wnd && win.GetDpiForWindow) {
        UINT dpi = win.GetDpiForWindow(win.wnd);
        if (dpi > 0)
            return dpi;
    }
    return USER_DEFAULT_SCREEN_DPI;
}

static UINT Win_GetMonitorDpiForRect(const RECT *rect)
{
    HMONITOR mon = rect ? MonitorFromRect(rect, MONITOR_DEFAULTTONEAREST)
                        : (win.wnd ? MonitorFromWindow(win.wnd, MONITOR_DEFAULTTONEAREST) : NULL);
    return Win_GetDpiForMonitorHandle(mon);
}

static UINT Win_GetWindowDpi(HWND wnd)
{
    if (wnd && win.GetDpiForWindow) {
        UINT dpi = win.GetDpiForWindow(wnd);
        if (dpi > 0)
            return dpi;
    }
    HMONITOR mon = wnd ? MonitorFromWindow(wnd, MONITOR_DEFAULTTONEAREST) : NULL;
    return Win_GetDpiForMonitorHandle(mon);
}

static void Win_AdjustWindowRectForDpi(RECT *rect, DWORD style, DWORD ex_style, UINT dpi)
{
    if (!rect)
        return;

    if (win.AdjustWindowRectExForDpi && dpi > 0) {
        if (win.AdjustWindowRectExForDpi(rect, style, FALSE, ex_style, dpi))
            return;
    }

    AdjustWindowRectEx(rect, style, FALSE, ex_style);
}

static BOOL CALLBACK win_enum_monitor_proc(HMONITOR mon, HDC hdc, LPRECT rc, LPARAM lParam)
{
    win_enum_displays_ctx_t *ctx = (win_enum_displays_ctx_t *)lParam;
    if (!ctx || ctx->count >= ctx->max_count)
        return FALSE;

    MONITORINFOEXA mi;
    memset(&mi, 0, sizeof(mi));
    mi.cbSize = sizeof(mi);
    if (!GetMonitorInfoA(mon, (LPMONITORINFO)&mi))
        return TRUE;

    vid_display_info_t *d = &ctx->out[ctx->count];
    memset(d, 0, sizeof(*d));
    d->index       = ctx->count;
    d->x           = mi.rcMonitor.left;
    d->y           = mi.rcMonitor.top;
    d->width       = mi.rcMonitor.right - mi.rcMonitor.left;
    d->height      = mi.rcMonitor.bottom - mi.rcMonitor.top;
    d->work_x      = mi.rcWork.left;
    d->work_y      = mi.rcWork.top;
    d->work_width  = mi.rcWork.right - mi.rcWork.left;
    d->work_height = mi.rcWork.bottom - mi.rcWork.top;
    d->primary     = (mi.dwFlags & MONITORINFOF_PRIMARY) != 0;
    Q_strlcpy(d->name, mi.szDevice, sizeof(d->name));

    DEVMODE dm;
    memset(&dm, 0, sizeof(dm));
    dm.dmSize = sizeof(dm);
    if (EnumDisplaySettingsA(mi.szDevice, ENUM_CURRENT_SETTINGS, &dm) &&
        (dm.dmFields & DM_DISPLAYFREQUENCY) && dm.dmDisplayFrequency > 1) {
        d->refresh_rate = (int)dm.dmDisplayFrequency;
    }

    ctx->count++;
    return TRUE;
}

static void Win_PopulateDisplayHdrInfo(vid_display_info_t *displays, int count)
{
#if defined(DISPLAYCONFIG_DEVICE_INFO_GET_ADVANCED_COLOR_INFO) && defined(DISPLAYCONFIG_DEVICE_INFO_GET_SDR_WHITE_LEVEL)
    if (!displays || count <= 0)
        return;

    typedef LONG (WINAPI *pfnGetDisplayConfigBufferSizes)(UINT32, UINT32 *, UINT32 *);
    typedef LONG (WINAPI *pfnQueryDisplayConfig)(UINT32, UINT32 *, DISPLAYCONFIG_PATH_INFO *,
                                                 UINT32 *, DISPLAYCONFIG_MODE_INFO *,
                                                 DISPLAYCONFIG_TOPOLOGY_ID *);
    typedef LONG (WINAPI *pfnDisplayConfigGetDeviceInfo)(DISPLAYCONFIG_DEVICE_INFO_HEADER *);

    HMODULE user32 = GetModuleHandleA("user32.dll");
    if (!user32)
        return;

    pfnGetDisplayConfigBufferSizes fn_sizes =
        (pfnGetDisplayConfigBufferSizes)(uintptr_t)GetProcAddress(user32, "GetDisplayConfigBufferSizes");
    pfnQueryDisplayConfig fn_query =
        (pfnQueryDisplayConfig)(uintptr_t)GetProcAddress(user32, "QueryDisplayConfig");
    pfnDisplayConfigGetDeviceInfo fn_info =
        (pfnDisplayConfigGetDeviceInfo)(uintptr_t)GetProcAddress(user32, "DisplayConfigGetDeviceInfo");
    if (!fn_sizes || !fn_query || !fn_info)
        return;

    UINT32 path_count = 0, mode_count = 0;
    if (fn_sizes(QDC_ONLY_ACTIVE_PATHS, &path_count, &mode_count) != ERROR_SUCCESS ||
        path_count == 0 || mode_count == 0 || path_count > 128 || mode_count > 512)
        return;

    DISPLAYCONFIG_PATH_INFO *paths = Z_Mallocz(sizeof(*paths) * path_count);
    DISPLAYCONFIG_MODE_INFO *modes = Z_Mallocz(sizeof(*modes) * mode_count);
    if (fn_query(QDC_ONLY_ACTIVE_PATHS, &path_count, paths, &mode_count, modes, NULL) == ERROR_SUCCESS) {
        for (UINT32 p = 0; p < path_count; p++) {
            DISPLAYCONFIG_SOURCE_DEVICE_NAME src_name;
            memset(&src_name, 0, sizeof(src_name));
            src_name.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME;
            src_name.header.size = sizeof(src_name);
            src_name.header.adapterId = paths[p].sourceInfo.adapterId;
            src_name.header.id = paths[p].sourceInfo.id;
            if (fn_info(&src_name.header) != ERROR_SUCCESS)
                continue;

            char gdi_name[64];
            int n = WideCharToMultiByte(CP_ACP, 0, src_name.viewGdiDeviceName, -1,
                                        gdi_name, (int)sizeof(gdi_name), NULL, NULL);
            if (n <= 0)
                continue;
            gdi_name[sizeof(gdi_name) - 1] = '\0';

            int match = -1;
            for (int k = 0; k < count; k++) {
                if (!Q_stricmp(displays[k].name, gdi_name)) {
                    match = k;
                    break;
                }
            }
            if (match < 0)
                continue;

            DISPLAYCONFIG_GET_ADVANCED_COLOR_INFO adv;
            memset(&adv, 0, sizeof(adv));
            adv.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_ADVANCED_COLOR_INFO;
            adv.header.size = sizeof(adv);
            adv.header.adapterId = paths[p].targetInfo.adapterId;
            adv.header.id = paths[p].targetInfo.id;
            if (fn_info(&adv.header) == ERROR_SUCCESS) {
                displays[match].hdr_supported = (adv.advancedColorSupported != 0);
                displays[match].hdr_enabled = (adv.advancedColorEnabled != 0);
            }

            DISPLAYCONFIG_SDR_WHITE_LEVEL sdr;
            memset(&sdr, 0, sizeof(sdr));
            sdr.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_SDR_WHITE_LEVEL;
            sdr.header.size = sizeof(sdr);
            sdr.header.adapterId = paths[p].targetInfo.adapterId;
            sdr.header.id = paths[p].targetInfo.id;
            if (fn_info(&sdr.header) == ERROR_SUCCESS && sdr.SDRWhiteLevel > 0) {
                displays[match].sdr_white_nits = (float)sdr.SDRWhiteLevel * 80.0f / 1000.0f;
            }
        }
    }
    Z_Free(modes);
    Z_Free(paths);
#else
    (void)displays;
    (void)count;
#endif
}

static vid_display_info_t win_cached_displays[VID_MAX_DISPLAYS];
static int                win_cached_display_count;
static bool               win_cached_displays_valid;

int Win_GetDisplays(vid_display_info_t *out, int max_displays)
{
    if (!out || max_displays <= 0)
        return 0;

    if (!win_cached_displays_valid) {
        win_enum_displays_ctx_t ctx = {
            .out = win_cached_displays,
            .count = 0,
            .max_count = VID_MAX_DISPLAYS,
        };
        EnumDisplayMonitors(NULL, NULL, win_enum_monitor_proc, (LPARAM)&ctx);

        // Put primary display at index 0 for predictable vid_display 0 behavior.
        VID_SortDisplaysPrimaryFirst(win_cached_displays, ctx.count);
        Win_PopulateDisplayHdrInfo(win_cached_displays, ctx.count);

        win_cached_display_count = ctx.count;
        win_cached_displays_valid = true;
    }

    int n = min(win_cached_display_count, max_displays);
    if (n > 0)
        memcpy(out, win_cached_displays, (size_t)n * sizeof(*out));
    return n;
}

static bool Win_GetSelectedDisplay(vid_display_info_t *out)
{
    vid_display_info_t displays[VID_MAX_DISPLAYS];
    int count = Win_GetDisplays(displays, VID_MAX_DISPLAYS);
    if (count <= 0)
        return false;

    int idx = VID_GetDisplayIndex();
    if (idx < 0 || idx >= count)
        idx = 0;

    if (out)
        *out = displays[idx];
    return true;
}

static bool Win_IsRemoteSession(void)
{
    if (GetSystemMetrics(SM_REMOTESESSION))
        return true;

    HKEY hkey = NULL;
    if (RegOpenKeyExA(HKEY_LOCAL_MACHINE,
                      "SYSTEM\\CurrentControlSet\\Control\\Terminal Server\\",
                      0, KEY_READ, &hkey) == ERROR_SUCCESS) {
        DWORD glass_id = 0;
        DWORD cb = sizeof(glass_id);
        DWORD type = 0;
        bool remote = false;
        if (RegQueryValueExA(hkey, "GlassSessionId", NULL, &type,
                             (BYTE *)&glass_id, &cb) == ERROR_SUCCESS &&
            type == REG_DWORD) {
            typedef BOOL (WINAPI *pfnProcessIdToSessionId)(DWORD, DWORD *);
            HMODULE k32 = GetModuleHandleA("kernel32.dll");
            if (k32) {
                pfnProcessIdToSessionId fn =
                    (pfnProcessIdToSessionId)(uintptr_t)GetProcAddress(k32, "ProcessIdToSessionId");
                DWORD cur_id = 0;
                if (fn && fn(GetCurrentProcessId(), &cur_id) && cur_id != glass_id)
                    remote = true;
            }
        }
        RegCloseKey(hkey);
        if (remote)
            return true;
    }

    return false;
}

static HDC Win_OpenDisplayDC(const char *device_name, bool *need_delete)
{
    if (device_name && device_name[0]) {
        HDC dc = CreateDCA("DISPLAY", device_name, NULL, NULL);
        if (dc) {
            *need_delete = true;
            return dc;
        }
    }
    *need_delete = false;
    return GetDC(NULL);
}

static void Win_CloseDisplayDC(HDC dc, bool need_delete)
{
    if (!dc)
        return;
    if (need_delete)
        DeleteDC(dc);
    else
        ReleaseDC(NULL, dc);
}

static bool Win_GammaRampIsSane(const SHORT ramp[3][256])
{
    // Verify the ramp isn't flat-black/corrupt (white end must exceed black end).
    for (int ch = 0; ch < 3; ch++) {
        unsigned lo = (unsigned)(WORD)ramp[ch][0];
        unsigned hi = (unsigned)(WORD)ramp[ch][255];
        if (hi <= lo || hi < 0x4000u)
            return false;
    }
    return true;
}

static bool Win_GammaRampsClose(const SHORT a[3][256], const SHORT b[3][256])
{
    for (int ch = 0; ch < 3; ch++) {
        for (int i = 0; i < 256; i++) {
            int diff = (int)(WORD)a[ch][i] - (int)(WORD)b[ch][i];
            if (diff < -WIN_GAMMA_READBACK_TOLERANCE || diff > WIN_GAMMA_READBACK_TOLERANCE)
                return false;
        }
    }
    return true;
}

static bool Win_GetWindowMonitorDevice(HWND wnd, char *out_dev, size_t out_size)
{
    if (!out_dev || out_size == 0)
        return false;
    out_dev[0] = '\0';

    HMONITOR mon = wnd ? MonitorFromWindow(wnd, MONITOR_DEFAULTTONEAREST) : NULL;
    if (mon) {
        MONITORINFOEXA mi;
        memset(&mi, 0, sizeof(mi));
        mi.cbSize = sizeof(mi);
        if (GetMonitorInfoA(mon, (LPMONITORINFO)&mi)) {
            Q_strlcpy(out_dev, mi.szDevice, out_size);
            return true;
        }
    }
    return false;
}

static void Win_RestoreHardwareGamma(void)
{
    if (!win.gamma_baseline_valid)
        return;

    bool del = false;
    HDC dc = Win_OpenDisplayDC(win.gamma_device, &del);
    if (dc) {
        if (win.gamma_applied)
            SetDeviceGammaRamp(dc, win.gamma_orig);
        Win_CloseDisplayDC(dc, del);
    }
    win.gamma_applied = false;
}

static void Win_EmergencyRestoreGamma(void)
{
    Win_RestoreHardwareGamma();
    if (win.exclusive_fullscreen) {
        ChangeDisplaySettingsExA(win.fullscreen_device[0] ? win.fullscreen_device : NULL,
                                 NULL, NULL, 0, NULL);
        win.exclusive_fullscreen = false;
    }
}

static bool Win_SampleHardwareGammaBaseline(const char *device_name)
{
    bool del = false;
    HDC dc = Win_OpenDisplayDC(device_name, &del);
    if (!dc)
        return false;

    SHORT probe[3][256];
    bool ok = GetDeviceGammaRamp(dc, probe) != FALSE && Win_GammaRampIsSane(probe);
    Win_CloseDisplayDC(dc, del);

    if (!ok)
        return false;

    memcpy(win.gamma_orig, probe, sizeof(win.gamma_orig));
    Q_strlcpy(win.gamma_device, device_name ? device_name : "", sizeof(win.gamma_device));
    win.gamma_baseline_valid = true;
    win.gamma_applied = false;
    return true;
}

static void Win_HandleMonitorChangeGamma(void)
{
    if (!(win.flags & QVF_GAMMARAMP) || !win.wnd)
        return;

    char cur_dev[CCHDEVICENAME];
    if (!Win_GetWindowMonitorDevice(win.wnd, cur_dev, sizeof(cur_dev)))
        return;

    if (!Q_stricmp(cur_dev, win.gamma_device))
        return;

    // Window moved to another monitor: restore previous monitor's LUT immediately,
    // sample the new monitor's baseline, and re-apply only if focused.
    Win_RestoreHardwareGamma();
    if (!Win_SampleHardwareGammaBaseline(cur_dev)) {
        Com_WPrintf("Hardware gamma disabled on display %s (unsupported or invalid LUT); using shader gamma.\n",
                    cur_dev);
        win.flags &= ~QVF_GAMMARAMP;
        return;
    }

    if (win.active == ACT_ACTIVATED) {
        bool del = false;
        HDC dc = Win_OpenDisplayDC(win.gamma_device, &del);
        if (dc) {
            if (SetDeviceGammaRamp(dc, win.gamma_cust))
                win.gamma_applied = true;
            Win_CloseDisplayDC(dc, del);
        }
    }
}

static HICON Win_CreateHIconFromRGBA(const uint8_t *rgba, int size)
{
    if (!rgba || size <= 0)
        return NULL;

    BITMAPV5HEADER bi;
    memset(&bi, 0, sizeof(bi));
    bi.bV5Size        = sizeof(bi);
    bi.bV5Width       = size;
    bi.bV5Height      = -size;
    bi.bV5Planes      = 1;
    bi.bV5BitCount    = 32;
    bi.bV5Compression = BI_BITFIELDS;
    bi.bV5RedMask     = 0x00FF0000u;
    bi.bV5GreenMask   = 0x0000FF00u;
    bi.bV5BlueMask    = 0x000000FFu;
    bi.bV5AlphaMask   = 0xFF000000u;

    HDC hdc = GetDC(NULL);
    if (!hdc)
        return NULL;

    void *bits = NULL;
    HBITMAP color_bmp = CreateDIBSection(hdc, (const BITMAPINFO *)&bi, DIB_RGB_COLORS, &bits, NULL, 0);
    ReleaseDC(NULL, hdc);
    if (!color_bmp || !bits) {
        if (color_bmp)
            DeleteObject(color_bmp);
        return NULL;
    }

    uint8_t *dst = (uint8_t *)bits;
    size_t count = (size_t)size * (size_t)size;
    for (size_t i = 0; i < count; i++) {
        dst[i * 4 + 0] = rgba[i * 4 + 2];
        dst[i * 4 + 1] = rgba[i * 4 + 1];
        dst[i * 4 + 2] = rgba[i * 4 + 0];
        dst[i * 4 + 3] = rgba[i * 4 + 3];
    }

    HBITMAP mask_bmp = CreateBitmap(size, size, 1, 1, NULL);
    ICONINFO ii;
    memset(&ii, 0, sizeof(ii));
    ii.fIcon    = TRUE;
    ii.hbmColor = color_bmp;
    ii.hbmMask  = mask_bmp;
    HICON icon = mask_bmp ? CreateIconIndirect(&ii) : NULL;

    if (mask_bmp)
        DeleteObject(mask_bmp);
    DeleteObject(color_bmp);
    return icon;
}

static void Win_DownsampleIconRGBA(const uint8_t *src, int src_size,
                                   uint8_t *dst, int dst_size)
{
    for (int y = 0; y < dst_size; y++) {
        int y0 = (y * src_size) / dst_size;
        int y1 = ((y + 1) * src_size) / dst_size;
        if (y1 <= y0) y1 = y0 + 1;
        if (y1 > src_size) y1 = src_size;
        for (int x = 0; x < dst_size; x++) {
            int x0 = (x * src_size) / dst_size;
            int x1 = ((x + 1) * src_size) / dst_size;
            if (x1 <= x0) x1 = x0 + 1;
            if (x1 > src_size) x1 = src_size;

            uint32_t pr = 0, pg = 0, pb = 0, sa = 0, cnt = 0;
            for (int sy = y0; sy < y1; sy++) {
                const uint8_t *row = src + (size_t)sy * (size_t)src_size * 4u;
                for (int sx = x0; sx < x1; sx++) {
                    const uint8_t *p = row + (size_t)sx * 4u;
                    uint32_t a = p[3];
                    pr += (uint32_t)p[0] * a;
                    pg += (uint32_t)p[1] * a;
                    pb += (uint32_t)p[2] * a;
                    sa += a;
                    cnt++;
                }
            }
            uint8_t *o = dst + ((size_t)y * (size_t)dst_size + (size_t)x) * 4u;
            if (sa > 0) {
                o[0] = (uint8_t)((pr + (sa >> 1)) / sa);
                o[1] = (uint8_t)((pg + (sa >> 1)) / sa);
                o[2] = (uint8_t)((pb + (sa >> 1)) / sa);
                o[3] = (uint8_t)((sa + (cnt >> 1)) / cnt);
            } else {
                o[0] = o[1] = o[2] = o[3] = 0;
            }
        }
    }
}

void Win_UpdateIcon(void)
{
    if (!win.wnd)
        return;

    int mode = cl_gameIcon ? cl_gameIcon->integer : FNTECH2_ICON_MODE_BUILTIN;
    const fntech2_game_profile_t *profile = Com_ActiveGameProfile();
    const char *install_dir = (sys_basedir && sys_basedir->string[0]) ? sys_basedir->string : NULL;

    char title[128];
    Com_GameIcon_FormatWindowTitle(profile, mode, false, title, sizeof(title));
    SetWindowTextA(win.wnd, title);

    int small_size = Q_clip(16 * Win_GetDpiScale(), 16, 48);
    int big_size   = Q_clip(64 * Win_GetDpiScale(), 64, 128);

    uint8_t *rgba_big = Z_Malloc((size_t)big_size * (size_t)big_size * 4u);
    uint8_t *rgba_sm  = Z_Malloc((size_t)small_size * (size_t)small_size * 4u);

    bool big_ok = Com_GameIcon_RenderRGBA(profile, mode, install_dir, big_size, rgba_big);
    if (big_ok) {
        HICON hbig = Win_CreateHIconFromRGBA(rgba_big, big_size);
        if (hbig) {
            HICON old_big = win.icon_big;
            win.icon_big = hbig;
            SendMessageA(win.wnd, WM_SETICON, ICON_BIG, (LPARAM)hbig);
            if (old_big)
                DestroyIcon(old_big);
        }
        /* Derive small icon directly from big icon instead of decoding/rendering twice. */
        Win_DownsampleIconRGBA(rgba_big, big_size, rgba_sm, small_size);
    }

    if (big_ok || Com_GameIcon_RenderRGBA(profile, mode, install_dir, small_size, rgba_sm)) {
        HICON hsm = Win_CreateHIconFromRGBA(rgba_sm, small_size);
        if (hsm) {
            HICON old_sm = win.icon_small;
            win.icon_small = hsm;
            SendMessageA(win.wnd, WM_SETICON, ICON_SMALL, (LPARAM)hsm);
            if (old_sm)
                DestroyIcon(old_sm);
        }
    }

    Z_Free(rgba_big);
    Z_Free(rgba_sm);
}

static void Win_RecoverWindowPlacement(void)
{
    if (!win.wnd || Com_IsHeadless() || (win.flags & QVF_FULLSCREEN) ||
        IsIconic(win.wnd) || IsZoomed(win.wnd))
        return;

    RECT wr;
    if (!GetWindowRect(win.wnd, &wr))
        return;

    int outer_w = wr.right - wr.left;
    int outer_h = wr.bottom - wr.top;
    if (outer_w <= 0 || outer_h <= 0)
        return;

    vid_display_info_t displays[VID_MAX_DISPLAYS];
    int display_count = Win_GetDisplays(displays, VID_MAX_DISPLAYS);
    if (display_count <= 0)
        return;

    vid_window_pos_t constrained = VID_ConstrainWindowToDisplays(
        (vid_window_pos_t){ wr.left, wr.top },
        outer_w, outer_h,
        (vid_window_insets_t){ 0, 0, 0, 0 },
        displays, display_count, -1, NULL);

    if (constrained.x != wr.left || constrained.y != wr.top) {
        SetWindowPos(win.wnd, NULL, constrained.x, constrained.y, 0, 0,
                     SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    }
}

static void Win_SetPosition(void)
{
    RECT            r;
    LONG            style;
    DWORD           ex_style;
    int             x, y, w, h;
    HWND            after;
    bool            noborder = Win_IsBorderlessWindowed();

    // get previous window style
    style = GetWindowLong(win.wnd, GWL_STYLE);
    ex_style = (DWORD)GetWindowLong(win.wnd, GWL_EXSTYLE);
    style &= ~(WS_OVERLAPPEDWINDOW | WS_POPUP | WS_DLGFRAME);

    // set new style bits
    if (win.flags & QVF_FULLSCREEN) {
        after = win.exclusive_fullscreen ? HWND_TOPMOST : HWND_TOP;
        style |= WS_POPUP;
    } else {
        if (win_alwaysontop->integer) {
            after = HWND_TOPMOST;
        } else {
            after = HWND_NOTOPMOST;
        }
        style |= WS_OVERLAPPED;
        if (noborder) {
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

    vid_display_info_t displays[VID_MAX_DISPLAYS];
    int display_count = 0;
    int pref = -1;
    UINT target_dpi = Win_GetWindowDpi(win.wnd);

    if (!(win.flags & QVF_FULLSCREEN)) {
        display_count = Win_GetDisplays(displays, VID_MAX_DISPLAYS);
        pref = (VID_IsDisplayMovePending() || (vid_display && vid_display->integer > 0))
            ? VID_GetDisplayIndex() : -1;
        if (display_count > 0) {
            int idx = VID_SelectDisplayForRect(
                (vid_window_bounds_t){ win.rc.x, win.rc.y, win.rc.width, win.rc.height },
                displays, display_count, pref);
            if (idx >= 0) {
                RECT mon_rc = {
                    displays[idx].x,
                    displays[idx].y,
                    displays[idx].x + max(displays[idx].width, 1),
                    displays[idx].y + max(displays[idx].height, 1)
                };
                target_dpi = Win_GetMonitorDpiForRect(&mon_rc);
            }
        }
    }

    // adjust for non-client area using destination monitor DPI
    r.left = 0;
    r.top = 0;
    r.right = win.rc.width;
    r.bottom = win.rc.height;

    Win_AdjustWindowRectForDpi(&r, (DWORD)style, ex_style, target_dpi);

    // figure out position
    x = win.rc.x;
    y = win.rc.y;
    w = r.right - r.left;
    h = r.bottom - r.top;

    // clamp windowed rect strictly within reachable monitor work areas
    if (!(win.flags & QVF_FULLSCREEN) && display_count > 0) {
        vrect_t outer = { .x = x, .y = y, .width = w, .height = h };
        if (r_centerWindow && r_centerWindow->integer != 0) {
            int target_idx = VID_SelectDisplayForRect(
                (vid_window_bounds_t){ x, y, w, h },
                displays, display_count, pref);
            vid_window_pos_t centered = VID_CenterWindowOnDisplay(
                w, h, (vid_window_insets_t){ 0, 0, 0, 0 },
                displays, display_count, target_idx, NULL);
            outer.x = centered.x;
            outer.y = centered.y;
        }
        VID_ClampWindowRectToWorkAreas(&outer, displays, display_count, pref);
        x = outer.x;
        y = outer.y;
        w = outer.width;
        h = outer.height;
    }

    // set new window style and position
    SetWindowLong(win.wnd, GWL_STYLE, style);
    Win_ApplyWindowCornerPreference(
        win.wnd,
        (win.flags & QVF_FULLSCREEN) || noborder);
    if (Com_IsHeadless()) {
        // Focus-free windowless / headless mode: keep window unshown and unactivated
        // so graphical probes and screenshots never steal OS desktop focus.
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
    if (win.rc.width < 4 || win.rc.height < 4)
        return;

    VID_CancelWindowResize();
    R_ModeChanged(win.rc.width, win.rc.height, win.flags);
    SCR_ModeChanged();
}

void Win_Minimize(void)
{
    if (!win.wnd || Com_IsHeadless())
        return;

    ShowWindow(win.wnd, SW_MINIMIZE);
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
    vid_display_info_t target;
    const char *dev_name = Win_GetSelectedDisplay(&target) && target.name[0] ? target.name : NULL;

    memset(&desktop, 0, sizeof(desktop));
    desktop.dmSize = sizeof(desktop);

    if (!EnumDisplaySettingsA(dev_name, ENUM_CURRENT_SETTINGS, &desktop) &&
        !EnumDisplaySettingsA(dev_name, ENUM_REGISTRY_SETTINGS, &desktop))
        return Z_CopyString(VID_MODELIST);

    modes = NULL;
    num_modes = 0;
    max_modes = 0;
    for (i = 0; i < 4096; i++) {
        memset(&dm, 0, sizeof(dm));
        dm.dmSize = sizeof(dm);
        if (!EnumDisplaySettingsA(dev_name, i, &dm))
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

static bool mode_is_current_on(const char *dev_name, const DEVMODE *dm)
{
    DEVMODE current;

    memset(&current, 0, sizeof(current));
    current.dmSize = sizeof(current);

    if (!EnumDisplaySettingsA(dev_name, ENUM_CURRENT_SETTINGS, &current))
        return false;

    return modes_are_equal(&current, dm);
}

static void Win_SetSystemCursorVisible(bool visible);

static void Win_ResetExclusiveDisplay(void)
{
    if (win.exclusive_fullscreen) {
        ChangeDisplaySettingsExA(win.fullscreen_device[0] ? win.fullscreen_device : NULL,
                                 NULL, NULL, 0, NULL);
        win.exclusive_fullscreen = false;
        win.fullscreen_device[0] = '\0';
        win_cached_displays_valid = false;
    }
}

static void set_borderless_mode(void)
{
    vid_display_info_t target;

    Win_ResetExclusiveDisplay();

    if (Win_GetSelectedDisplay(&target)) {
        win.rc.x      = target.x;
        win.rc.y      = target.y;
        win.rc.width  = target.width;
        win.rc.height = target.height;
    } else {
        win.rc.x      = 0;
        win.rc.y      = 0;
        win.rc.width  = GetSystemMetrics(SM_CXSCREEN);
        win.rc.height = GetSystemMetrics(SM_CYSCREEN);
    }

    Com_DPrintf("...setting borderless fullscreen mode on display %d: %dx%d%+d%+d\n",
                VID_GetDisplayIndex(), win.rc.width, win.rc.height, win.rc.x, win.rc.y);

    memset(&win.dm, 0, sizeof(win.dm));
    win.exclusive_fullscreen = false;
    win.flags |= QVF_FULLSCREEN;
    Win_SetPosition();
    Win_ModeChanged();
    Win_HandleMonitorChangeGamma();
    win.mode_changed = 0;
}

static LONG set_exclusive_fullscreen_mode(void)
{
    DEVMODE desktop, dm;
    LONG ret;
    int freq = 0, depth = 0;
    vid_display_info_t target;
    bool has_target = Win_GetSelectedDisplay(&target);
    const char *dev_name = (has_target && target.name[0]) ? target.name : NULL;

    // If switching exclusive fullscreen between displays, reset previous display first.
    if (win.exclusive_fullscreen &&
        ((dev_name && Q_stricmp(win.fullscreen_device, dev_name)) || (!dev_name && win.fullscreen_device[0]))) {
        Win_ResetExclusiveDisplay();
    }

    memset(&desktop, 0, sizeof(desktop));
    desktop.dmSize = sizeof(desktop);

    if (!EnumDisplaySettingsA(dev_name, ENUM_CURRENT_SETTINGS, &desktop))
        EnumDisplaySettingsA(dev_name, ENUM_REGISTRY_SETTINGS, &desktop);

    // parse vid_modelist specification
    if (VID_GetFullscreen(&win.rc, &freq, &depth)) {
        Com_DPrintf("...setting exclusive fullscreen mode on %s: %dx%d\n",
                    dev_name ? dev_name : "primary", win.rc.width, win.rc.height);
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

    int req_freq = VID_GetEffectiveRefreshRate(freq);
    bool inherited_desktop_freq = false;
    if (req_freq > 0) {
        dm.dmDisplayFrequency = req_freq;
        dm.dmFields |= DM_DISPLAYFREQUENCY;
        Com_DPrintf("...using display frequency of %dHz\n", req_freq);
    } else if (mode_is_sane(&desktop) && desktop.dmDisplayFrequency > 1 &&
               dm.dmPelsWidth <= desktop.dmPelsWidth &&
               dm.dmPelsHeight <= desktop.dmPelsHeight) {
        // Keep the monitor's desktop refresh rate when switching to equal or
        // smaller resolutions so high-refresh displays don't fall back to 60Hz.
        dm.dmDisplayFrequency = desktop.dmDisplayFrequency;
        dm.dmFields |= DM_DISPLAYFREQUENCY;
        inherited_desktop_freq = true;
        Com_DPrintf("...using desktop display frequency of %luHz\n", desktop.dmDisplayFrequency);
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

    if (mode_is_current_on(dev_name, &dm)) {
        Com_DPrintf("...skipping CDS\n");
        ret = DISP_CHANGE_SUCCESSFUL;
    } else {
        Com_DPrintf("...calling CDSEx: ");
        ret = ChangeDisplaySettingsExA(dev_name, &dm, NULL, CDS_FULLSCREEN, NULL);
        if (ret != DISP_CHANGE_SUCCESSFUL && inherited_desktop_freq) {
            // Some monitors do not support their desktop refresh rate at lower
            // resolutions; retry once letting Windows choose the mode refresh.
            Com_DPrintf("failed (%ld) with inherited %luHz, retrying without refresh lock: ",
                        ret, dm.dmDisplayFrequency);
            dm.dmFields &= ~DM_DISPLAYFREQUENCY;
            dm.dmDisplayFrequency = 0;
            ret = ChangeDisplaySettingsExA(dev_name, &dm, NULL, CDS_FULLSCREEN, NULL);
        }
        if (ret != DISP_CHANGE_SUCCESSFUL) {
            Com_DPrintf("failed with error %ld\n", ret);
            return ret;
        }
        win_cached_displays_valid = false;
        Com_DPrintf("ok\n");
    }

    // Re-query monitor origin after mode switch so multi-monitor offsets stay exact.
    if (Win_GetSelectedDisplay(&target)) {
        win.rc.x = target.x;
        win.rc.y = target.y;
    } else {
        win.rc.x = 0;
        win.rc.y = 0;
    }

    win.dm = dm;
    win.exclusive_fullscreen = true;
    Q_strlcpy(win.fullscreen_device, dev_name ? dev_name : "", sizeof(win.fullscreen_device));
    win.flags |= QVF_FULLSCREEN;
    Win_SetPosition();
    Win_ModeChanged();
    Win_HandleMonitorChangeGamma();
    if (win.flags & QVF_GAMMARAMP)
        SetTimer(win.wnd, WIN_TIMER_GAMMA, 150, NULL);
    win.mode_changed = 0;

    return ret;
}

float Win_GetDpiScaleFloat(void)
{
    UINT dpi = Win_GetWindowDpi(win.wnd);
    if (dpi > 0)
        return VID_NormalizeDpiScale((float)dpi / (float)USER_DEFAULT_SCREEN_DPI);
    return 1.0f;
}

int Win_GetDpiScale(void)
{
    return VID_RoundDpiScale(Win_GetDpiScaleFloat());
}

/*
============
Win_SetMode
============
*/
void Win_SetMode(void)
{
    vid_display_mode_t mode = VID_GetDisplayMode();

    // Keep legacy win_noborder aligned with cross-platform r_noborder.
    if (r_noborder && win_noborder && win_noborder->integer != r_noborder->integer) {
        xchanged_t saved = win_noborder->changed;
        win_noborder->changed = NULL;
        Cvar_SetByVar(win_noborder, r_noborder->integer ? "1" : "0", FROM_CODE);
        win_noborder->changed = saved;
    }

    // Never switch display modes or enter fullscreen in headless/windowless runs.
    if (!Com_IsHeadless()) {
        if (mode == VID_MODE_BORDERLESS) {
            set_borderless_mode();
            return;
        }
        if (mode == VID_MODE_EXCLUSIVE) {
            LONG ret = set_exclusive_fullscreen_mode();
            switch (ret) {
            case DISP_CHANGE_SUCCESSFUL:
                return;
            case DISP_CHANGE_FAILED:
                Com_WPrintf("Display driver failed the %dx%d exclusive mode; falling back to borderless fullscreen.\n",
                            win.rc.width, win.rc.height);
                break;
            case DISP_CHANGE_BADMODE:
                Com_WPrintf("Exclusive video mode %dx%d is not supported; falling back to borderless fullscreen.\n",
                            win.rc.width, win.rc.height);
                break;
            default:
                Com_WPrintf("Exclusive video mode %dx%d failed with error %ld; falling back to borderless fullscreen.\n",
                            win.rc.width, win.rc.height, ret);
                break;
            }

            if (vid_fullscreen) {
                xchanged_t saved = vid_fullscreen->changed;
                vid_fullscreen->changed = NULL;
                Cvar_SetByVar(vid_fullscreen, "1", FROM_CODE);
                vid_fullscreen->changed = saved;
            }
            set_borderless_mode();
            return;
        }
    }

    Win_ResetExclusiveDisplay();

    // parse vid_geometry specification
    VID_GetGeometry(&win.rc);

    Com_DPrintf("...setting windowed mode: %dx%d%+d%+d (display %d)\n",
                win.rc.width, win.rc.height, win.rc.x, win.rc.y, VID_GetDisplayIndex());

    memset(&win.dm, 0, sizeof(win.dm));
    win.flags &= ~QVF_FULLSCREEN;
    Win_SetPosition();
    Win_ModeChanged();
    Win_HandleMonitorChangeGamma();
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

    if (!(win.flags & QVF_GAMMARAMP) || !win.gamma_baseline_valid)
        return;

    for (i = 0; i < 256; i++) {
        // Map 0..255 across the full 16-bit DAC range 0..65535 (table[i]*257)
        // instead of << 8 which capped pure white at 65280.
        v = (WORD)((unsigned)table[i] * 257u);
        win.gamma_cust[0][i] = v;
        win.gamma_cust[1][i] = v;
        win.gamma_cust[2][i] = v;
    }

    if (win.active != ACT_ACTIVATED)
        return;

    bool del = false;
    HDC dc = Win_OpenDisplayDC(win.gamma_device, &del);
    if (!dc)
        return;

    if (!SetDeviceGammaRamp(dc, win.gamma_cust)) {
        Com_WPrintf("SetDeviceGammaRamp failed on display %s; falling back to shader gamma.\n",
                    win.gamma_device[0] ? win.gamma_device : "primary");
        SetDeviceGammaRamp(dc, win.gamma_orig);
        Win_CloseDisplayDC(dc, del);
        win.flags &= ~QVF_GAMMARAMP;
        win.gamma_applied = false;
        return;
    }

    SHORT readback[3][256];
    if (!GetDeviceGammaRamp(dc, readback) || !Win_GammaRampsClose(readback, win.gamma_cust)) {
        Com_WPrintf("Hardware gamma readback mismatch on display %s (broken LUT); restoring desktop gamma and using shader gamma.\n",
                    win.gamma_device[0] ? win.gamma_device : "primary");
        SetDeviceGammaRamp(dc, win.gamma_orig);
        Win_CloseDisplayDC(dc, del);
        win.flags &= ~QVF_GAMMARAMP;
        win.gamma_applied = false;
        return;
    }

    Win_CloseDisplayDC(dc, del);
    win.gamma_applied = true;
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

static void Win_ArmMouseLeaveTracking(HWND hWnd);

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
            Win_DisableAltTab();
        } else {
            Win_EnableAltTab();
        }
    }

    if (win.flags & QVF_GAMMARAMP) {
        if (active == ACT_ACTIVATED) {
            bool del = false;
            HDC dc = Win_OpenDisplayDC(win.gamma_device, &del);
            if (dc) {
                if (SetDeviceGammaRamp(dc, win.gamma_cust))
                    win.gamma_applied = true;
                Win_CloseDisplayDC(dc, del);
            }
            if (win.wnd)
                SetTimer(win.wnd, WIN_TIMER_GAMMA, 150, NULL);
        } else {
            if (win.wnd)
                KillTimer(win.wnd, WIN_TIMER_GAMMA);
            Win_RestoreHardwareGamma();
        }
    }

    if (win.wnd && active != ACT_ACTIVATED)
        KillTimer(win.wnd, WIN_TIMER_TOPMOST);

    if (win.exclusive_fullscreen && win.wnd) {
        int monitor_count = GetSystemMetrics(SM_CMONITORS);
        const char *dev = win.fullscreen_device[0] ? win.fullscreen_device : NULL;

        if (active == ACT_ACTIVATED) {
            if (IsIconic(win.wnd))
                ShowWindow(win.wnd, SW_RESTORE);

            if (vid_flip_on_switch->integer && !mode_is_current_on(dev, &win.dm)) {
                ChangeDisplaySettingsExA(dev, &win.dm, NULL, CDS_FULLSCREEN, NULL);
            }

            // Defer HWND_TOPMOST briefly so the Windows Alt+Tab switcher and
            // taskbar settle before re-raising exclusive fullscreen.
            if (!Com_IsHeadless())
                SetTimer(win.wnd, WIN_TIMER_TOPMOST, 20, NULL);
        } else {
            SetWindowPos(win.wnd, HWND_NOTOPMOST, 0, 0, 0, 0,
                         SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);

            // On multi-monitor setups, keep the exclusive fullscreen window
            // visible on its monitor unless r_minimizeOnFocusLoss or
            // vid_flip_on_switch requests minimizing.
            bool should_minimize = VID_ShouldMinimizeOnFocusLoss(
                r_minimizeOnFocusLoss ? r_minimizeOnFocusLoss->integer : -1,
                monitor_count, true) ||
                (vid_flip_on_switch && vid_flip_on_switch->integer != 0);
            if (should_minimize) {
                ShowWindow(win.wnd, SW_MINIMIZE);
                if (vid_flip_on_switch->integer) {
                    ChangeDisplaySettingsExA(dev, NULL, NULL, 0, NULL);
                }
            }
        }
    }

    if (active == ACT_ACTIVATED) {
        if (!Com_IsHeadless()) {
            SetForegroundWindow(win.wnd);
        }
        IN_Utf16Decoder_Reset(&win.mouse.utf16);
        win.mouse.dbcs_lead = 0;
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
            if (in_bounds) {
                Win_ArmMouseLeaveTracking(win.wnd);
            }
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
        win.mouse.dbcs_lead = 0;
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

    if (nCode != HC_ACTION || win.active != ACT_ACTIVATED || !win.wnd ||
        GetForegroundWindow() != win.wnd) {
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
        if (!win.kbdHook) {
            win.kbdHook = SetWindowsHookEx(WH_KEYBOARD_LL, LowLevelKeyboardProc, hGlobalInstance, 0);
            if (!win.kbdHook) {
                Com_EPrintf("Couldn't set low-level keyboard hook, error %#lX\n", GetLastError());
                Cvar_Set("win_disablewinkey", "0");
            }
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

    /* Console scrollback (Key_Console / OnConsoleMouseWheel) already applies
     * con_scrollLines per wheel notch; do not pre-multiply by SPI_GETWHEELSCROLLLINES. */
    int total = min(count, 32);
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
    int phys_w = R_PhysicalWidth();
    int phys_h = R_PhysicalHeight();
    if (phys_w <= 0) phys_w = win.rc.width;
    if (phys_h <= 0) phys_h = win.rc.height;
    in_pointer_pos_t pos = IN_ProjectPointerToDrawable(
        (short)LOWORD(lParam), (short)HIWORD(lParam),
        win.rc.width, win.rc.height,
        phys_w, phys_h);
    UI_MouseEvent(pos.x, pos.y);
}

static void Win_HandleLegacyMouseButton(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
    if (Com_IsHeadless())
        return;

    if (win.mouse.raw_registered &&
        (win.mouse.raw_no_legacy || win.mouse.mode.relative_motion))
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
        Key_SetLastInputDevice(IN_LAST_INPUT_KBM);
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

static void flush_raw_mouse_batch(in_mouse_coalesce_batch_t *batch, uint32_t *coalesced_batches)
{
    if (!batch || batch->report_count == 0)
        return;

    if (win.mouse.mode.relative_motion) {
        win.mouse.has_last_abs = false;
        win.mouse.mx = IN_SaturatingAddInt(win.mouse.mx, batch->dx);
        win.mouse.my = IN_SaturatingAddInt(win.mouse.my, batch->dy);
    }
    if (coalesced_batches)
        (*coalesced_batches)++;
    IN_MouseCoalesce_BeginBatch(batch);
}

static void raw_input_event_coalesced(HRAWINPUT handle,
                                      in_mouse_coalesce_batch_t *batch,
                                      uint32_t *raw_reports,
                                      uint32_t *coalesced_batches)
{
    union {
        RAWINPUT ri;
        BYTE raw[64];
    } buffer;
    UINT len, ret;
    PRAWINPUT ri;

    len = sizeof(buffer);
    ret = GetRawInputData(handle, RID_INPUT, &buffer, &len, sizeof(RAWINPUTHEADER));
    if (ret == (UINT)-1) {
        Com_EPrintf("GetRawInputData failed with error %#lx\n", GetLastError());
        return;
    }

    ri = &buffer.ri;
    if (ri->header.dwType != RIM_TYPEMOUSE)
        return;

    const RAWMOUSE *rm = &ri->data.mouse;
    if (raw_reports)
        (*raw_reports)++;

    // Coalesce pure relative motion bursts (1-8 kHz mice) into one batch per poll
    // while immediately flushing before any button/wheel edge to preserve exact order.
    if (win.mouse.mode.relative_motion &&
        rm->usButtonFlags == 0 &&
        !(rm->usFlags & MOUSE_MOVE_ABSOLUTE)) {
        IN_MouseCoalesce_Accumulate(batch, (int)rm->lLastX, (int)rm->lLastY);
        return;
    }

    flush_raw_mouse_batch(batch, coalesced_batches);
    raw_mouse_event(rm);
    if (coalesced_batches)
        (*coalesced_batches)++;
}

static void raw_input_event(HRAWINPUT handle)
{
    union {
        RAWINPUT ri;
        BYTE raw[64];
    } buffer;
    UINT len, ret;
    PRAWINPUT ri;

    len = sizeof(buffer);
    ret = GetRawInputData(handle, RID_INPUT, &buffer, &len, sizeof(RAWINPUTHEADER));
    if (ret == (UINT)-1) {
        Com_EPrintf("GetRawInputData failed with error %#lx\n", GetLastError());
        return;
    }

    ri = &buffer.ri;
    if (ri->header.dwType == RIM_TYPEMOUSE) {
        raw_mouse_event(&ri->data.mouse);
    }
}

static void Win_GetMinimumWindowSize(HWND wnd, int *out_w, int *out_h)
{
    DWORD style = (DWORD)GetWindowLong(wnd, GWL_STYLE);
    DWORD ex_style = (DWORD)GetWindowLong(wnd, GWL_EXSTYLE);
    UINT dpi = Win_GetWindowDpi(wnd);

    RECT rc;
    rc.left = 0;
    rc.top = 0;
    rc.right = MulDiv(320, (int)dpi, USER_DEFAULT_SCREEN_DPI);
    rc.bottom = MulDiv(240, (int)dpi, USER_DEFAULT_SCREEN_DPI);

    Win_AdjustWindowRectForDpi(&rc, style, ex_style, dpi);

    if (out_w)
        *out_w = rc.right - rc.left;
    if (out_h)
        *out_h = rc.bottom - rc.top;
}

static void pos_changing_event(HWND wnd, WINDOWPOS *pos)
{
    if (win.flags & QVF_FULLSCREEN)
        return;

    if (!(pos->flags & SWP_NOSIZE)) {
        int min_w = 320, min_h = 240;
        Win_GetMinimumWindowSize(wnd, &min_w, &min_h);
        pos->cx = max(pos->cx, min_w);
        pos->cy = max(pos->cy, min_h);
    }

    // Snap borderless windowed drags within 10 pixels of the monitor work area.
    if (Win_IsBorderlessWindowed() && win.in_sizemove &&
        !(pos->flags & SWP_NOMOVE) && (pos->flags & SWP_NOSIZE) &&
        !IsIconic(wnd) && !IsZoomed(wnd)) {
        RECT wr;
        if (GetWindowRect(wnd, &wr)) {
            int w = wr.right - wr.left;
            int h = wr.bottom - wr.top;
            RECT proposed = { pos->x, pos->y, pos->x + w, pos->y + h };
            HMONITOR mon = MonitorFromRect(&proposed, MONITOR_DEFAULTTONEAREST);
            MONITORINFO mi;
            memset(&mi, 0, sizeof(mi));
            mi.cbSize = sizeof(mi);
            if (mon && GetMonitorInfoA(mon, &mi)) {
                const int snap = 10;
                if (abs(pos->x - mi.rcWork.left) <= snap)
                    pos->x = mi.rcWork.left;
                else if (abs((pos->x + w) - mi.rcWork.right) <= snap)
                    pos->x = mi.rcWork.right - w;

                if (abs(pos->y - mi.rcWork.top) <= snap)
                    pos->y = mi.rcWork.top;
                else if (abs((pos->y + h) - mi.rcWork.bottom) <= snap)
                    pos->y = mi.rcWork.bottom - h;
            }
        }
    }
}

static void pos_changed_event(HWND wnd, const WINDOWPOS *pos)
{
    RECT rc, client_rc;

    if (IsIconic(wnd)) {
        if (win.active != ACT_MINIMIZED) {
            win.active = ACT_MINIMIZED;
            CL_Activate(ACT_MINIMIZED);
        }
        return;
    }

    if (win.active == ACT_MINIMIZED && !win.headless && !Com_IsHeadless() && IsWindowVisible(wnd)) {
        active_t next = (GetActiveWindow() == wnd) ? ACT_ACTIVATED : ACT_RESTORED;
        win.active = next;
        CL_Activate(next);
    }

    // get window position
    GetWindowRect(wnd, &rc);

    // get size of client area
    GetClientRect(wnd, &client_rc);
    int cw = client_rc.right - client_rc.left;
    int ch = client_rc.bottom - client_rc.top;
    if (cw < 4 || ch < 4)
        return;

    win.rc.x = rc.left;
    win.rc.y = rc.top;
    win.rc.width = cw;
    win.rc.height = ch;

    // get rectangle of client area in screen coordinates
    MapWindowPoints(wnd, NULL, (POINT *)&client_rc, 2);
    win.screen_rc = client_rc;
    win.center_x = (client_rc.right + client_rc.left) / 2;
    win.center_y = (client_rc.top + client_rc.bottom) / 2;

    // set mode_changed flags unless in full screen
    if (win.flags & QVF_FULLSCREEN)
        return;

    VID_SyncMaximizedState(IsZoomed(wnd) != FALSE);

    if (!pos) {
        win.mode_changed |= MODE_STYLE;
        return;
    }

    if (!(pos->flags & SWP_NOSIZE))
        win.mode_changed |= MODE_SIZE;

    if (!(pos->flags & SWP_NOMOVE)) {
        win.mode_changed |= MODE_POS;
        Win_HandleMonitorChangeGamma();
    }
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
        if (win.mouse.initialized &&
            !(win.mouse.raw_registered &&
              (win.mouse.raw_no_legacy || win.mouse.mode.relative_motion))) {
            mouse_wheel_event(GET_WHEEL_DELTA_WPARAM(wParam));
            return 0;
        }
        break;

    case WM_MOUSEHWHEEL:
        if (win.mouse.initialized &&
            !(win.mouse.raw_registered &&
              (win.mouse.raw_no_legacy || win.mouse.mode.relative_motion))) {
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
            if (VID_ShouldInhibitScreenSaver(
                    r_inhibitScreenSaver ? r_inhibitScreenSaver->integer : 1,
                    win.active == ACT_ACTIVATED && !Com_IsHeadless(),
                    win.active == ACT_MINIMIZED))
                return FALSE;
            break;
        case SC_MAXIMIZE:
            if (Win_IsBorderlessWindowed())
                break; // default maximize
            if (!vid_fullscreen->integer)
                VID_ToggleFullscreen();
            return FALSE;
        }
        break;

    case WM_GETMINMAXINFO:
        if (!(win.flags & QVF_FULLSCREEN) && lParam) {
            MINMAXINFO *mmi = (MINMAXINFO *)lParam;
            int min_w = 320, min_h = 240;
            Win_GetMinimumWindowSize(hWnd, &min_w, &min_h);
            mmi->ptMinTrackSize.x = max(mmi->ptMinTrackSize.x, min_w);
            mmi->ptMinTrackSize.y = max(mmi->ptMinTrackSize.y, min_h);
            return 0;
        }
        break;

    case WM_ENTERSIZEMOVE:
        win.in_sizemove = true;
        break;

    case WM_EXITSIZEMOVE:
        win.in_sizemove = false;
        Win_RecoverWindowPlacement();
        VID_CompleteWindowResize();
        break;

    case WM_NCHITTEST:
        if (!(win.flags & QVF_FULLSCREEN) && Win_IsBorderlessWindowed() &&
            !win.mouse.mode.relative_motion && !Com_IsHeadless()) {
            LRESULT hit = DefWindowProc(hWnd, uMsg, wParam, lParam);
            if (hit == HTCLIENT && (GetKeyState(VK_MENU) & 0x8000))
                return HTCAPTION;
            return hit;
        }
        break;

    case WM_TIMER:
        if (wParam == WIN_TIMER_TOPMOST) {
            KillTimer(hWnd, WIN_TIMER_TOPMOST);
            if (win.exclusive_fullscreen && win.active == ACT_ACTIVATED &&
                !IsIconic(hWnd) && !Com_IsHeadless()) {
                SetWindowPos(hWnd, HWND_TOPMOST, 0, 0, 0, 0,
                             SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
            }
            return 0;
        }
        if (wParam == WIN_TIMER_GAMMA) {
            KillTimer(hWnd, WIN_TIMER_GAMMA);
            if ((win.flags & QVF_GAMMARAMP) && win.active == ACT_ACTIVATED &&
                win.gamma_baseline_valid) {
                bool del = false;
                HDC dc = Win_OpenDisplayDC(win.gamma_device, &del);
                if (dc) {
                    if (SetDeviceGammaRamp(dc, win.gamma_cust))
                        win.gamma_applied = true;
                    Win_CloseDisplayDC(dc, del);
                }
            }
            return 0;
        }
        break;

    case WM_POWERBROADCAST:
        if (wParam == PBT_APMSUSPEND) {
            Win_SetScreenSaverInhibit(false);
            if (win.active != ACT_MINIMIZED) {
                win.active = ACT_MINIMIZED;
                CL_Activate(ACT_MINIMIZED);
            }
            return TRUE;
        }
        if (wParam == PBT_APMRESUMEAUTOMATIC || wParam == PBT_APMRESUMESUSPEND) {
            win_cached_displays_valid = false;
            win.display_topology_dirty = true;
            VID_UpdatePowerAndFocusPolicies();
            return TRUE;
        }
        break;

    case WM_DESTROY:
        KillTimer(hWnd, WIN_TIMER_TOPMOST);
        KillTimer(hWnd, WIN_TIMER_GAMMA);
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
        WCHAR utf16_units[4];
        int unit_count = 0;

        if (win.mouse.dbcs_lead && wParam <= 0xFFu) {
            /* Complete pending CP_ACP DBCS pair (trail bytes may be 0x40..0x7E in Shift-JIS/Big5/GBK). */
            char mb[2] = { (char)win.mouse.dbcs_lead, (char)(BYTE)wParam };
            win.mouse.dbcs_lead = 0;
            unit_count = MultiByteToWideChar(CP_ACP, MB_ERR_INVALID_CHARS, mb, 2, utf16_units, 4);
        } else if (wParam < 0x80u) {
            win.mouse.dbcs_lead = 0;
            utf16_units[0] = (WCHAR)wParam;
            unit_count = 1;
        } else if (wParam <= 0xFFu) {
            /* Window is registered via RegisterClassExA, so WM_CHAR carries CP_ACP bytes. */
            BYTE b = (BYTE)wParam;
            if (IsDBCSLeadByte(b)) {
                win.mouse.dbcs_lead = b;
            } else {
                char mb[1] = { (char)b };
                unit_count = MultiByteToWideChar(CP_ACP, MB_ERR_INVALID_CHARS, mb, 1, utf16_units, 4);
            }
        } else {
            win.mouse.dbcs_lead = 0;
            utf16_units[0] = (WCHAR)wParam;
            unit_count = 1;
        }

        for (int ui = 0; ui < unit_count; ui++) {
            uint32_t codepoint = 0;
            if (IN_Utf16Decoder_Consume(&win.mouse.utf16, (uint16_t)utf16_units[ui], &codepoint) &&
                codepoint >= 32u &&
                (codepoint < 127u || ((Key_GetDest() & KEY_MENU) && UI_Modern_IsActive()))) {
                Key_CharEvent((int)codepoint);
            }
        }
        return FALSE;
    }

    case WM_UNICHAR:
        if (wParam == UNICODE_NOCHAR)
            return TRUE;
        if (wParam >= 32u &&
            (wParam < 127u || ((Key_GetDest() & KEY_MENU) && UI_Modern_IsActive()))) {
            Key_CharEvent((int)wParam);
        }
        return FALSE;

    case WM_ERASEBKGND:
        if (win.flags & QVF_FULLSCREEN)
            return FALSE;
        break;

    case WM_DPICHANGED:
        if (!(win.flags & QVF_FULLSCREEN) && !Com_IsHeadless() && lParam) {
            const RECT *suggested = (const RECT *)lParam;
            int w = suggested->right - suggested->left;
            int h = suggested->bottom - suggested->top;
            if (w > 0 && h > 0) {
                vid_display_info_t displays[VID_MAX_DISPLAYS];
                int display_count = Win_GetDisplays(displays, VID_MAX_DISPLAYS);
                vid_window_pos_t pos = { suggested->left, suggested->top };
                if (display_count > 0) {
                    pos = VID_ConstrainWindowToDisplays(
                        pos, w, h, (vid_window_insets_t){ 0, 0, 0, 0 },
                        displays, display_count, -1, NULL);
                }
                SetWindowPos(hWnd, NULL, pos.x, pos.y, w, h,
                             SWP_NOZORDER | SWP_NOACTIVATE);
            }
        }
        Win_UpdateIcon();
        win.mode_changed |= MODE_SIZE | MODE_POS;
        return 0;

    case WM_SETTINGCHANGE:
        if (wParam == SPI_SETWORKAREA && !(win.flags & QVF_FULLSCREEN))
            win.mode_changed |= MODE_RECOVER;
        break;

    case WM_DISPLAYCHANGE:
        win_cached_displays_valid = false;
        win.display_topology_dirty = true;
        if (!(win.flags & QVF_FULLSCREEN))
            win.mode_changed |= MODE_RECOVER;
        Win_HandleMonitorChangeGamma();
        if (win.flags & QVF_GAMMARAMP)
            SetTimer(hWnd, WIN_TIMER_GAMMA, 150, NULL);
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
    MSG        pending_move;
    bool       has_pending_move = false;
    uint32_t   poll_raw_reports = 0;
    uint32_t   poll_coalesced_batches = 0;
    in_mouse_coalesce_batch_t raw_batch;

    IN_MouseCoalesce_BeginBatch(&raw_batch);
    win.lastMsgTime = Sys_Milliseconds();
    while (PeekMessage(&msg, NULL, 0, 0, PM_REMOVE)) {
        if (msg.message == WM_QUIT) {
            Com_Quit(NULL, ERR_DISCONNECT);
            break;
        }

        // Coalesce high-rate WM_INPUT relative mouse packets in place (1-8 kHz mice)
        if (msg.message == WM_INPUT && msg.wParam == RIM_INPUT &&
            win.mouse.initialized && win.mouse.raw_registered) {
            raw_input_event_coalesced((HRAWINPUT)msg.lParam, &raw_batch,
                                      &poll_raw_reports, &poll_coalesced_batches);
            DefWindowProc(msg.hwnd, msg.message, msg.wParam, msg.lParam);
            continue;
        }

        // Coalesce consecutive WM_MOUSEMOVE bursts in menu/absolute mode while
        // flushing immediately before any click, wheel, or key message.
        if (msg.message == WM_MOUSEMOVE && win.mouse.initialized && !Com_IsHeadless()) {
            pending_move = msg;
            has_pending_move = true;
            poll_raw_reports++;
            continue;
        }

        flush_raw_mouse_batch(&raw_batch, &poll_coalesced_batches);
        if (has_pending_move) {
            DispatchMessage(&pending_move);
            has_pending_move = false;
            poll_coalesced_batches++;
        }

        TranslateMessage(&msg);
        DispatchMessage(&msg);
    }

    flush_raw_mouse_batch(&raw_batch, &poll_coalesced_batches);
    if (has_pending_move) {
        DispatchMessage(&pending_move);
        poll_coalesced_batches++;
    }
    if (poll_raw_reports > 0) {
        IN_RecordMouseCoalesceBatch(poll_raw_reports, poll_coalesced_batches, Sys_Microseconds());
    }

    if (win.display_topology_dirty) {
        win.display_topology_dirty = false;
        VID_NotifyDisplayTopologyChanged();
    }

    if (win.mode_changed) {
        if (win.mode_changed & MODE_REPOSITION) {
            Win_SetPosition();
        } else if (win.mode_changed & MODE_RECOVER) {
            Win_RecoverWindowPlacement();
        }
        if (win.mode_changed & (MODE_SIZE | MODE_POS | MODE_STYLE)) {
            if (win.wnd && !IsIconic(win.wnd) && !IsZoomed(win.wnd)) {
                VID_SetGeometry(&win.rc);
                if (!(win.flags & QVF_FULLSCREEN)) {
                    vid_display_info_t displays[VID_MAX_DISPLAYS];
                    int display_count = Win_GetDisplays(displays, VID_MAX_DISPLAYS);
                    if (display_count > 1) {
                        vid_window_bounds_t rect = {
                            win.screen_rc.left, win.screen_rc.top,
                            max(win.rc.width, 1), max(win.rc.height, 1)
                        };
                        int idx = VID_SelectDisplayForRect(rect, displays, display_count, -1);
                        if (idx >= 0)
                            VID_SyncDisplayIndexFromWindow(idx);
                    }
                }
            }
            if (!Com_IsHeadless() &&
                win.mouse.mode.relative_motion &&
                win.mouse.mode.confine_to_window) {
                ClipCursor(&win.screen_rc);
            }
        }
        if (win.mode_changed & MODE_SIZE) {
            VID_NotifyWindowResize(win.rc.width, win.rc.height, win.flags, true);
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

static void win_noborder_changed(cvar_t *self)
{
    Cvar_ClampInteger(self, 0, 1);
    if (r_noborder && r_noborder->integer != self->integer) {
        xchanged_t saved = r_noborder->changed;
        r_noborder->changed = NULL;
        Cvar_SetByVar(r_noborder, self->integer ? "1" : "0", FROM_CODE);
        r_noborder->changed = saved;
    }
    win_style_changed(self);
}

bool Win_IsHeadless(void)
{
    return win.headless;
}

void Win_SetScreenSaverInhibit(bool inhibit)
{
    if (win.headless || Com_IsHeadless())
        inhibit = false;

    if (inhibit) {
        if (!win.screensaver_inhibited) {
            SetThreadExecutionState(ES_CONTINUOUS | ES_DISPLAY_REQUIRED);
            win.screensaver_inhibited = true;
        }
    } else if (win.screensaver_inhibited) {
        SetThreadExecutionState(ES_CONTINUOUS);
        win.screensaver_inhibited = false;
    }
}

void Win_FlashWindow(bool urgent)
{
    if (win.headless || Com_IsHeadless() || !win.wnd)
        return;

    FLASHWINFO fi;
    memset(&fi, 0, sizeof(fi));
    fi.cbSize = sizeof(fi);
    fi.hwnd = win.wnd;
    fi.dwFlags = FLASHW_TRAY | FLASHW_TIMERNOFG;
    fi.uCount = urgent ? 3u : 1u;
    fi.dwTimeout = 0;
    FlashWindowEx(&fi);
}

void Win_CenterWindow(void)
{
    if (win.headless || Com_IsHeadless() || !win.wnd || (win.flags & QVF_FULLSCREEN))
        return;
    if (IsIconic(win.wnd))
        return;
    if (IsZoomed(win.wnd))
        ShowWindow(win.wnd, SW_RESTORE);

    vid_display_info_t displays[VID_MAX_DISPLAYS];
    int count = Win_GetDisplays(displays, VID_MAX_DISPLAYS);
    if (count <= 0)
        return;

    RECT wr;
    if (!GetWindowRect(win.wnd, &wr))
        return;
    int outer_w = wr.right - wr.left;
    int outer_h = wr.bottom - wr.top;
    if (outer_w <= 0 || outer_h <= 0)
        return;

    int target_idx = VID_GetDisplayIndex();
    if (target_idx < 0 || target_idx >= count)
        target_idx = 0;

    vid_window_pos_t pos = VID_CenterWindowOnDisplay(
        outer_w, outer_h, (vid_window_insets_t){ 0, 0, 0, 0 },
        displays, count, target_idx, NULL);
    SetWindowPos(win.wnd, NULL, pos.x, pos.y, 0, 0,
                 SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
}

void Win_SetMaximized(bool maximized)
{
    if (win.headless || Com_IsHeadless() || !win.wnd || (win.flags & QVF_FULLSCREEN))
        return;
    ShowWindow(win.wnd, maximized ? SW_MAXIMIZE : SW_RESTORE);
    VID_SyncMaximizedState(maximized);
}

bool Win_IsMaximized(void)
{
    if (!win.wnd || (win.flags & QVF_FULLSCREEN))
        return false;
    return IsZoomed(win.wnd) != FALSE;
}

bool Win_GetWindowHdrState(bool *hdr_enabled, float *sdr_white_nits, float *hdr_headroom)
{
    char dev[CCHDEVICENAME];
    if (!Win_GetWindowMonitorDevice(win.wnd, dev, sizeof(dev)))
        return false;

    vid_display_info_t displays[VID_MAX_DISPLAYS];
    int count = Win_GetDisplays(displays, VID_MAX_DISPLAYS);
    for (int i = 0; i < count; i++) {
        if (!Q_stricmp(displays[i].name, dev)) {
            if (hdr_enabled)
                *hdr_enabled = displays[i].hdr_enabled;
            if (sdr_white_nits)
                *sdr_white_nits = displays[i].sdr_white_nits;
            if (hdr_headroom)
                *hdr_headroom = displays[i].hdr_headroom > 1.0f ? displays[i].hdr_headroom : 1.0f;
            return displays[i].hdr_supported || displays[i].hdr_enabled || displays[i].sdr_white_nits > 0.0f;
        }
    }
    return false;
}

/*
============
Win_Init
============
*/
static bool Win_InitFailed(const char *operation)
{
    DWORD error = GetLastError();
    Com_SetLastError(va("%s failed (%lu): %s", operation, error, Sys_ErrorString(error)));
    Com_EPrintf("%s\n", Com_GetLastError());
    Win_Shutdown();
    return false;
}

bool Win_Init(void)
{
    WNDCLASSEXA wc;

    win_cached_displays_valid = false;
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
    if (r_noborder && r_noborder->integer && !win_noborder->integer) {
        Cvar_SetByVar(win_noborder, "1", FROM_CODE);
    } else if (win_noborder->integer && r_noborder && !r_noborder->integer) {
        Cvar_SetByVar(r_noborder, "1", FROM_CODE);
    }
    win_noborder->changed = win_noborder_changed;

    win_disablewinkey_changed(win_disablewinkey);

    HMODULE user32 = GetModuleHandleA("user32.dll");
    if (user32) {
        win.GetDpiForWindow =
            (UINT (WINAPI *)(HWND))(uintptr_t)GetProcAddress(user32, "GetDpiForWindow");
        win.AdjustWindowRectExForDpi =
            (BOOL (WINAPI *)(LPRECT, DWORD, BOOL, DWORD, UINT))(uintptr_t)GetProcAddress(
                user32, "AdjustWindowRectExForDpi");
    }
    win.shcore_module = LoadLibraryA("shcore.dll");
    if (win.shcore_module) {
        win.GetDpiForMonitor =
            (HRESULT (WINAPI *)(HMONITOR, int, UINT *, UINT *))(uintptr_t)GetProcAddress(
                win.shcore_module, "GetDpiForMonitor");
    }

    // register the frame class
    memset(&wc, 0, sizeof(wc));
    wc.cbSize = sizeof(wc);
    // The rendering context retains this DC across messages and frame swaps.
    wc.style = CS_OWNDC;
    wc.lpfnWndProc = Win_MainWndProc;
    wc.hInstance = hGlobalInstance;
    wc.hIcon = LoadImage(hGlobalInstance, MAKEINTRESOURCE(IDI_APP),
                         IMAGE_ICON, 32, 32, LR_SHARED);
    wc.hIconSm = LoadImage(hGlobalInstance, MAKEINTRESOURCE(IDI_APP),
                           IMAGE_ICON, 16, 16, LR_SHARED);
    wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    wc.hbrBackground = GetStockObject(BLACK_BRUSH);
    wc.lpszClassName = WINDOW_CLASS_NAME;

    win.window_class = RegisterClassExA(&wc);
    if (!win.window_class)
        return Win_InitFailed("RegisterClassExA");

    // create the window (never steal focus or appear on desktop in headless/windowless mode)
    DWORD ex_style = win.headless ? (WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW) : 0;
    // Give the driver a drawable before Win_SetMode applies the final style and size.
    win.wnd = CreateWindowExA(ex_style, WINDOW_CLASS_NAME, PRODUCT,
                              WS_POPUP | WS_CLIPSIBLINGS | WS_CLIPCHILDREN,
                              0, 0, 1, 1, NULL, NULL, hGlobalInstance, NULL);
    if (!win.wnd)
        return Win_InitFailed("CreateWindowExA");

    win.dc = GetDC(win.wnd);
    if (!win.dc)
        return Win_InitFailed("GetDC");

    static bool gamma_atexit_registered;
    if (!gamma_atexit_registered) {
        atexit(Win_EmergencyRestoreGamma);
        gamma_atexit_registered = true;
    }

    // init hardware gamma ONLY when explicitly requested (vid_hwgamma 1 and r_ignorehwgamma 0)
    int ignore_hw = r_ignorehwgamma ? r_ignorehwgamma->integer : 1;
    if (VID_ShouldUseHardwareGamma(vid_hwgamma->integer, ignore_hw)) {
        if (Win_IsRemoteSession()) {
            Com_Printf("...skipping hardware gamma on remote desktop (RDP) session; using shader gamma\n");
            Cvar_Set("vid_hwgamma", "0");
        } else {
            char mon_dev[CCHDEVICENAME];
            Win_GetWindowMonitorDevice(win.wnd, mon_dev, sizeof(mon_dev));
            if (Win_SampleHardwareGammaBaseline(mon_dev)) {
                Com_DPrintf("...enabling hardware gamma on display %s\n",
                            mon_dev[0] ? mon_dev : "primary");
                win.flags |= QVF_GAMMARAMP;
                memcpy(win.gamma_cust, win.gamma_orig, sizeof(win.gamma_cust));
            } else {
                Com_Printf("...hardware gamma unsupported or broken LUT; using shader gamma\n");
                Cvar_Set("vid_hwgamma", "0");
            }
        }
    }
    return true;
}

void Win_FatalShutdown(void)
{
    ClipCursor(NULL);
    Win_SetSystemCursorVisible(true);
    Win_SetScreenSaverInhibit(false);
    Win_EmergencyRestoreGamma();
}

/*
============
Win_Shutdown
============
*/
void Win_Shutdown(void)
{
    win_cached_displays_valid = false;
    Win_ShutdownMouse();
    if (win.wnd && !win.headless) {
        ClipCursor(NULL);
        Win_SetSystemCursorVisible(true);
    }
    Win_SetScreenSaverInhibit(false);
    Win_RestoreHardwareGamma();
    Win_EnableAltTab();

    if (win_noalttab)
        win_noalttab->changed = NULL;
    if (win_disablewinkey)
        win_disablewinkey->changed = NULL;
    if (win_noresize)
        win_noresize->changed = NULL;
    if (win_notitle)
        win_notitle->changed = NULL;
    if (win_alwaysontop)
        win_alwaysontop->changed = NULL;
    if (win_noborder)
        win_noborder->changed = NULL;

    if (win.wnd) {
        KillTimer(win.wnd, WIN_TIMER_TOPMOST);
        KillTimer(win.wnd, WIN_TIMER_GAMMA);
    }

    // DestroyWindow releases the private CS_OWNDC device context.
    if (win.wnd) {
        win.dc = NULL;
        DestroyWindow(win.wnd);
        win.wnd = NULL;
    }

    if (win.icon_big) {
        DestroyIcon(win.icon_big);
        win.icon_big = NULL;
    }
    if (win.icon_small) {
        DestroyIcon(win.icon_small);
        win.icon_small = NULL;
    }

    if (win.window_class)
        UnregisterClassA(WINDOW_CLASS_NAME, hGlobalInstance);

    if (win.shcore_module) {
        FreeLibrary(win.shcore_module);
        win.shcore_module = NULL;
    }

    if (win.kbdHook) {
        UnhookWindowsHookEx(win.kbdHook);
    }

    Win_ResetExclusiveDisplay();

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
