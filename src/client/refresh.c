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

// Main windowed and fullscreen graphics interface module. This module
// is used for both the software and OpenGL rendering versions of the
// Quake refresh engine.


#include "client.h"
#include "client/ui_modern.h"
#include "common/async.h"
#include "common/game_profile.h"
#include "renderer/cvar_sync.h"

// Console variables that we need to access from this module
cvar_t      *vid_geometry;
cvar_t      *vid_modelist;
cvar_t      *vid_fullscreen;
cvar_t      *_vid_fullscreen;
cvar_t      *vid_display;
cvar_t      *cl_gameIcon;
cvar_t      *r_ignorehwgamma;
cvar_t      *r_noFastRestart;
cvar_t      *r_noborder;
cvar_t      *r_displayRefresh;
cvar_t      *r_centerWindow;
cvar_t      *r_inhibitScreenSaver;
cvar_t      *r_minimizeOnFocusLoss;
cvar_t      *cl_flashWindow;
cvar_t      *vid_maximized;

const vid_driver_t  *vid;

#define MODE_GEOMETRY   1
#define MODE_FULLSCREEN 2
#define MODE_MODELIST   4
#define MODE_DISPLAY    8
#define MODE_NOBORDER   16
#define MODE_REFRESH    32

static int  mode_changed;
static bool vid_cmds_registered;
static bool vid_display_move_pending;
static bool vid_window_occluded;
static vid_resize_scheduler_t vid_resize_scheduler;

/*
==========================================================================

HELPER FUNCTIONS

==========================================================================
*/

// 640x480 800x600 1024x768
// 640x480@75
// 640x480@75:32
// 640x480:32@75
bool VID_GetFullscreen(vrect_t *rc, int *freq_p, int *depth_p)
{
    unsigned long w, h, freq, depth;
    char *s;
    int mode;

    // fill in default parameters
    rc->x = 0;
    rc->y = 0;
    rc->width = 640;
    rc->height = 480;

    if (freq_p)
        *freq_p = 0;
    if (depth_p)
        *depth_p = 0;

    if (!vid_modelist || !vid_fullscreen || vid_fullscreen->integer <= 0)
        return false;

    s = vid_modelist->string;
    while (Q_isspace(*s))
        s++;
    if (!*s)
        return false;

    mode = 1;
    while (1) {
        if (!strncmp(s, "desktop", 7) && (!s[7] || Q_isspace(s[7]))) {
            s += 7;
            w = h = freq = depth = 0;
        } else if (!strncmp(s, "borderless", 10) && (!s[10] || Q_isspace(s[10]))) {
            s += 10;
            w = h = freq = depth = 0;
        } else {
            w = strtoul(s, &s, 10);
            if (*s != 'x' && *s != 'X') {
                Com_DPrintf("Mode %d is malformed\n", mode);
                return false;
            }
            h = strtoul(s + 1, &s, 10);
            freq = depth = 0;
            if (*s == '@') {
                freq = strtoul(s + 1, &s, 10);
                if (*s == ':') {
                    depth = strtoul(s + 1, &s, 10);
                }
            } else if (*s == ':') {
                depth = strtoul(s + 1, &s, 10);
                if (*s == '@') {
                    freq = strtoul(s + 1, &s, 10);
                }
            }
        }
        if (mode == vid_fullscreen->integer) {
            break;
        }
        while (Q_isspace(*s))
            s++;
        if (!*s) {
            Com_DPrintf("Mode %d not found\n", vid_fullscreen->integer);
            return false;
        }
        mode++;
    }

    // sanity check
    if (w < 320 || w > 16384 || h < 240 || h > 16384 || freq > 1000 || depth > 32) {
        Com_DPrintf("Mode %lux%lu@%lu:%lu doesn't look sane\n", w, h, freq, depth);
        return false;
    }

    rc->width = w;
    rc->height = h;

    if (freq_p)
        *freq_p = freq;
    if (depth_p)
        *depth_p = depth;

    return true;
}

vid_display_mode_t VID_GetDisplayMode(void)
{
    if (!vid_fullscreen || vid_fullscreen->integer == 0)
        return VID_MODE_WINDOWED;
    if (vid_fullscreen->integer < 0)
        return VID_MODE_BORDERLESS;

    vrect_t rc;
    if (VID_GetFullscreen(&rc, NULL, NULL))
        return VID_MODE_EXCLUSIVE;

    return VID_MODE_BORDERLESS;
}

int VID_GetDisplayIndex(void)
{
    if (!vid_display || vid_display->integer < 0)
        return 0;
    return vid_display->integer;
}

int VID_GetEffectiveRefreshRate(int mode_freq)
{
    if (r_displayRefresh && r_displayRefresh->integer > 0)
        return r_displayRefresh->integer;
    return mode_freq > 0 ? mode_freq : 0;
}

bool VID_IsDisplayMovePending(void)
{
    return vid_display_move_pending;
}

float VID_GetDpiScaleFloat(void)
{
    if (vid && vid->get_dpi_scale_float)
        return VID_NormalizeDpiScale(vid->get_dpi_scale_float());
    if (vid && vid->get_dpi_scale)
        return VID_NormalizeDpiScale((float)vid->get_dpi_scale());
    return 1.0f;
}

void VID_NotifyWindowResize(int width, int height, int flags, bool preserve_window)
{
    if (!cls.ref_initialized)
        return;

    VID_ResizeScheduler_Notify(&vid_resize_scheduler, Sys_Milliseconds(),
                               width, height, flags, preserve_window);
}

void VID_CompleteWindowResize(void)
{
    VID_ResizeScheduler_Complete(&vid_resize_scheduler, Sys_Milliseconds());
}

void VID_CancelWindowResize(void)
{
    VID_ResizeScheduler_Reset(&vid_resize_scheduler);
}

int VID_GetDisplays(vid_display_info_t *out, int max_displays)
{
    if (!out || max_displays <= 0)
        return 0;

    if (vid && vid->get_displays) {
        int count = vid->get_displays(out, max_displays);
        if (count > 0) {
            VID_SortDisplaysPrimaryFirst(out, count);
            return count;
        }
    }

    memset(&out[0], 0, sizeof(out[0]));
    out[0].index = 0;
    out[0].width = 1920;
    out[0].height = 1080;
    out[0].work_width = 1920;
    out[0].work_height = 1080;
    out[0].primary = true;
    Q_strlcpy(out[0].name, "Primary Display", sizeof(out[0].name));
    return 1;
}

void VID_UpdateIcon(void)
{
    if (vid && vid->update_icon)
        vid->update_icon();
}

static void VID_RefreshModelistForDisplay(void)
{
    if (!vid || !vid->get_mode_list || !vid_modelist)
        return;

    char *modelist = vid->get_mode_list();
    if (modelist) {
        xchanged_t saved = vid_modelist->changed;
        vid_modelist->changed = NULL;
        Cvar_SetByVar(vid_modelist, modelist, FROM_CODE);
        vid_modelist->changed = saved;
        Z_Free(modelist);
    }
}

void VID_NotifyDisplayTopologyChanged(void)
{
    if (!cls.ref_initialized || !vid)
        return;

    vid_display_info_t displays[VID_MAX_DISPLAYS];
    int count = VID_GetDisplays(displays, VID_MAX_DISPLAYS);
    if (vid_display && count > 0 && vid_display->integer >= count) {
        Com_Printf("Display %d is no longer available; switching vid_display to 0.\n",
                   vid_display->integer);
        xchanged_t saved = vid_display->changed;
        vid_display->changed = NULL;
        Cvar_SetByVar(vid_display, "0", FROM_CODE);
        vid_display->changed = saved;
    }

    VID_RefreshModelistForDisplay();
    VID_UpdatePowerAndFocusPolicies();
    R_OnDisplayTopologyChanged();
    UI_OnDisplaysChanged();
}

void VID_UpdatePowerAndFocusPolicies(void)
{
    if (!cls.ref_initialized || !vid)
        return;

    if (vid->set_screensaver_inhibit) {
        bool focused = (cls.active == ACT_ACTIVATED) && !Com_IsHeadless();
        bool minimized = (cls.active == ACT_MINIMIZED);
        int enabled = r_inhibitScreenSaver ? r_inhibitScreenSaver->integer : 1;
        vid->set_screensaver_inhibit(
            VID_ShouldInhibitScreenSaver(enabled, focused, minimized));
    }

    if (vid->set_minimize_on_focus_loss) {
        vid_display_info_t displays[VID_MAX_DISPLAYS];
        int count = VID_GetDisplays(displays, VID_MAX_DISPLAYS);
        int policy = r_minimizeOnFocusLoss ? r_minimizeOnFocusLoss->integer : -1;
        vid->set_minimize_on_focus_loss(
            VID_ShouldMinimizeOnFocusLoss(policy, count, true));
    }
}

void VID_SyncDisplayIndexFromWindow(int display_index)
{
    if (!cls.ref_initialized || !vid_display)
        return;
    if (display_index < 0 || display_index >= VID_MAX_DISPLAYS)
        return;
    if (vid_display->integer == display_index)
        return;

    char buf[16];
    Q_snprintf(buf, sizeof(buf), "%d", display_index);
    xchanged_t saved = vid_display->changed;
    vid_display->changed = NULL;
    Cvar_SetByVar(vid_display, buf, FROM_CODE);
    vid_display->changed = saved;

    VID_RefreshModelistForDisplay();
    R_OnDisplayTopologyChanged();
    UI_OnDisplaysChanged();
}

void VID_SyncMaximizedState(bool maximized)
{
    if (!vid_maximized)
        return;
    int val = maximized ? 1 : 0;
    if (vid_maximized->integer == val)
        return;
    Cvar_SetInteger(vid_maximized, val, FROM_CODE);
}

void VID_NotifyWindowOccluded(bool occluded)
{
    if (vid_window_occluded == occluded)
        return;
    vid_window_occluded = occluded;
    CL_UpdateFrameTimes();
}

bool VID_IsWindowOccluded(void)
{
    return vid_window_occluded;
}

void VID_FlashWindow(bool urgent)
{
    if (Com_IsHeadless() || !cls.ref_initialized || !vid || !vid->flash_window)
        return;
    if (cls.active == ACT_ACTIVATED)
        return;
    if (cl_flashWindow && !cl_flashWindow->integer)
        return;
    vid->flash_window(urgent);
}

bool VID_GetActiveDisplayHdrState(bool *hdr_enabled, float *sdr_white_nits,
                                  float *hdr_headroom)
{
    bool enabled = false;
    float white = 0.0f;
    float headroom = 1.0f;
    bool ok = false;

    if (vid && vid->get_window_hdr_state &&
        vid->get_window_hdr_state(&enabled, &white, &headroom)) {
        ok = true;
    }

    vid_display_info_t displays[VID_MAX_DISPLAYS];
    int count = VID_GetDisplays(displays, VID_MAX_DISPLAYS);
    if (count > 0) {
        int idx = VID_GetDisplayIndex();
        if (idx < 0 || idx >= count)
            idx = 0;
        const vid_display_info_t *d = &displays[idx];
        if (!ok && (d->hdr_supported || d->hdr_enabled || d->sdr_white_nits > 0.0f)) {
            enabled = d->hdr_enabled;
            ok = true;
        }
        if (white <= 0.0f && d->sdr_white_nits > 0.0f)
            white = d->sdr_white_nits;
        if (headroom <= 1.0f && d->hdr_headroom > 1.0f)
            headroom = d->hdr_headroom;
    }

    if (hdr_enabled)
        *hdr_enabled = enabled;
    if (sdr_white_nits)
        *sdr_white_nits = white;
    if (hdr_headroom)
        *hdr_headroom = headroom;
    return ok;
}

float VID_GetEffectivePaperWhiteNits(float cvar_value)
{
    float os_white = 0.0f;
    if (cvar_value <= 0.0f) {
        VID_GetActiveDisplayHdrState(NULL, &os_white, NULL);
    }
    return VID_ResolvePaperWhiteNits(cvar_value, os_white);
}

bool VID_TryFastRestart(void)
{
    if (!cls.ref_initialized || !vid || !vid->set_mode)
        return false;

    if (r_noFastRestart && r_noFastRestart->integer)
        return false;

    // If any CVAR_REFRESH variable changed (renderer backend, video driver,
    // MSAA/pixel format, hardware gamma, HDR swapchain, etc.), require a full
    // window/context recreate.
    if (cvar_modified & CVAR_REFRESH)
        return false;

    bool restore_maximized = (VID_GetDisplayMode() == VID_MODE_WINDOWED) &&
                             ((vid->is_maximized && vid->is_maximized()) ||
                              (vid_maximized && vid_maximized->integer != 0));

    if (mode_changed & MODE_DISPLAY)
        VID_RefreshModelistForDisplay();

    VID_CancelWindowResize();
    vid->set_mode();
    if (restore_maximized && VID_GetDisplayMode() == VID_MODE_WINDOWED && vid->set_maximized)
        vid->set_maximized(true);
    if (vid_fullscreen && vid_fullscreen->integer)
        Cvar_Set("_vid_fullscreen", vid_fullscreen->string);

    VID_UpdateIcon();
    VID_UpdatePowerAndFocusPolicies();
    mode_changed = 0;
    vid_display_move_pending = false;

    const char *mode_name = "windowed";
    vid_display_mode_t dm = VID_GetDisplayMode();
    if (dm == VID_MODE_BORDERLESS)
        mode_name = "borderless";
    else if (dm == VID_MODE_EXCLUSIVE)
        mode_name = "exclusive";

    Com_Printf("vid_restart fast: reused existing window (mode=%s, display=%d).\n",
               mode_name, VID_GetDisplayIndex());
    return true;
}

static void VID_Minimize_f(void)
{
    if (Com_IsHeadless() || !cls.ref_initialized || !vid || !vid->minimize)
        return;

    vid->minimize();
}

static void VID_NextDisplay_f(void)
{
    if (Com_IsHeadless() || !cls.ref_initialized || !vid_display)
        return;

    vid_display_info_t displays[VID_MAX_DISPLAYS];
    int count = VID_GetDisplays(displays, VID_MAX_DISPLAYS);
    if (count <= 1) {
        Com_Printf("vid_nextDisplay: only 1 display detected.\n");
        return;
    }

    int cur = VID_GetDisplayIndex();
    int next = VID_NextDisplayIndex(cur, count);
    Com_Printf("Switching target display: %d -> %d (%s).\n",
               cur, next, displays[next].name[0] ? displays[next].name : "Display");
    Cvar_SetInteger(vid_display, next, FROM_CONSOLE);
}

static void VID_PrevDisplay_f(void)
{
    if (Com_IsHeadless() || !cls.ref_initialized || !vid_display)
        return;

    vid_display_info_t displays[VID_MAX_DISPLAYS];
    int count = VID_GetDisplays(displays, VID_MAX_DISPLAYS);
    if (count <= 1) {
        Com_Printf("vid_prevDisplay: only 1 display detected.\n");
        return;
    }

    int cur = VID_GetDisplayIndex();
    int prev = VID_PrevDisplayIndex(cur, count);
    Com_Printf("Switching target display: %d -> %d (%s).\n",
               cur, prev, displays[prev].name[0] ? displays[prev].name : "Display");
    Cvar_SetInteger(vid_display, prev, FROM_CONSOLE);
}

static void VID_Center_f(void)
{
    if (Com_IsHeadless() || !cls.ref_initialized || !vid)
        return;
    if (VID_GetDisplayMode() != VID_MODE_WINDOWED) {
        Com_Printf("vid_center: only applies in windowed mode.\n");
        return;
    }
    if (vid->center_window) {
        vid->center_window();
    } else if (vid->set_mode && r_centerWindow) {
        int prev = r_centerWindow->integer;
        xchanged_t saved = r_centerWindow->changed;
        r_centerWindow->changed = NULL;
        Cvar_SetInteger(r_centerWindow, 1, FROM_CODE);
        vid->set_mode();
        Cvar_SetInteger(r_centerWindow, prev, FROM_CODE);
        r_centerWindow->changed = saved;
    }
}

static void VID_Displays_f(void)
{
    vid_display_info_t displays[VID_MAX_DISPLAYS];
    int count = VID_GetDisplays(displays, VID_MAX_DISPLAYS);
    int policy = r_minimizeOnFocusLoss ? r_minimizeOnFocusLoss->integer : -1;
    const char *min_desc = policy < 0 ? "auto" : (policy > 0 ? "always" : "never");
    bool win_hdr = false;
    float win_white = 0.0f;
    float win_headroom = 1.0f;
    VID_GetActiveDisplayHdrState(&win_hdr, &win_white, &win_headroom);
    Com_Printf("Detected %d display(s) (active vid_display=%d, dpi=%.2fx, sleep_inhibit=%d, focus_minimize=%s, hdr=%s):\n",
               count, VID_GetDisplayIndex(), (double)VID_GetDpiScaleFloat(),
               r_inhibitScreenSaver ? r_inhibitScreenSaver->integer : 1, min_desc,
               win_hdr ? "on" : "off");
    for (int i = 0; i < count; i++) {
        const vid_display_info_t *d = &displays[i];
        char hdr_tag[48] = "";
        if (d->hdr_enabled) {
            if (d->sdr_white_nits > 0.0f) {
                Q_snprintf(hdr_tag, sizeof(hdr_tag), " [HDR white=%.0fnits]",
                           (double)d->sdr_white_nits);
            } else {
                Q_strlcpy(hdr_tag, " [HDR]", sizeof(hdr_tag));
            }
        } else if (d->hdr_supported) {
            Q_strlcpy(hdr_tag, " [HDR-capable]", sizeof(hdr_tag));
        }
        if (d->refresh_rate > 0) {
            Com_Printf("  [%d] %s%s: bounds=%dx%d@%dHz%+d%+d work=%dx%d%+d%+d%s\n",
                       d->index, d->name[0] ? d->name : "Display",
                       d->primary ? " (primary)" : "",
                       d->width, d->height, d->refresh_rate, d->x, d->y,
                       d->work_width, d->work_height, d->work_x, d->work_y, hdr_tag);
        } else {
            Com_Printf("  [%d] %s%s: bounds=%dx%d%+d%+d work=%dx%d%+d%+d%s\n",
                       d->index, d->name[0] ? d->name : "Display",
                       d->primary ? " (primary)" : "",
                       d->width, d->height, d->x, d->y,
                       d->work_width, d->work_height, d->work_x, d->work_y, hdr_tag);
        }
    }
}

// 640x480
// 640x480+0
// 640x480+0+0
// 640x480-100-100
bool VID_GetGeometry(vrect_t *rc)
{
    unsigned long w, h;
    long x, y;
    char *s;

    // fill in default parameters
    rc->x = 0;
    rc->y = 0;
    rc->width = 640;
    rc->height = 480;

    if (!vid_geometry)
        return false;

    s = vid_geometry->string;
    if (!*s)
        return false;

    w = strtoul(s, &s, 10);
    if (*s != 'x' && *s != 'X') {
        Com_DPrintf("Geometry string is malformed\n");
        return false;
    }
    h = strtoul(s + 1, &s, 10);
    x = y = 0;
    if (*s == '+' || *s == '-') {
        x = strtol(s, &s, 10);
        if (*s == '+' || *s == '-') {
            y = strtol(s, &s, 10);
        }
    }

    // sanity check
    if (w < 320 || w > 16384 || h < 240 || h > 16384) {
        Com_DPrintf("Geometry %lux%lu doesn't look sane\n", w, h);
        return false;
    }

    rc->x = x;
    rc->y = y;
    rc->width = w;
    rc->height = h;

    return true;
}

void VID_SetGeometry(const vrect_t *rc)
{
    char buffer[MAX_QPATH];

    if (!vid_geometry || !rc)
        return;

    bool include_pos = !(r_centerWindow && r_centerWindow->integer != 0);
    if (!VID_FormatWindowGeometry(rc->width, rc->height, include_pos,
                                  rc->x, rc->y, buffer, sizeof(buffer)))
        return;

    xchanged_t saved = vid_geometry->changed;
    vid_geometry->changed = NULL;
    Cvar_SetByVar(vid_geometry, buffer, FROM_CODE);
    vid_geometry->changed = saved;
}

void VID_ToggleFullscreen(void)
{
    if (Com_IsHeadless() || !vid_fullscreen || !_vid_fullscreen)
        return;

    if (!vid_fullscreen->integer) {
        if (!_vid_fullscreen->integer) {
            Cvar_Set("_vid_fullscreen", "1");
        }
        Cbuf_AddInputText(&cmd_buffer, "set vid_fullscreen $_vid_fullscreen\n");
    } else {
        Cbuf_AddInputText(&cmd_buffer, "set vid_fullscreen 0\n");
    }
}

/*
==========================================================================

LOADING / SHUTDOWN

==========================================================================
*/

#ifdef _WIN32
extern const vid_driver_t   vid_win32wgl;
#endif

#if USE_WIN32EGL
extern const vid_driver_t   vid_win32egl;
#endif

#if USE_WAYLAND
extern const vid_driver_t   vid_wayland;
#endif

#if USE_X11
extern const vid_driver_t   vid_x11;
#endif

#if USE_SDL
extern const vid_driver_t   vid_sdl;
#endif

static const vid_driver_t *const vid_drivers[] = {
#ifdef _WIN32
    &vid_win32wgl,
#endif
#if USE_WIN32EGL
    &vid_win32egl,
#endif
#if USE_WAYLAND
    &vid_wayland,
#endif
#if USE_X11
    &vid_x11,
#endif
#if USE_SDL
    &vid_sdl,
#endif
    NULL
};

/*
============
CL_RunResfresh
============
*/
void CL_RunRefresh(void)
{
    if (!cls.ref_initialized) {
        return;
    }

    vid->pump_events();

    if (mode_changed) {
        if (mode_changed & MODE_DISPLAY) {
            VID_RefreshModelistForDisplay();
            VID_CancelWindowResize();
            vid->set_mode();
        } else if (mode_changed & MODE_FULLSCREEN) {
            VID_CancelWindowResize();
            vid->set_mode();
            if (vid_fullscreen->integer) {
                Cvar_Set("_vid_fullscreen", vid_fullscreen->string);
            }
        } else {
            if (vid_fullscreen->integer) {
                if (mode_changed & (MODE_MODELIST | MODE_REFRESH)) {
                    VID_CancelWindowResize();
                    vid->set_mode();
                }
            } else {
                if (mode_changed & (MODE_GEOMETRY | MODE_NOBORDER)) {
                    VID_CancelWindowResize();
                    vid->set_mode();
                }
            }
        }
        mode_changed = 0;
        vid_display_move_pending = false;
        VID_UpdatePowerAndFocusPolicies();
    }

    if (cvar_modified & CVAR_REFRESH) {
        VID_CancelWindowResize();
        CL_RestartRefresh(true);
        cvar_modified &= ~CVAR_REFRESH;
    } else if (cvar_modified & CVAR_FILES) {
        VID_CancelWindowResize();
        CL_RestartRefresh(false);
        cvar_modified &= ~CVAR_FILES;
    } else {
        vid_resize_request_t resize_req;
        if (VID_ResizeScheduler_ConsumeIfReady(&vid_resize_scheduler,
                                               Sys_Milliseconds(),
                                               &resize_req)) {
            if (resize_req.width >= 4 && resize_req.height >= 4) {
                R_ModeChanged(resize_req.width, resize_req.height, resize_req.flags);
                SCR_ModeChanged();
            }
        }
    }
}

static void vid_geometry_changed(cvar_t *self)
{
    mode_changed |= MODE_GEOMETRY;
}

static void vid_fullscreen_changed(cvar_t *self)
{
    mode_changed |= MODE_FULLSCREEN;
}

static void vid_modelist_changed(cvar_t *self)
{
    mode_changed |= MODE_MODELIST;
}

static void vid_display_changed(cvar_t *self)
{
    Cvar_ClampInteger(self, 0, VID_MAX_DISPLAYS - 1);
    vid_display_move_pending = true;
    mode_changed |= MODE_DISPLAY;
}

static void r_noborder_changed(cvar_t *self)
{
    Cvar_ClampInteger(self, 0, 1);
    mode_changed |= MODE_NOBORDER;
}

static void r_displayRefresh_changed(cvar_t *self)
{
    Cvar_ClampInteger(self, 0, 1000);
    mode_changed |= MODE_REFRESH;
}

static void r_centerWindow_changed(cvar_t *self)
{
    Cvar_ClampInteger(self, 0, 1);
    if (self->integer)
        mode_changed |= MODE_GEOMETRY;
}

static void r_inhibitScreenSaver_changed(cvar_t *self)
{
    Cvar_ClampInteger(self, 0, 1);
    VID_UpdatePowerAndFocusPolicies();
}

static void r_minimizeOnFocusLoss_changed(cvar_t *self)
{
    Cvar_ClampInteger(self, -1, 1);
    VID_UpdatePowerAndFocusPolicies();
}

static void cl_gameIcon_changed(cvar_t *self)
{
    Cvar_ClampInteger(self, 0, 2);
    VID_UpdateIcon();
}

static void vid_driver_g(genctx_t *ctx)
{
    for (int i = 0; vid_drivers[i]; i++)
        Prompt_AddMatch(ctx, vid_drivers[i]->name);
}

static void r_renderer_g(genctx_t *ctx)
{
    Prompt_AddMatch(ctx, "opengl");
    if (R_VulkanCompiledIn()) {
        Prompt_AddMatch(ctx, "vulkan");
    }
}

static bool CL_TryInitVideoDrivers(cvar_t *vid_driver)
{
    int i;
    bool ok = false;

    for (i = 0; vid_drivers[i]; i++) {
        if (!strcmp(vid_drivers[i]->name, vid_driver->string)) {
            vid = vid_drivers[i];
            ok = R_Init(true);
            break;
        }
    }

    if (!vid_drivers[i] && vid_driver->string[0]) {
        Com_Printf("No such video driver: %s.\n"
                   "Available video drivers: ", vid_driver->string);
        for (int j = 0; vid_drivers[j]; j++) {
            if (j)
                Com_Printf(", ");
            Com_Printf("%s", vid_drivers[j]->name);
        }
        Com_Printf(".\n");
    }

    if (!ok) {
        int tried = i;
        for (i = 0; vid_drivers[i]; i++) {
            if (i == tried || !vid_drivers[i]->probe || !vid_drivers[i]->probe())
                continue;
            vid = vid_drivers[i];
            if ((ok = R_Init(true)))
                break;
        }
        if (ok) {
            Cvar_Reset(vid_driver);
        }
    }

    return ok;
}

/*
============
CL_InitRefresh
============
*/
void CL_InitRefresh(void)
{
    char *modelist;

    if (cls.ref_initialized) {
        return;
    }

    cvar_t *r_renderer = Cvar_Get("r_renderer", "opengl", CVAR_ARCHIVE | CVAR_REFRESH);
    r_renderer->generator = r_renderer_g;

    const char *requested = R_NormalizeRendererName(r_renderer->string);
    if (!R_SelectRenderer(requested) && !Q_strcasecmp(requested, "vulkan")) {
        Com_WPrintf("Falling back to OpenGL renderer.\n");
    }

    cvar_t *vid_ref = Cvar_Get("vid_ref", R_GetRendererName(), CVAR_ROM);
    cvar_t *r_ref = Cvar_Get("r_ref", R_GetRendererName(), CVAR_ROM);
    Cvar_SetByVar(vid_ref, R_GetRendererName(), FROM_CODE);
    Cvar_SetByVar(r_ref, R_GetRendererName(), FROM_CODE);

    // Create the video variables so we know how to start the graphics drivers
    cvar_t *vid_driver = Cvar_Get("vid_driver", "", CVAR_REFRESH);
    vid_driver->generator = vid_driver_g;
    vid_fullscreen = Cvar_Get("vid_fullscreen", "0", CVAR_ARCHIVE);
    _vid_fullscreen = Cvar_Get("_vid_fullscreen", "1", CVAR_ARCHIVE);
    vid_geometry = Cvar_Get("vid_geometry", VID_GEOMETRY, CVAR_ARCHIVE);
    vid_display = Cvar_Get("vid_display", "0", CVAR_ARCHIVE);
    Cvar_ClampInteger(vid_display, 0, VID_MAX_DISPLAYS - 1);
    cl_gameIcon = Cvar_Get("cl_gameIcon", "1", CVAR_ARCHIVE);
    Cvar_ClampInteger(cl_gameIcon, 0, 2);
    r_ignorehwgamma = Cvar_Get("r_ignorehwgamma", "1", CVAR_ARCHIVE | CVAR_REFRESH);
    r_noFastRestart = Cvar_Get("r_noFastRestart", "0", CVAR_ARCHIVE);
    r_noborder = Cvar_Get("r_noborder", "0", CVAR_ARCHIVE);
    Cvar_ClampInteger(r_noborder, 0, 1);
    r_displayRefresh = Cvar_Get("r_displayRefresh", "0", CVAR_ARCHIVE);
    Cvar_ClampInteger(r_displayRefresh, 0, 1000);
    r_centerWindow = Cvar_Get("r_centerWindow", "0", CVAR_ARCHIVE);
    Cvar_ClampInteger(r_centerWindow, 0, 1);
    r_inhibitScreenSaver = Cvar_Get("r_inhibitScreenSaver", "1", CVAR_ARCHIVE);
    Cvar_ClampInteger(r_inhibitScreenSaver, 0, 1);
    r_minimizeOnFocusLoss = Cvar_Get("r_minimizeOnFocusLoss", "-1", CVAR_ARCHIVE);
    Cvar_ClampInteger(r_minimizeOnFocusLoss, -1, 1);
    cl_flashWindow = Cvar_Get("cl_flashWindow", "1", CVAR_ARCHIVE);
    Cvar_ClampInteger(cl_flashWindow, 0, 1);
    vid_maximized = Cvar_Get("vid_maximized", "0", CVAR_ARCHIVE);
    Cvar_ClampInteger(vid_maximized, 0, 1);

    if (!vid_cmds_registered) {
        Cmd_AddCommand("vid_displays", VID_Displays_f);
        Cmd_AddCommand("vid_nextDisplay", VID_NextDisplay_f);
        Cmd_AddCommand("vid_prevDisplay", VID_PrevDisplay_f);
        Cmd_AddCommand("vid_center", VID_Center_f);
        Cmd_AddCommand("minimize", VID_Minimize_f);
        vid_cmds_registered = true;
    }

    if (vid_fullscreen->integer) {
        Cvar_Set("_vid_fullscreen", vid_fullscreen->string);
    } else if (!_vid_fullscreen->integer) {
        Cvar_Set("_vid_fullscreen", "1");
    }

    Com_SetLastError("No available video driver");

    bool ok = CL_TryInitVideoDrivers(vid_driver);
    if (!ok && R_IsVulkan()) {
        Com_WPrintf("Vulkan renderer initialization failed (%s); falling back to OpenGL.\n",
                    Com_GetLastError());
        R_CvarSync_ClearAll();
        R_SelectRenderer("opengl");
        Cvar_SetByVar(vid_ref, R_GetRendererName(), FROM_CODE);
        Cvar_SetByVar(r_ref, R_GetRendererName(), FROM_CODE);
        Com_SetLastError("No available video driver");
        ok = CL_TryInitVideoDrivers(vid_driver);
    }

    if (!ok && (vid_fullscreen->integer != 0 || vid_display->integer != 0 ||
                r_displayRefresh->integer != 0 || strcmp(vid_geometry->string, VID_GEOMETRY) != 0)) {
        Com_WPrintf("Display initialization failed (%s); retrying with safe primary windowed defaults (%s).\n",
                    Com_GetLastError(), VID_GEOMETRY);
        Cvar_SetByVar(vid_fullscreen, "0", FROM_CODE);
        Cvar_SetByVar(vid_display, "0", FROM_CODE);
        Cvar_SetByVar(r_displayRefresh, "0", FROM_CODE);
        Cvar_SetByVar(vid_geometry, VID_GEOMETRY, FROM_CODE);
        Cvar_SetByVar(vid_maximized, "0", FROM_CODE);
        R_CvarSync_ClearAll();
        Com_SetLastError("No available video driver");
        ok = CL_TryInitVideoDrivers(vid_driver);
    }

    if (!ok)
        Com_Error(ERR_FATAL, "Couldn't initialize refresh: %s", Com_GetLastError());

    Cvar_SetByVar(vid_ref, R_GetRendererName(), FROM_CODE);
    Cvar_SetByVar(r_ref, R_GetRendererName(), FROM_CODE);

    modelist = vid->get_mode_list();
    vid_modelist = Cvar_Get("vid_modelist", modelist, 0);
    Z_Free(modelist);

    vid->set_mode();
    if (VID_GetDisplayMode() == VID_MODE_WINDOWED &&
        vid_maximized && vid_maximized->integer != 0 && vid->set_maximized) {
        vid->set_maximized(true);
    }
    VID_UpdateIcon();

    cls.ref_initialized = true;

    vid_geometry->changed = vid_geometry_changed;
    vid_fullscreen->changed = vid_fullscreen_changed;
    vid_modelist->changed = vid_modelist_changed;
    vid_display->changed = vid_display_changed;
    cl_gameIcon->changed = cl_gameIcon_changed;
    r_noborder->changed = r_noborder_changed;
    r_displayRefresh->changed = r_displayRefresh_changed;
    r_centerWindow->changed = r_centerWindow_changed;
    r_inhibitScreenSaver->changed = r_inhibitScreenSaver_changed;
    r_minimizeOnFocusLoss->changed = r_minimizeOnFocusLoss_changed;
    VID_UpdatePowerAndFocusPolicies();

    mode_changed = 0;
    vid_display_move_pending = false;
    vid_window_occluded = false;
    VID_CancelWindowResize();

    // Initialize the rest of graphics subsystems
    V_Init();
    SCR_Init();
    if (!Com_GameUsesQ1Runtime() && !Com_GameIsUfoAI()) {
        CG_Init();
    }
    UI_Init();

    SCR_RegisterMedia();
    Con_RegisterMedia();

    cvar_modified &= ~(CVAR_FILES | CVAR_REFRESH);
}

/*
============
CL_ShutdownRefresh
============
*/
void CL_ShutdownRefresh(void)
{
    if (!cls.ref_initialized) {
        return;
    }

    // Drain any async renderer work (e.g. screenshots) before shutdown
    Com_ShutdownAsyncWork();

    // Shutdown the rest of graphics subsystems
    V_Shutdown();
    SCR_Shutdown();
    UI_Shutdown();

    vid_geometry->changed = NULL;
    vid_fullscreen->changed = NULL;
    vid_modelist->changed = NULL;
    if (vid_display)
        vid_display->changed = NULL;
    if (cl_gameIcon)
        cl_gameIcon->changed = NULL;
    if (r_noborder)
        r_noborder->changed = NULL;
    if (r_displayRefresh)
        r_displayRefresh->changed = NULL;
    if (r_centerWindow)
        r_centerWindow->changed = NULL;
    if (r_inhibitScreenSaver)
        r_inhibitScreenSaver->changed = NULL;
    if (r_minimizeOnFocusLoss)
        r_minimizeOnFocusLoss->changed = NULL;

    if (vid && vid->set_screensaver_inhibit)
        vid->set_screensaver_inhibit(false);

    vid_display_move_pending = false;
    vid_window_occluded = false;
    VID_CancelWindowResize();

    R_Shutdown(true);
    R_CvarSync_ClearAll();

    vid = NULL;

    cls.ref_initialized = false;

    // no longer active
    cls.active = ACT_MINIMIZED;

    Z_LeakTest(TAG_RENDERER);
}
