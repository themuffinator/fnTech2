/*
Copyright (C) 2013 Andrey Nazarov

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
// video.c
//

#include "shared/shared.h"
#include "common/cvar.h"
#include "common/common.h"
#include "common/files.h"
#include "common/game_icon.h"
#include "common/game_profile.h"
#include "common/zone.h"
#include "client/client.h"
#include "client/gamepad.h"
#include "client/input.h"
#include "client/input_policy.h"
#include "client/keys.h"
#include "client/sound/sound.h"
#include "client/ui.h"
#include "client/ui_modern.h"
#include "client/video.h"
#include "refresh/refresh.h"
#include "system/system.h"
#include <SDL3/SDL.h>

#if defined(__APPLE__)
#include "sdl_macos_window.h"
#endif

static struct {
    SDL_Window          *window;
    SDL_WindowID        window_id;
    SDL_GLContext       context;
    vidFlags_t          flags;

    int                 width;
    int                 height;
    int                 win_width;
    int                 win_height;

    float               mouse_x;
    float               mouse_y;
    float               wheel_rem_x;
    float               wheel_rem_y;
    SDL_MouseID         wheel_device;
    in_pointer_owner_t  wheel_owner;
    uint32_t            mouse_aux_mask;
    uint32_t            mouse_button_mask;

    bool                mouse_initialized;
    bool                text_input_active;
    bool                temp_capture;
    bool                mouse_focus;
    bool                outside_capture;
    bool                headless;
    bool                borderless_windowed;
    bool                touch_down;
    SDL_FingerID        touch_finger;
    bool                screensaver_inhibited;
    in_pointer_mode_t   pointer_mode;

    bool                wayland;
    SDL_WindowFlags     focus_hack;
} sdl;

static cvar_t *sdl_in_grab_keyboard;
static cvar_t *sdl_in_touchscreen;

static void sdl_apply_keyboard_grab(void)
{
    if (!sdl.window)
        return;

    bool want_kbd_grab = sdl.mouse_initialized &&
                         sdl.pointer_mode.relative_motion &&
                         ((sdl.flags & QVF_FULLSCREEN) != 0) &&
                         (!sdl_in_grab_keyboard || sdl_in_grab_keyboard->integer != 0);
    SDL_SetWindowKeyboardGrab(sdl.window, want_kbd_grab);
}

static void sdl_grab_keyboard_changed(cvar_t *self)
{
    (void)self;
    sdl_apply_keyboard_grab();
}

/*
===============================================================================

OPENGL STUFF

===============================================================================
*/

static void set_gl_attributes(void)
{
    r_opengl_config_t cfg = R_GetGLConfig();

    SDL_GL_ResetAttributes();

    int colorbits = cfg.colorbits > 16 ? 8 : 5;
    SDL_GL_SetAttribute(SDL_GL_RED_SIZE, colorbits);
    SDL_GL_SetAttribute(SDL_GL_GREEN_SIZE, colorbits);
    SDL_GL_SetAttribute(SDL_GL_BLUE_SIZE, colorbits);

    SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, cfg.depthbits);
    SDL_GL_SetAttribute(SDL_GL_STENCIL_SIZE, cfg.stencilbits);
    SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);

    if (cfg.multisamples) {
        SDL_GL_SetAttribute(SDL_GL_MULTISAMPLEBUFFERS, 1);
        SDL_GL_SetAttribute(SDL_GL_MULTISAMPLESAMPLES, cfg.multisamples);
    }

    if (cfg.debug)
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_FLAGS, SDL_GL_CONTEXT_DEBUG_FLAG);

    if (cfg.profile) {
        if (cfg.profile == QGL_PROFILE_ES)
            SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_ES);
        else
            SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, cfg.major_ver);
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, cfg.minor_ver);
    }
}

static void *get_proc_addr(const char *sym)
{
    if (!sdl.context)
        return NULL;
    return (void *)(uintptr_t)SDL_GL_GetProcAddress(sym);
}

static void swap_buffers(void)
{
    if (!sdl.context)
        return;
    SDL_GL_SwapWindow(sdl.window);
}

static void swap_interval(int val)
{
    if (!sdl.context)
        return;
    if (SDL_GL_SetSwapInterval(val))
        return;

    if (val < 0) {
        Com_Printf("Negative swap interval is not supported on this system (%s), falling back to %d.\n",
                   SDL_GetError(), -val);
        if (SDL_GL_SetSwapInterval(-val))
            return;
    }

    Com_EPrintf("Couldn't set swap interval %d: %s\n", val, SDL_GetError());
}

static bool get_native_window(vid_native_window_t *out)
{
    if (!out || !sdl.window)
        return false;

    out->platform = VID_NATIVE_SDL;
    out->handle.sdl.window = sdl.window;
    return true;
}

/*
===============================================================================

VIDEO

===============================================================================
*/

static bool sdl_can_position_top_level_windows(void)
{
    return !sdl.wayland;
}

static int sdl_get_sorted_display_ids(SDL_DisplayID *out_ids, int max_displays)
{
    if (!out_ids || max_displays <= 0)
        return 0;

    int count = 0;
    SDL_DisplayID *ids = SDL_GetDisplays(&count);
    if (!ids || count <= 0) {
        SDL_free(ids);
        return 0;
    }

    SDL_DisplayID primary = SDL_GetPrimaryDisplay();
    int written = 0;
    int primary_pos = -1;
    for (int i = 0; i < count && written < max_displays; i++) {
        SDL_Rect bounds = { 0 };
        if (!SDL_GetDisplayBounds(ids[i], &bounds))
            continue;
        if (ids[i] == primary && primary_pos < 0)
            primary_pos = written;
        out_ids[written++] = ids[i];
    }
    SDL_free(ids);

    if (primary_pos > 0) {
        SDL_DisplayID p = out_ids[primary_pos];
        memmove(&out_ids[1], &out_ids[0], (size_t)primary_pos * sizeof(out_ids[0]));
        out_ids[0] = p;
    }

    return written;
}

static SDL_DisplayID get_target_display(void)
{
    SDL_DisplayID ids[VID_MAX_DISPLAYS];
    int count = sdl_get_sorted_display_ids(ids, VID_MAX_DISPLAYS);
    if (count > 0) {
        int idx = VID_GetDisplayIndex();
        if (idx >= 0 && idx < count)
            return ids[idx];
        return ids[0];
    }

    SDL_DisplayID display = sdl.window ? SDL_GetDisplayForWindow(sdl.window) : 0;
    return display ? display : SDL_GetPrimaryDisplay();
}

static int get_displays(vid_display_info_t *out, int max_displays)
{
    if (!out || max_displays <= 0)
        return 0;

    SDL_DisplayID ids[VID_MAX_DISPLAYS];
    int limit = min(max_displays, VID_MAX_DISPLAYS);
    int count = sdl_get_sorted_display_ids(ids, limit);
    if (count <= 0)
        return 0;

    SDL_DisplayID primary = SDL_GetPrimaryDisplay();
    int written = 0;
    for (int i = 0; i < count; i++) {
        SDL_Rect bounds = { 0 };
        SDL_Rect usable = { 0 };
        if (!SDL_GetDisplayBounds(ids[i], &bounds))
            continue;
        if (!SDL_GetDisplayUsableBounds(ids[i], &usable))
            usable = bounds;

        vid_display_info_t *d = &out[written];
        memset(d, 0, sizeof(*d));
        d->index       = written;
        d->x           = bounds.x;
        d->y           = bounds.y;
        d->width       = bounds.w;
        d->height      = bounds.h;
        d->work_x      = usable.x;
        d->work_y      = usable.y;
        d->work_width  = usable.w;
        d->work_height = usable.h;
        d->primary     = (ids[i] == primary) || (written == 0 && !primary);

        const SDL_DisplayMode *desktop = SDL_GetDesktopDisplayMode(ids[i]);
        if (desktop && desktop->refresh_rate > 0.0f)
            d->refresh_rate = (int)(desktop->refresh_rate + 0.5f);

#ifdef SDL_PROP_DISPLAY_HDR_ENABLED_BOOLEAN
        SDL_PropertiesID dprops = SDL_GetDisplayProperties(ids[i]);
        if (dprops) {
            bool hdr_on = SDL_GetBooleanProperty(dprops, SDL_PROP_DISPLAY_HDR_ENABLED_BOOLEAN, false);
            d->hdr_enabled = hdr_on;
            d->hdr_supported = hdr_on;
        }
#endif

        const char *name = SDL_GetDisplayName(ids[i]);
        if (name && name[0])
            Q_strlcpy(d->name, name, sizeof(d->name));
        else
            Q_snprintf(d->name, sizeof(d->name), "Display %d", written + 1);
        written++;
    }

    VID_SortDisplaysPrimaryFirst(out, written);
    return written;
}

static vid_window_insets_t sdl_get_window_insets(SDL_Window *window)
{
    vid_window_insets_t insets = { 0, 0, 0, 0 };
    if (!window)
        return insets;

    SDL_WindowFlags flags = SDL_GetWindowFlags(window);
    if (flags & (SDL_WINDOW_FULLSCREEN | SDL_WINDOW_BORDERLESS))
        return insets;

    int top = 0, left = 0, bottom = 0, right = 0;
    bool got = SDL_GetWindowBordersSize(window, &top, &left, &bottom, &right);
#if defined(__APPLE__)
    if (!got)
        got = FNTECH2_MacGetWindowBordersSize(window, &top, &left, &bottom, &right);
#endif
    if (got) {
        insets.left   = max(0, left);
        insets.top    = max(0, top);
        insets.right  = max(0, right);
        insets.bottom = max(0, bottom);
    }

    return insets;
}

static vid_window_pos_t sdl_constrain_window_position(vid_window_pos_t desired,
                                                      int client_width, int client_height,
                                                      vid_window_insets_t insets,
                                                      int preferred_display)
{
    vid_display_info_t displays[VID_MAX_DISPLAYS];
    int display_count = get_displays(displays, VID_MAX_DISPLAYS);
    if (display_count <= 0)
        return desired;

    return VID_ConstrainWindowToDisplays(desired, client_width, client_height,
                                         insets, displays, display_count,
                                         preferred_display, NULL);
}

static void sdl_ensure_window_on_screen(void)
{
    if (!sdl.window || sdl.headless || Com_IsHeadless() || !sdl_can_position_top_level_windows())
        return;

    SDL_WindowFlags flags = SDL_GetWindowFlags(sdl.window);
    if (flags & (SDL_WINDOW_FULLSCREEN | SDL_WINDOW_MAXIMIZED |
                 SDL_WINDOW_MINIMIZED | SDL_WINDOW_HIDDEN))
        return;

    int cur_x = 0, cur_y = 0, cur_w = 0, cur_h = 0;
    if (!SDL_GetWindowPosition(sdl.window, &cur_x, &cur_y) ||
        !SDL_GetWindowSize(sdl.window, &cur_w, &cur_h) ||
        cur_w <= 0 || cur_h <= 0)
        return;

    vid_window_insets_t insets = sdl_get_window_insets(sdl.window);
    vid_window_pos_t constrained = sdl_constrain_window_position(
        (vid_window_pos_t){ cur_x, cur_y }, cur_w, cur_h, insets, -1);

    if (constrained.x != cur_x || constrained.y != cur_y) {
        SDL_SetWindowPosition(sdl.window, constrained.x, constrained.y);
        SDL_SyncWindow(sdl.window);
        vrect_t rc = { constrained.x, constrained.y, cur_w, cur_h };
        VID_SetGeometry(&rc);
    }
}

static SDL_HitTestResult SDLCALL sdl_window_hit_test(SDL_Window *window,
                                                     const SDL_Point *area,
                                                     void *data)
{
    (void)area;
    (void)data;

    if (!window || !sdl.borderless_windowed)
        return SDL_HITTEST_NORMAL;

    SDL_WindowFlags flags = SDL_GetWindowFlags(window);
    if (flags & SDL_WINDOW_FULLSCREEN)
        return SDL_HITTEST_NORMAL;

    if (sdl.pointer_mode.relative_motion)
        return SDL_HITTEST_NORMAL;

    if (SDL_GetModState() & SDL_KMOD_ALT)
        return SDL_HITTEST_DRAGGABLE;

    return SDL_HITTEST_NORMAL;
}

static void sdl_apply_borderless_windowed(bool noborder)
{
    if (!sdl.window)
        return;

    SDL_SetWindowBordered(sdl.window, !noborder);
    sdl.borderless_windowed = noborder;

    if (noborder && !sdl.headless && !Com_IsHeadless())
        SDL_SetWindowHitTest(sdl.window, sdl_window_hit_test, NULL);
    else
        SDL_SetWindowHitTest(sdl.window, NULL, NULL);
}

static bool sdl_enter_fullscreen(const SDL_DisplayMode *mode)
{
    if (!SDL_SetWindowFullscreenMode(sdl.window, mode)) {
        Com_WPrintf("Couldn't set fullscreen mode (%s)%s.\n",
                    SDL_GetError(), mode ? "; trying borderless desktop fullscreen" : "");
        if (!mode)
            return false;
        SDL_SetWindowFullscreenMode(sdl.window, NULL);
    }

    if (SDL_SetWindowFullscreen(sdl.window, true))
        return true;

    Com_WPrintf("Couldn't enter %s fullscreen mode (%s)%s.\n",
                mode ? "exclusive" : "desktop",
                SDL_GetError(),
                mode ? "; falling back to borderless desktop fullscreen" : "");

    if (!mode)
        return false;

    if (!SDL_SetWindowFullscreenMode(sdl.window, NULL))
        return false;

    return SDL_SetWindowFullscreen(sdl.window, true);
}

static void minimize(void)
{
    if (!sdl.window || sdl.headless || Com_IsHeadless())
        return;

    SDL_MinimizeWindow(sdl.window);
}

static void update_icon(void)
{
    if (!sdl.window)
        return;

    int mode = cl_gameIcon ? cl_gameIcon->integer : FNTECH2_ICON_MODE_BUILTIN;
    const fntech2_game_profile_t *profile = Com_ActiveGameProfile();
    const char *install_dir = (sys_basedir && sys_basedir->string[0]) ? sys_basedir->string : NULL;

    char title[128];
    Com_GameIcon_FormatWindowTitle(profile, mode, false, title, sizeof(title));
    SDL_SetWindowTitle(sdl.window, title);

    // Primary 64x64 high-DPI RGBA surface + 32x32 and 128x128 alternates
    uint8_t *rgba64 = Z_Malloc(64u * 64u * 4u);
    if (Com_GameIcon_RenderRGBA(profile, mode, install_dir, 64, rgba64)) {
        SDL_Surface *icon = SDL_CreateSurface(64, 64, SDL_PIXELFORMAT_RGBA32);
        if (icon) {
            for (int row = 0; row < 64; row++) {
                memcpy((uint8_t *)icon->pixels + (size_t)row * (size_t)icon->pitch,
                       rgba64 + (size_t)row * 64u * 4u, 64u * 4u);
            }

            static const int alt_sizes[] = { 32, 128 };
            for (size_t i = 0; i < q_countof(alt_sizes); i++) {
                int sz = alt_sizes[i];
                uint8_t *alt_rgba = Z_Malloc((size_t)sz * (size_t)sz * 4u);
                if (Com_GameIcon_RenderRGBA(profile, mode, install_dir, sz, alt_rgba)) {
                    SDL_Surface *alt = SDL_CreateSurface(sz, sz, SDL_PIXELFORMAT_RGBA32);
                    if (alt) {
                        for (int row = 0; row < sz; row++) {
                            memcpy((uint8_t *)alt->pixels + (size_t)row * (size_t)alt->pitch,
                                   alt_rgba + (size_t)row * (size_t)sz * 4u, (size_t)sz * 4u);
                        }
                        SDL_AddSurfaceAlternateImage(icon, alt);
                        SDL_DestroySurface(alt);
                    }
                }
                Z_Free(alt_rgba);
            }

            SDL_SetWindowIcon(sdl.window, icon);
            SDL_DestroySurface(icon);
        }
    }
    Z_Free(rgba64);
}

static void update_window_metrics(void)
{
    if (!sdl.window)
        return;

    SDL_GetWindowSize(sdl.window, &sdl.win_width, &sdl.win_height);
    SDL_GetWindowSizeInPixels(sdl.window, &sdl.width, &sdl.height);

    SDL_WindowFlags flags = SDL_GetWindowFlags(sdl.window);
    if (flags & SDL_WINDOW_FULLSCREEN)
        sdl.flags |= QVF_FULLSCREEN;
    else
        sdl.flags &= ~QVF_FULLSCREEN;
}

static void mode_changed(void)
{
    update_window_metrics();
    if (sdl.width < 4 || sdl.height < 4)
        return;

    VID_CancelWindowResize();
    R_ModeChanged(sdl.width, sdl.height, sdl.flags);
    SCR_ModeChanged();
}

static void schedule_mode_changed(void)
{
    update_window_metrics();
    if (sdl.width < 4 || sdl.height < 4)
        return;

    VID_NotifyWindowResize(sdl.width, sdl.height, sdl.flags, true);
}

static void set_mode(void)
{
    vrect_t rc;
    int freq = 0;
    vid_display_mode_t dmode = VID_GetDisplayMode();
    SDL_DisplayID target_display = get_target_display();
    bool fullscreen = (dmode != VID_MODE_WINDOWED && !sdl.headless && !Com_IsHeadless());

    if (fullscreen) {
        SDL_SetWindowHitTest(sdl.window, NULL, NULL);
        sdl.borderless_windowed = false;

        SDL_WindowFlags cur_flags = SDL_GetWindowFlags(sdl.window);
        SDL_DisplayID cur_display = SDL_GetDisplayForWindow(sdl.window);
        if ((cur_flags & SDL_WINDOW_FULLSCREEN) && target_display && cur_display &&
            cur_display != target_display) {
            SDL_SetWindowFullscreen(sdl.window, false);
            SDL_SyncWindow(sdl.window);
            cur_flags = SDL_GetWindowFlags(sdl.window);
        }

        // Place window on the target display before entering fullscreen so multi-monitor
        // vid_display selection lands on the intended monitor reliably.
        SDL_Rect target_bounds = { 0 };
        if (target_display && sdl_can_position_top_level_windows() &&
            SDL_GetDisplayBounds(target_display, &target_bounds)) {
            if (!(cur_flags & SDL_WINDOW_FULLSCREEN)) {
                SDL_SetWindowPosition(sdl.window,
                                      target_bounds.x + max(0, (target_bounds.w - max(sdl.win_width, 640)) / 2),
                                      target_bounds.y + max(0, (target_bounds.h - max(sdl.win_height, 480)) / 2));
                SDL_SyncWindow(sdl.window);
            }
        }

        const SDL_DisplayMode *desktop_mode = target_display ? SDL_GetDesktopDisplayMode(target_display) : NULL;
        SDL_DisplayMode chosen_mode;
        bool use_exclusive = false;
        bool have_exclusive_mode = false;
        SDL_zero(chosen_mode);

        if (dmode == VID_MODE_EXCLUSIVE && VID_GetFullscreen(&rc, &freq, NULL)) {
            int effective_refresh = VID_GetEffectiveRefreshRate(freq);
            vid_mode_desc_t req_desc = { rc.width, rc.height, freq };
            vid_mode_desc_t desktop_desc = { 0, 0, 0 };
            if (desktop_mode) {
                desktop_desc.width = desktop_mode->w;
                desktop_desc.height = desktop_mode->h;
                desktop_desc.refresh_rate = (int)(desktop_mode->refresh_rate + 0.5f);
            }

#if defined(__APPLE__)
            const bool allow_exclusive = false;
#else
            const bool allow_exclusive = true;
#endif
            use_exclusive = VID_ShouldUseExclusiveFullscreen(
                dmode, &req_desc, desktop_mode ? &desktop_desc : NULL,
                effective_refresh, allow_exclusive);

            if (use_exclusive && target_display) {
                if (SDL_GetClosestFullscreenDisplayMode(target_display,
                                                        rc.width, rc.height,
                                                        (float)effective_refresh, false, &chosen_mode) ||
                    SDL_GetClosestFullscreenDisplayMode(target_display,
                                                        rc.width, rc.height,
                                                        (float)effective_refresh, true, &chosen_mode)) {
                    have_exclusive_mode = (chosen_mode.w > 0 && chosen_mode.h > 0);
                } else {
                    Com_WPrintf("Couldn't find fullscreen mode for %dx%d@%d (%s), using borderless desktop mode.\n",
                                rc.width, rc.height, effective_refresh, SDL_GetError());
                }
            }
        }

        if (!sdl_enter_fullscreen(have_exclusive_mode ? &chosen_mode : NULL))
            Com_EPrintf("Couldn't enter fullscreen mode: %s\n", SDL_GetError());
    } else {
        if (!SDL_SetWindowFullscreen(sdl.window, false))
            Com_EPrintf("Couldn't leave fullscreen mode: %s\n", SDL_GetError());

        bool noborder = (r_noborder && r_noborder->integer != 0);
        sdl_apply_borderless_windowed(noborder);
        SDL_SetWindowResizable(sdl.window, true);
        SDL_SetWindowMinimumSize(sdl.window, 320, 240);

        if (VID_GetGeometry(&rc)) {
            vid_display_info_t displays[VID_MAX_DISPLAYS];
            int display_count = get_displays(displays, VID_MAX_DISPLAYS);
            int pref = (VID_IsDisplayMovePending() || (vid_display && vid_display->integer > 0))
                ? VID_GetDisplayIndex() : -1;
            vid_window_insets_t insets = sdl_get_window_insets(sdl.window);
            if (display_count > 0) {
                vrect_t outer = {
                    .x = rc.x - insets.left,
                    .y = rc.y - insets.top,
                    .width = rc.width + insets.left + insets.right,
                    .height = rc.height + insets.top + insets.bottom,
                };
                VID_ClampWindowRectToWorkAreas(&outer, displays, display_count, pref);
                rc.x = outer.x + insets.left;
                rc.y = outer.y + insets.top;
                rc.width = max(320, outer.width - insets.left - insets.right);
                rc.height = max(240, outer.height - insets.top - insets.bottom);
            }

            SDL_SetWindowSize(sdl.window, rc.width, rc.height);
            SDL_SyncWindow(sdl.window);

            insets = sdl_get_window_insets(sdl.window);
            vid_window_pos_t pos;
            if (r_centerWindow && r_centerWindow->integer != 0 && display_count > 0) {
                int target_idx = VID_SelectDisplayForRect(
                    VID_OuterBoundsFromClient((vid_window_pos_t){ rc.x, rc.y }, rc.width, rc.height, insets),
                    displays, display_count, pref);
                pos = VID_CenterWindowOnDisplay(
                    rc.width, rc.height, insets, displays, display_count, target_idx, NULL);
            } else {
                pos = sdl_constrain_window_position(
                    (vid_window_pos_t){ rc.x, rc.y }, rc.width, rc.height, insets, pref);
            }
            if (sdl_can_position_top_level_windows())
                SDL_SetWindowPosition(sdl.window, pos.x, pos.y);
        }
    }

    if ((SDL_GetWindowFlags(sdl.window) & SDL_WINDOW_HIDDEN) &&
        !sdl.headless && !Com_IsHeadless()) {
        SDL_ShowWindow(sdl.window);
        SDL_RaiseWindow(sdl.window);
        SDL_SyncWindow(sdl.window);
    }

    SDL_SyncWindow(sdl.window);

    if (!fullscreen && !sdl.headless && !Com_IsHeadless())
        sdl_ensure_window_on_screen();

    mode_changed();

    if (fullscreen && (sdl.flags & QVF_FULLSCREEN)) {
        const SDL_DisplayMode *active_mode = SDL_GetWindowFullscreenMode(sdl.window);
        int reported_hz = 0;
        if (active_mode && active_mode->refresh_rate > 0.0f) {
            reported_hz = (int)(active_mode->refresh_rate + 0.5f);
        } else {
            SDL_DisplayID fs_display = SDL_GetDisplayForWindow(sdl.window);
            const SDL_DisplayMode *cur_mode = fs_display ? SDL_GetCurrentDisplayMode(fs_display) : NULL;
            if (cur_mode && cur_mode->refresh_rate > 0.0f)
                reported_hz = (int)(cur_mode->refresh_rate + 0.5f);
        }
        Com_Printf("...fullscreen %dx%d@%dHz (%s)\n",
                   sdl.width, sdl.height, reported_hz,
                   active_mode ? "exclusive" : "desktop");
    }

    sdl_apply_keyboard_grab();
}

static void set_screensaver_inhibit(bool inhibit)
{
    if (sdl.headless || Com_IsHeadless())
        inhibit = false;

    if (inhibit) {
        if (!sdl.screensaver_inhibited) {
            SDL_DisableScreenSaver();
            sdl.screensaver_inhibited = true;
        }
    } else if (sdl.screensaver_inhibited) {
        SDL_EnableScreenSaver();
        sdl.screensaver_inhibited = false;
    }
}

static void set_minimize_on_focus_loss(bool minimize)
{
    SDL_SetHint(SDL_HINT_VIDEO_MINIMIZE_ON_FOCUS_LOSS, minimize ? "1" : "0");
}

static void flash_window(bool urgent)
{
    if (!sdl.window || sdl.headless || Com_IsHeadless())
        return;
    SDL_FlashWindow(sdl.window, urgent ? SDL_FLASH_UNTIL_FOCUSED : SDL_FLASH_BRIEFLY);
}

static void center_window(void)
{
    if (!sdl.window || sdl.headless || Com_IsHeadless() || !sdl_can_position_top_level_windows())
        return;
    SDL_WindowFlags flags = SDL_GetWindowFlags(sdl.window);
    if (flags & (SDL_WINDOW_FULLSCREEN | SDL_WINDOW_MINIMIZED))
        return;
    if (flags & SDL_WINDOW_MAXIMIZED)
        SDL_RestoreWindow(sdl.window);

    vid_display_info_t displays[VID_MAX_DISPLAYS];
    int count = get_displays(displays, VID_MAX_DISPLAYS);
    if (count <= 0)
        return;

    int w = 0, h = 0;
    if (!SDL_GetWindowSize(sdl.window, &w, &h) || w < 4 || h < 4)
        return;

    int target_idx = VID_GetDisplayIndex();
    if (target_idx < 0 || target_idx >= count)
        target_idx = 0;

    vid_window_insets_t insets = sdl_get_window_insets(sdl.window);
    vid_window_pos_t pos = VID_CenterWindowOnDisplay(w, h, insets, displays, count, target_idx, NULL);
    SDL_SetWindowPosition(sdl.window, pos.x, pos.y);
}

static void set_maximized(bool maximized)
{
    if (!sdl.window || sdl.headless || Com_IsHeadless())
        return;
    if (SDL_GetWindowFlags(sdl.window) & SDL_WINDOW_FULLSCREEN)
        return;
    if (maximized)
        SDL_MaximizeWindow(sdl.window);
    else
        SDL_RestoreWindow(sdl.window);
    VID_SyncMaximizedState(maximized);
}

static bool is_maximized(void)
{
    if (!sdl.window)
        return false;
    SDL_WindowFlags flags = SDL_GetWindowFlags(sdl.window);
    return (flags & SDL_WINDOW_MAXIMIZED) != 0 && !(flags & SDL_WINDOW_FULLSCREEN);
}

static bool get_window_hdr_state(bool *hdr_enabled, float *sdr_white_nits, float *hdr_headroom)
{
    if (!sdl.window)
        return false;
    SDL_PropertiesID props = SDL_GetWindowProperties(sdl.window);
    if (!props)
        return false;

    bool enabled = false;
    float white = 0.0f;
    float headroom = 1.0f;
#ifdef SDL_PROP_WINDOW_HDR_ENABLED_BOOLEAN
    enabled = SDL_GetBooleanProperty(props, SDL_PROP_WINDOW_HDR_ENABLED_BOOLEAN, false);
#endif
#ifdef SDL_PROP_WINDOW_SDR_WHITE_LEVEL_FLOAT
    float sdr_mult = SDL_GetFloatProperty(props, SDL_PROP_WINDOW_SDR_WHITE_LEVEL_FLOAT, 0.0f);
    if (sdr_mult > 0.0f)
        white = sdr_mult * 80.0f;
#endif
#ifdef SDL_PROP_WINDOW_HDR_HEADROOM_FLOAT
    float hr = SDL_GetFloatProperty(props, SDL_PROP_WINDOW_HDR_HEADROOM_FLOAT, 1.0f);
    if (hr > 1.0f)
        headroom = hr;
#endif
    if (hdr_enabled)
        *hdr_enabled = enabled;
    if (sdr_white_nits)
        *sdr_white_nits = white;
    if (hdr_headroom)
        *hdr_headroom = headroom;
    return enabled || white > 0.0f || headroom > 1.0f;
}

static void sdl_sync_active_display(void)
{
    if (!sdl.window)
        return;

    SDL_DisplayID cur = SDL_GetDisplayForWindow(sdl.window);
    if (!cur)
        return;

    SDL_DisplayID ids[VID_MAX_DISPLAYS];
    int count = sdl_get_sorted_display_ids(ids, VID_MAX_DISPLAYS);
    for (int i = 0; i < count; i++) {
        if (ids[i] == cur) {
            VID_SyncDisplayIndexFromWindow(i);
            break;
        }
    }
}

static void fatal_shutdown(void)
{
    set_screensaver_inhibit(false);
    if (sdl.window) {
        SDL_SetWindowKeyboardGrab(sdl.window, false);
        SDL_SetWindowRelativeMouseMode(sdl.window, false);
    }
    SDL_ShowCursor();
    SDL_Quit();
}

static char *get_selection_data(void)
{
    if (!SDL_HasPrimarySelectionText())
        return NULL;

    char *text = SDL_GetPrimarySelectionText();
    if (!text || !*text) {
        SDL_free(text);
        return NULL;
    }

    char *copy = UTF8_TranslitString(text);
    SDL_free(text);
    return copy;
}

static char *get_clipboard_data(void)
{
    if (!SDL_HasClipboardText())
        return NULL;

    char *text = SDL_GetClipboardText();
    if (!text || !*text) {
        SDL_free(text);
        return NULL;
    }

    char *copy = UTF8_TranslitString(text);
    SDL_free(text);
    return copy;
}

static void set_clipboard_data(const char *data)
{
    if (!data || !*data)
        return;

    if (!SDL_SetClipboardText(data))
        Com_DPrintf("Couldn't set clipboard text: %s\n", SDL_GetError());
}

static unsigned event_time_ms(Uint64 sdl_ns)
{
    Uint64 now_ns = SDL_GetTicksNS();
    unsigned now_ms = Sys_Milliseconds();

    if (sdl_ns && sdl_ns <= now_ns) {
        Uint64 delta_ms = SDL_NS_TO_MS(now_ns - sdl_ns);
        if (delta_ms < 60000)
            return now_ms - (unsigned)delta_ms;
    }

    return now_ms;
}

static char *get_mode_list(void)
{
    size_t size, len;
    char *buf;
    int i, j, num_modes = 0;

    SDL_DisplayMode **modes = SDL_GetFullscreenDisplayModes(get_target_display(), &num_modes);
    if (!modes || num_modes < 1) {
        SDL_free(modes);
        return Z_CopyString(VID_MODELIST);
    }

    size = 8 + (size_t)num_modes * 32 + 1;
    buf = Z_Malloc(size);

    len = Q_strlcpy(buf, "desktop ", size);
    for (i = 0; i < num_modes; i++) {
        const SDL_DisplayMode *mode = modes[i];
        int refresh = (int)(mode->refresh_rate + 0.5f);
        if (refresh <= 0)
            continue;

        bool duplicate = false;
        for (j = 0; j < i; j++) {
            const SDL_DisplayMode *prev = modes[j];
            if (prev->w == mode->w && prev->h == mode->h &&
                (int)(prev->refresh_rate + 0.5f) == refresh) {
                duplicate = true;
                break;
            }
        }
        if (duplicate)
            continue;

        len += Q_scnprintf(buf + len, size - len, "%dx%d@%d ",
                           mode->w, mode->h, refresh);
    }
    buf[len - 1] = 0;

    SDL_free(modes);

    return buf;
}

static float get_dpi_scale_float(void)
{
    if (sdl.window) {
        float scale = SDL_GetWindowDisplayScale(sdl.window);
        if (scale > 0.0f)
            return VID_NormalizeDpiScale(scale);
    }

    if (sdl.win_width > 0 && sdl.win_height > 0 && sdl.width > 0 && sdl.height > 0) {
        float sx = (float)sdl.width / (float)sdl.win_width;
        float sy = (float)sdl.height / (float)sdl.win_height;
        return VID_NormalizeDpiScale(0.5f * (sx + sy));
    }

    return 1.0f;
}

static int get_dpi_scale(void)
{
    return VID_RoundDpiScale(get_dpi_scale_float());
}

static void shutdown(void)
{
    set_screensaver_inhibit(false);

    if (sdl_in_grab_keyboard) {
        sdl_in_grab_keyboard->changed = NULL;
    }

    if (sdl.context)
        SDL_GL_DestroyContext(sdl.context);

    if (sdl.window)
        SDL_DestroyWindow(sdl.window);

    SDL_QuitSubSystem(SDL_INIT_VIDEO);
    memset(&sdl, 0, sizeof(sdl));
}

static bool create_window_and_context(const vrect_t *rc, bool use_vulkan)
{
    SDL_PropertiesID props = SDL_CreateProperties();
    if (!props) {
        Com_EPrintf("Couldn't create SDL window properties: %s\n", SDL_GetError());
        return false;
    }

    SDL_SetStringProperty(props, SDL_PROP_WINDOW_CREATE_TITLE_STRING, PRODUCT);
    SDL_SetNumberProperty(props, SDL_PROP_WINDOW_CREATE_X_NUMBER, rc->x);
    SDL_SetNumberProperty(props, SDL_PROP_WINDOW_CREATE_Y_NUMBER, rc->y);
    SDL_SetNumberProperty(props, SDL_PROP_WINDOW_CREATE_WIDTH_NUMBER, rc->width);
    SDL_SetNumberProperty(props, SDL_PROP_WINDOW_CREATE_HEIGHT_NUMBER, rc->height);
    SDL_SetBooleanProperty(props, SDL_PROP_WINDOW_CREATE_RESIZABLE_BOOLEAN, true);
    SDL_SetBooleanProperty(props, SDL_PROP_WINDOW_CREATE_HIDDEN_BOOLEAN, true);
    if (r_noborder && r_noborder->integer != 0)
        SDL_SetBooleanProperty(props, SDL_PROP_WINDOW_CREATE_BORDERLESS_BOOLEAN, true);
    if (Com_IsHeadless()) {
        SDL_SetBooleanProperty(props, SDL_PROP_WINDOW_CREATE_FOCUSABLE_BOOLEAN, false);
    }
    if (use_vulkan)
        SDL_SetBooleanProperty(props, SDL_PROP_WINDOW_CREATE_VULKAN_BOOLEAN, true);
    else
        SDL_SetBooleanProperty(props, SDL_PROP_WINDOW_CREATE_OPENGL_BOOLEAN, true);
    SDL_SetBooleanProperty(props, SDL_PROP_WINDOW_CREATE_HIGH_PIXEL_DENSITY_BOOLEAN, true);

    sdl.window = SDL_CreateWindowWithProperties(props);
    SDL_DestroyProperties(props);

    if (!sdl.window) {
        Com_EPrintf("Couldn't create SDL window: %s\n", SDL_GetError());
        return false;
    }

    if (use_vulkan)
        return true;

    sdl.context = SDL_GL_CreateContext(sdl.window);
    if (!sdl.context) {
        Com_EPrintf("Couldn't create OpenGL context: %s\n", SDL_GetError());
        SDL_DestroyWindow(sdl.window);
        sdl.window = NULL;
        return false;
    }

    return true;
}

static bool init(void)
{
    vrect_t rc;
    bool use_vulkan = VID_IsVulkanRenderer();

    SDL_SetAppMetadata(PRODUCT, VERSION, "io.github.themuffinator.fntech2");
    SDL_SetHint(SDL_HINT_APP_ID, "io.github.themuffinator.fntech2");

    if (!SDL_InitSubSystem(SDL_INIT_VIDEO)) {
        Com_EPrintf("Couldn't initialize SDL video: %s\n", SDL_GetError());
        return false;
    }

    if (!use_vulkan)
        set_gl_attributes();

    if (!VID_GetGeometry(&rc)) {
        rc.x = SDL_WINDOWPOS_UNDEFINED;
        rc.y = SDL_WINDOWPOS_UNDEFINED;
    }

    if (!create_window_and_context(&rc, use_vulkan)) {
        if (use_vulkan) {
            shutdown();
            return false;
        }
        Com_Printf("Falling back to failsafe config\n");
        SDL_GL_ResetAttributes();
        /* Preserve 24-bit depth buffer in failsafe path to avoid Wayland/SDL3 16-bit z-fighting (#124) */
        SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 24);
        SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
        if (!create_window_and_context(&rc, false)) {
            SDL_GL_ResetAttributes();
            if (!create_window_and_context(&rc, false)) {
                shutdown();
                return false;
            }
        }
    }

    SDL_SetWindowMinimumSize(sdl.window, 320, 240);

    update_icon();

    cvar_t *vid_hwgamma = Cvar_Get("vid_hwgamma", "0", CVAR_REFRESH);
    if (VID_ShouldUseHardwareGamma(vid_hwgamma->integer, r_ignorehwgamma ? r_ignorehwgamma->integer : 1)) {
        // SDL3 dropped gamma ramp support: https://github.com/libsdl-org/SDL/pull/6617
        Com_Printf("...hardware gamma not supported; using shader gamma\n");
        Cvar_Reset(vid_hwgamma);
    }

    const char *driver = SDL_GetCurrentVideoDriver();
    int ver = SDL_GetVersion();
    Com_Printf("Using SDL %d.%d.%d video driver: %s\n",
               SDL_VERSIONNUM_MAJOR(ver), SDL_VERSIONNUM_MINOR(ver), SDL_VERSIONNUM_MICRO(ver),
               driver ? driver : "unknown");

    sdl_in_grab_keyboard = Cvar_Get("in_grab_keyboard", "1", CVAR_ARCHIVE);
    sdl_in_grab_keyboard->changed = sdl_grab_keyboard_changed;
    sdl_in_touchscreen = Cvar_Get("in_touchscreen", "1", CVAR_ARCHIVE);

    // activate wayland focus tracking fallback and detect headless SDL drivers
    sdl.wayland = driver && !strcmp(driver, "wayland");
    sdl.headless = Com_IsHeadless() ||
                   (driver && (!strcmp(driver, "dummy") || !strcmp(driver, "offscreen")));
    if (sdl.headless) {
        Com_SetRuntimeHeadless(true);
    }

    return true;
}

/*
==========================================================================

EVENTS

==========================================================================
*/

static void sdl_sync_modifiers(unsigned time)
{
    SDL_Keymod mod = SDL_GetModState();
    Key_SyncModifiers(
        (mod & SDL_KMOD_LSHIFT) != 0,
        (mod & SDL_KMOD_RSHIFT) != 0,
        (mod & SDL_KMOD_LCTRL) != 0,
        (mod & SDL_KMOD_RCTRL) != 0,
        (mod & SDL_KMOD_LALT) != 0,
        (mod & SDL_KMOD_RALT) != 0,
        time);
}

static void sdl_gobble_motion_events(void)
{
    SDL_PumpEvents();
    SDL_FlushEvent(SDL_EVENT_MOUSE_MOTION);
    SDL_GetRelativeMouseState(NULL, NULL);
    sdl.mouse_x = 0.0f;
    sdl.mouse_y = 0.0f;
}

static void sdl_reset_wheel_accumulator(void)
{
    sdl.wheel_rem_x = 0.0f;
    sdl.wheel_rem_y = 0.0f;
    sdl.wheel_device = 0;
}

static void sdl_release_temp_capture(void)
{
    if (sdl.temp_capture) {
        SDL_CaptureMouse(false);
        sdl.temp_capture = false;
    }
    sdl.mouse_button_mask = 0;
    sdl.outside_capture = false;
}

static bool sdl_matches_window(SDL_WindowID id)
{
    if (!sdl.window)
        return false;
    if (!sdl.window_id)
        sdl.window_id = SDL_GetWindowID(sdl.window);
    return !id || id == sdl.window_id;
}

static void window_event(SDL_WindowEvent *event)
{
    if (!sdl.window || event->windowID != SDL_GetWindowID(sdl.window))
        return;

    sdl.window_id = SDL_GetWindowID(sdl.window);

    SDL_WindowFlags flags = SDL_GetWindowFlags(sdl.window);
    active_t active;
    vrect_t rc;

    // wayland doesn't always reflect SDL_WINDOW_INPUT_FOCUS immediately
    if (sdl.wayland) {
        switch (event->type) {
        case SDL_EVENT_WINDOW_FOCUS_GAINED:
            sdl.focus_hack = SDL_WINDOW_INPUT_FOCUS;
            break;
        case SDL_EVENT_WINDOW_FOCUS_LOST:
            sdl.focus_hack = 0;
            break;
        default:
            break;
        }
        flags |= sdl.focus_hack;
    }

    switch (event->type) {
    case SDL_EVENT_WINDOW_MOUSE_ENTER:
        sdl.outside_capture = false;
        sdl.mouse_focus = true;
        IN_NotifyPointerWindowState(true);
        UI_MouseEnter();
        break;

    case SDL_EVENT_WINDOW_MOUSE_LEAVE:
        if (sdl.temp_capture && sdl.mouse_button_mask) {
            // Keep an active absolute button drag alive outside the window
            // until the matching button-up arrives.
            sdl.outside_capture = true;
            IN_NotifyPointerWindowState(false);
            break;
        }
        sdl.outside_capture = false;
        if (sdl.temp_capture || sdl.mouse_button_mask) {
            CL_ResetMouseInputState(sdl.mouse_aux_mask);
            sdl.mouse_aux_mask = 0;
            sdl_release_temp_capture();
        } else if (sdl.pointer_mode.relative_motion || sdl.pointer_mode.confine_to_window) {
            CL_ResetMouseInputState(sdl.mouse_aux_mask);
            sdl.mouse_aux_mask = 0;
            sdl_gobble_motion_events();
            sdl_reset_wheel_accumulator();
        }
        sdl.mouse_focus = false;
        IN_NotifyPointerWindowState(false);
        UI_MouseLeave();
        break;

    case SDL_EVENT_WINDOW_MINIMIZED:
    case SDL_EVENT_WINDOW_HIDDEN:
        sdl_release_temp_capture();
        sdl_reset_wheel_accumulator();
        sdl.mouse_focus = false;
        IN_NotifyPointerWindowState(false);
        UI_MouseLeave();
        CL_Activate(ACT_MINIMIZED);
        break;

    case SDL_EVENT_WINDOW_OCCLUDED:
        VID_NotifyWindowOccluded(true);
        if (flags & SDL_WINDOW_FULLSCREEN) {
            sdl_release_temp_capture();
            sdl_reset_wheel_accumulator();
            sdl.mouse_focus = false;
            IN_NotifyPointerWindowState(false);
            UI_MouseLeave();
            CL_Activate(ACT_MINIMIZED);
        }
        break;

    case SDL_EVENT_WINDOW_RESTORED:
    case SDL_EVENT_WINDOW_EXPOSED:
    case SDL_EVENT_WINDOW_FOCUS_GAINED:
    case SDL_EVENT_WINDOW_FOCUS_LOST:
    case SDL_EVENT_WINDOW_SHOWN:
        if (event->type == SDL_EVENT_WINDOW_EXPOSED ||
            event->type == SDL_EVENT_WINDOW_SHOWN ||
            event->type == SDL_EVENT_WINDOW_FOCUS_GAINED) {
            VID_NotifyWindowOccluded(false);
        }
        if (event->type == SDL_EVENT_WINDOW_RESTORED && !(flags & SDL_WINDOW_FULLSCREEN)) {
            VID_SyncMaximizedState((flags & SDL_WINDOW_MAXIMIZED) != 0);
        }
        if (flags & SDL_WINDOW_INPUT_FOCUS) {
            active = ACT_ACTIVATED;
        } else if (flags & (SDL_WINDOW_MINIMIZED | SDL_WINDOW_HIDDEN)) {
            active = ACT_MINIMIZED;
        } else if ((flags & SDL_WINDOW_FULLSCREEN) && (flags & SDL_WINDOW_OCCLUDED)) {
            active = ACT_MINIMIZED;
        } else {
            active = ACT_RESTORED;
        }
        if (active != ACT_ACTIVATED) {
            sdl_release_temp_capture();
            sdl_reset_wheel_accumulator();
            sdl.mouse_focus = false;
            IN_NotifyPointerWindowState(false);
            UI_MouseLeave();
        } else if (event->type == SDL_EVENT_WINDOW_FOCUS_GAINED) {
            sdl.outside_capture = false;
            sdl.mouse_focus = (SDL_GetMouseFocus() == sdl.window);
            IN_NotifyPointerWindowState(sdl.mouse_focus);
        }
        CL_Activate(active);
        if (event->type == SDL_EVENT_WINDOW_FOCUS_GAINED && active == ACT_ACTIVATED) {
            sdl_sync_modifiers(event_time_ms(event->timestamp));
        }
        break;

    case SDL_EVENT_WINDOW_MOVED:
        if (!(flags & (SDL_WINDOW_FULLSCREEN | SDL_WINDOW_MAXIMIZED | SDL_WINDOW_MINIMIZED))) {
            SDL_GetWindowSize(sdl.window, &rc.width, &rc.height);
            rc.x = event->data1;
            rc.y = event->data2;
            VID_SetGeometry(&rc);
        }
        break;

    case SDL_EVENT_WINDOW_RESIZED:
        if (!(flags & (SDL_WINDOW_FULLSCREEN | SDL_WINDOW_MAXIMIZED | SDL_WINDOW_MINIMIZED))) {
            SDL_GetWindowPosition(sdl.window, &rc.x, &rc.y);
            rc.width = event->data1;
            rc.height = event->data2;
            VID_SetGeometry(&rc);
        }
        schedule_mode_changed();
        break;

    case SDL_EVENT_WINDOW_MAXIMIZED:
        if (!(flags & SDL_WINDOW_FULLSCREEN))
            VID_SyncMaximizedState(true);
        schedule_mode_changed();
        break;

    case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED:
        schedule_mode_changed();
        break;

#ifdef SDL_EVENT_WINDOW_HDR_STATE_CHANGED
    case SDL_EVENT_WINDOW_HDR_STATE_CHANGED:
        R_OnDisplayTopologyChanged();
        UI_OnDisplaysChanged();
        break;
#endif

    case SDL_EVENT_WINDOW_DISPLAY_SCALE_CHANGED:
        update_icon();
        sdl_ensure_window_on_screen();
        schedule_mode_changed();
        break;

    case SDL_EVENT_WINDOW_DISPLAY_CHANGED:
        sdl_sync_active_display();
        sdl_ensure_window_on_screen();
        schedule_mode_changed();
        break;

    case SDL_EVENT_WINDOW_ENTER_FULLSCREEN:
        SDL_SetWindowHitTest(sdl.window, NULL, NULL);
        sdl.borderless_windowed = false;
        mode_changed();
        sdl_apply_keyboard_grab();
        break;

    case SDL_EVENT_WINDOW_LEAVE_FULLSCREEN:
        sdl_apply_borderless_windowed(r_noborder && r_noborder->integer != 0);
        mode_changed();
        sdl_apply_keyboard_grab();
        break;

    case SDL_EVENT_WINDOW_CLOSE_REQUESTED:
        Com_Quit(NULL, ERR_DISCONNECT);
        break;

    default:
        break;
    }
}

static const byte scantokey[] = {
    #include "keytables/sdl.h"
};

static const byte scantokey2[] = {
    K_LCTRL, K_LSHIFT, K_LALT, K_LWINKEY, K_RCTRL, K_RSHIFT, K_RALT, K_RWINKEY
};

static void key_event(SDL_KeyboardEvent *event)
{
    if (!sdl_matches_window(event->windowID))
        return;

    unsigned key = event->scancode;

    if (key < q_countof(scantokey))
        key = scantokey[key];
    else if (key >= SDL_SCANCODE_LCTRL && key < SDL_SCANCODE_LCTRL + q_countof(scantokey2))
        key = scantokey2[key - SDL_SCANCODE_LCTRL];
    else
        key = 0;

    if (!key) {
        Com_DPrintf("%s: unknown scancode %d\n", __func__, event->scancode);
        return;
    }

    Key_Event2(key, event->down, event_time_ms(event->timestamp));
}

static void text_input_event(SDL_TextInputEvent *event)
{
    if (!sdl_matches_window(event->windowID))
        return;

    if (!event->text || !event->text[0])
        return;

    const uint8_t *p = (const uint8_t *)event->text;
    size_t remaining = strlen(event->text);

    while (remaining > 0) {
        in_utf8_decoded_t decoded = IN_DecodeUtf8(p, remaining);
        if (decoded.size == 0 || decoded.size > remaining)
            break;

        if (decoded.valid && decoded.codepoint >= 32u) {
            bool allow_unicode = ((Key_GetDest() & KEY_MENU) && UI_Modern_IsActive());
            if (decoded.codepoint < 127u || allow_unicode) {
                Key_CharEvent((int)decoded.codepoint);
            }
        }

        p += decoded.size;
        remaining -= decoded.size;
    }
}

static void sdl_dispatch_absolute_pointer(float x, float y)
{
    if (!sdl.win_width || !sdl.win_height || !sdl.width || !sdl.height)
        return;

    in_pointer_pos_t pos = IN_ProjectFloatPointerToDrawable(
        x, y, sdl.win_width, sdl.win_height, sdl.width, sdl.height);
    UI_MouseEvent(pos.x, pos.y);
}

static void mouse_button_event(SDL_MouseButtonEvent *event)
{
    if (sdl.headless || Com_IsHeadless() || !sdl_matches_window(event->windowID))
        return;

    if (event->down && !sdl.mouse_focus && !sdl.outside_capture &&
        !sdl.pointer_mode.relative_motion)
        return;

    unsigned key;

    switch (event->button) {
    case SDL_BUTTON_LEFT:   key = K_MOUSE1; break;
    case SDL_BUTTON_RIGHT:  key = K_MOUSE2; break;
    case SDL_BUTTON_MIDDLE: key = K_MOUSE3; break;
    case SDL_BUTTON_X1:     key = K_MOUSE4; break;
    case SDL_BUTTON_X2:     key = K_MOUSE5; break;
    case 6:                 key = K_MOUSE6; break;
    case 7:                 key = K_MOUSE7; break;
    case 8:                 key = K_MOUSE8; break;
    case 9:                 key = K_MOUSE9; break;
    default:
        if (event->button >= 10 && event->button < 26) {
            unsigned aux_idx = (unsigned)(event->button - 10);
            key = K_AUXFIRST + aux_idx;
            if (event->down)
                sdl.mouse_aux_mask |= (1u << aux_idx);
            else
                sdl.mouse_aux_mask &= ~(1u << aux_idx);
        } else {
            Com_DPrintf("%s: unknown button %d\n", __func__, event->button);
            return;
        }
        break;
    }

    in_pointer_mode_t mode = IN_GetPointerMode();
    if (mode.report_absolute) {
        Key_SetLastInputDevice(IN_LAST_INPUT_KBM);
        // Maintain position-before-click ordering in absolute menu mode.
        sdl_dispatch_absolute_pointer(event->x, event->y);

        if (event->button >= 1 && event->button <= 31) {
            uint32_t bit = 1u << (event->button - 1);
            if (event->down)
                sdl.mouse_button_mask |= bit;
            else
                sdl.mouse_button_mask &= ~bit;
        }
        bool want_capture = (sdl.mouse_button_mask != 0);
        if (want_capture != sdl.temp_capture) {
            SDL_CaptureMouse(want_capture);
            sdl.temp_capture = want_capture;
        }
        if (!want_capture && sdl.outside_capture) {
            sdl.outside_capture = false;
            sdl.mouse_focus = false;
            IN_NotifyPointerWindowState(false);
            UI_MouseLeave();
        }
    }

    Key_Event(key, event->down, event_time_ms(event->timestamp));
}

static void emit_wheel_steps(unsigned key, int steps, unsigned time)
{
    steps = Q_clip(steps, 0, 8);
    while (steps--) {
        Key_Event(key, true, time);
        Key_Event(key, false, time);
    }
}

static void mouse_wheel_event(SDL_MouseWheelEvent *event)
{
    if (!sdl_matches_window(event->windowID))
        return;

    unsigned time = event_time_ms(event->timestamp);
    in_pointer_owner_t owner = IN_GetPointerOwner();

    if (sdl.wheel_device != event->which || sdl.wheel_owner != owner) {
        sdl_reset_wheel_accumulator();
        sdl.wheel_device = event->which;
        sdl.wheel_owner = owner;
    }

    float sign = (event->direction == SDL_MOUSEWHEEL_FLIPPED) ? -1.0f : 1.0f;
    float fx = isfinite(event->x) ? (event->x * sign) : (float)(event->integer_x * (int)sign);
    float fy = isfinite(event->y) ? (event->y * sign) : (float)(event->integer_y * (int)sign);

    if ((fx > 0.0f && sdl.wheel_rem_x < 0.0f) || (fx < 0.0f && sdl.wheel_rem_x > 0.0f))
        sdl.wheel_rem_x = 0.0f;
    if ((fy > 0.0f && sdl.wheel_rem_y < 0.0f) || (fy < 0.0f && sdl.wheel_rem_y > 0.0f))
        sdl.wheel_rem_y = 0.0f;

    sdl.wheel_rem_x = IN_FiniteOr(sdl.wheel_rem_x + fx, 0.0f);
    sdl.wheel_rem_y = IN_FiniteOr(sdl.wheel_rem_y + fy, 0.0f);

    int steps_x = IN_TruncateFiniteFloatToInt(sdl.wheel_rem_x);
    int steps_y = IN_TruncateFiniteFloatToInt(sdl.wheel_rem_y);
    sdl.wheel_rem_x -= (float)steps_x;
    sdl.wheel_rem_y -= (float)steps_y;

    if (steps_x > 0)
        emit_wheel_steps(K_MWHEELRIGHT, steps_x, time);
    else if (steps_x < 0)
        emit_wheel_steps(K_MWHEELLEFT, -steps_x, time);

    if (steps_y > 0)
        emit_wheel_steps(K_MWHEELUP, steps_y, time);
    else if (steps_y < 0)
        emit_wheel_steps(K_MWHEELDOWN, -steps_y, time);
}

static void sdl_flush_coalesced_abs_motion(const SDL_MouseMotionEvent *ev)
{
    if (!ev || sdl.headless || Com_IsHeadless() ||
        !sdl_matches_window(ev->windowID) ||
        !(sdl.mouse_focus || sdl.outside_capture) ||
        !IN_GetPointerMode().report_absolute) {
        return;
    }

    Key_SetLastInputDevice(IN_LAST_INPUT_KBM);
    bool in_bounds = IN_FloatPointerInBounds(
        ev->x, ev->y,
        (float)sdl.win_width, (float)sdl.win_height);
    IN_NotifyPointerWindowState(in_bounds);
    sdl_dispatch_absolute_pointer(ev->x, ev->y);
}

static void pump_events(void)
{
    SDL_Event    event;
    SDL_MouseMotionEvent pending_abs;
    bool         has_pending_abs = false;
    bool         saw_rel_motion = false;
    uint32_t     poll_raw_reports = 0;
    uint32_t     poll_coalesced_batches = 0;
    bool         topology_changed = false;

    in_pointer_mode_t cached_mode = IN_GetPointerMode();
    bool cached_mode_valid = true;

    while (SDL_PollEvent(&event)) {
        if (IN_Gamepad_HandleSDLEvent(&event))
            continue;

        // Coalesce consecutive SDL_EVENT_MOUSE_MOTION packets per poll cycle (1-8 kHz mice),
        // flushing absolute coordinates strictly before any button/wheel/key event.
        if (event.type == SDL_EVENT_MOUSE_MOTION) {
            poll_raw_reports++;
            if (!sdl.headless && !Com_IsHeadless() && sdl_matches_window(event.motion.windowID)) {
                if (!cached_mode_valid) {
                    cached_mode = IN_GetPointerMode();
                    cached_mode_valid = true;
                }
                if (cached_mode.relative_motion) {
                    saw_rel_motion = true;
                } else if (cached_mode.report_absolute && (sdl.mouse_focus || sdl.outside_capture)) {
                    pending_abs = event.motion;
                    has_pending_abs = true;
                }
            }
            continue;
        }

        if (has_pending_abs) {
            sdl_flush_coalesced_abs_motion(&pending_abs);
            has_pending_abs = false;
            poll_coalesced_batches++;
        }
        cached_mode_valid = false;

        switch (event.type) {
        case SDL_EVENT_QUIT:
            Com_Quit(NULL, ERR_DISCONNECT);
            break;
        case SDL_EVENT_LOW_MEMORY:
            S_TrimMemory(true);
            break;
        case SDL_EVENT_DISPLAY_ORIENTATION:
        case SDL_EVENT_DISPLAY_ADDED:
        case SDL_EVENT_DISPLAY_REMOVED:
        case SDL_EVENT_DISPLAY_MOVED:
        case SDL_EVENT_DISPLAY_DESKTOP_MODE_CHANGED:
        case SDL_EVENT_DISPLAY_CURRENT_MODE_CHANGED:
        case SDL_EVENT_DISPLAY_CONTENT_SCALE_CHANGED:
#if SDL_VERSION_ATLEAST(3, 4, 0)
        case SDL_EVENT_DISPLAY_USABLE_BOUNDS_CHANGED:
#endif
            topology_changed = true;
            break;
        case SDL_EVENT_KEY_DOWN:
        case SDL_EVENT_KEY_UP:
            key_event(&event.key);
            break;
        case SDL_EVENT_TEXT_INPUT:
            text_input_event(&event.text);
            break;
        case SDL_EVENT_FINGER_DOWN:
        case SDL_EVENT_FINGER_MOTION:
        case SDL_EVENT_FINGER_UP:
        case SDL_EVENT_FINGER_CANCELED:
            if (!sdl.headless && !Com_IsHeadless() &&
                (!sdl_in_touchscreen || sdl_in_touchscreen->integer != 0) &&
                sdl.width > 0 && sdl.height > 0) {
                if (event.type == SDL_EVENT_FINGER_UP || event.type == SDL_EVENT_FINGER_CANCELED) {
                    if (sdl.touch_down && event.tfinger.fingerID == sdl.touch_finger) {
                        sdl.touch_down = false;
                        if (event.type == SDL_EVENT_FINGER_UP) {
                            float fx = Q_clipf(event.tfinger.x, 0.0f, 1.0f) * (float)sdl.win_width;
                            float fy = Q_clipf(event.tfinger.y, 0.0f, 1.0f) * (float)sdl.win_height;
                            sdl_dispatch_absolute_pointer(fx, fy);
                        }
                        Key_Event(K_MOUSE1, false, event_time_ms(event.tfinger.timestamp));
                    }
                } else if (Key_GetDest() & (KEY_MENU | KEY_CONSOLE)) {
                    float fx = Q_clipf(event.tfinger.x, 0.0f, 1.0f) * (float)sdl.win_width;
                    float fy = Q_clipf(event.tfinger.y, 0.0f, 1.0f) * (float)sdl.win_height;
                    if (event.type == SDL_EVENT_FINGER_DOWN) {
                        if (!sdl.touch_down) {
                            sdl.touch_down = true;
                            sdl.touch_finger = event.tfinger.fingerID;
                            Key_SetLastInputDevice(IN_LAST_INPUT_TOUCH);
                            IN_NotifyPointerWindowState(true);
                            sdl_dispatch_absolute_pointer(fx, fy);
                            Key_Event(K_MOUSE1, true, event_time_ms(event.tfinger.timestamp));
                        }
                    } else if (sdl.touch_down && event.tfinger.fingerID == sdl.touch_finger) {
                        Key_SetLastInputDevice(IN_LAST_INPUT_TOUCH);
                        IN_NotifyPointerWindowState(true);
                        sdl_dispatch_absolute_pointer(fx, fy);
                    }
                }
            }
            break;
        case SDL_EVENT_MOUSE_BUTTON_DOWN:
        case SDL_EVENT_MOUSE_BUTTON_UP:
            mouse_button_event(&event.button);
            break;
        case SDL_EVENT_MOUSE_WHEEL:
            mouse_wheel_event(&event.wheel);
            break;
        case SDL_EVENT_MOUSE_REMOVED:
            sdl_release_temp_capture();
            sdl_reset_wheel_accumulator();
            CL_ResetMouseInputState(sdl.mouse_aux_mask);
            sdl.mouse_aux_mask = 0;
            break;
        case SDL_EVENT_KEYBOARD_REMOVED:
            CL_ResetInputState();
            break;
        default:
            if (event.type >= SDL_EVENT_DISPLAY_FIRST && event.type <= SDL_EVENT_DISPLAY_LAST)
                topology_changed = true;
            else if (event.type >= SDL_EVENT_WINDOW_FIRST && event.type <= SDL_EVENT_WINDOW_LAST)
                window_event(&event.window);
            break;
        }
    }

    if (has_pending_abs) {
        sdl_flush_coalesced_abs_motion(&pending_abs);
        poll_coalesced_batches++;
    }
    if (saw_rel_motion) {
        poll_coalesced_batches++;
    }
    if (poll_raw_reports > 0) {
        IN_RecordMouseCoalesceBatch(poll_raw_reports, poll_coalesced_batches, Sys_Microseconds());
    }

    if (topology_changed) {
        VID_NotifyDisplayTopologyChanged();
        sdl_ensure_window_on_screen();
    }
}

/*
===============================================================================

MOUSE

===============================================================================
*/

static bool get_mouse_motion(int *dx, int *dy)
{
    if (!sdl.window || !sdl.mouse_initialized || !sdl.pointer_mode.relative_motion ||
        !SDL_GetWindowRelativeMouseMode(sdl.window)) {
        sdl.mouse_x = 0.0f;
        sdl.mouse_y = 0.0f;
        return false;
    }

    float mx = 0.0f, my = 0.0f;
    SDL_GetRelativeMouseState(&mx, &my);
    sdl.mouse_x = IN_FiniteOr(sdl.mouse_x + IN_FiniteOr(mx, 0.0f), 0.0f);
    sdl.mouse_y = IN_FiniteOr(sdl.mouse_y + IN_FiniteOr(my, 0.0f), 0.0f);

    *dx = IN_TruncateFiniteFloatToInt(sdl.mouse_x);
    *dy = IN_TruncateFiniteFloatToInt(sdl.mouse_y);
    sdl.mouse_x -= (float)*dx;
    sdl.mouse_y -= (float)*dy;
    return true;
}

static void warp_mouse(int x, int y)
{
    if (!sdl.window || sdl.headless || Com_IsHeadless())
        return;

    if (sdl.width && sdl.height)
        SDL_WarpMouseInWindow(sdl.window,
                              (float)x * sdl.win_width / sdl.width,
                              (float)y * sdl.win_height / sdl.height);
    else
        SDL_WarpMouseInWindow(sdl.window, (float)x, (float)y);

    sdl_gobble_motion_events();
}

static void set_text_input(bool active)
{
    if (!sdl.window)
        return;

    if (sdl.headless || Com_IsHeadless())
        active = false;

    if (active == sdl.text_input_active)
        return;

    if (active) {
        SDL_StartTextInput(sdl.window);
    } else {
        SDL_ClearComposition(sdl.window);
        SDL_StopTextInput(sdl.window);
    }
    sdl.text_input_active = active;
}

static void apply_pointer_mode(const in_pointer_mode_t *mode)
{
    if (!sdl.window || !mode)
        return;

    if (sdl.headless || Com_IsHeadless()) {
        sdl_release_temp_capture();
        SDL_SetWindowKeyboardGrab(sdl.window, false);
        SDL_SetWindowMouseGrab(sdl.window, false);
        SDL_SetWindowRelativeMouseMode(sdl.window, false);
        SDL_ShowCursor();
        memset(&sdl.pointer_mode, 0, sizeof(sdl.pointer_mode));
        sdl.pointer_mode.show_system_cursor = true;
        return;
    }

    bool rel_changed = (sdl.pointer_mode.relative_motion != mode->relative_motion);
    bool want_confine = mode->relative_motion && mode->confine_to_window;

    if (mode->relative_motion || !mode->report_absolute) {
        sdl_release_temp_capture();
    }

    SDL_SetWindowRelativeMouseMode(sdl.window, mode->relative_motion);
    SDL_SetWindowMouseGrab(sdl.window, want_confine);

    if (mode->show_system_cursor)
        SDL_ShowCursor();
    else
        SDL_HideCursor();

    if (rel_changed) {
        sdl_gobble_motion_events();
        sdl_reset_wheel_accumulator();
    }

    sdl.pointer_mode = *mode;
    sdl.pointer_mode.confine_to_window = want_confine;
    sdl_apply_keyboard_grab();
}

static const char *get_mouse_mode(void)
{
    if (!sdl.mouse_initialized)
        return "disabled";
    if (sdl.pointer_mode.relative_motion)
        return "sdl3-relative";
    if (sdl.pointer_mode.report_absolute)
        return "sdl3-absolute";
    return "sdl3-idle";
}

static void shutdown_mouse(void)
{
    sdl_release_temp_capture();
    if (sdl.window) {
        set_text_input(false);
        SDL_SetWindowKeyboardGrab(sdl.window, false);
        SDL_SetWindowMouseGrab(sdl.window, false);
        SDL_SetWindowRelativeMouseMode(sdl.window, false);
    }
    sdl.mouse_x = 0.0f;
    sdl.mouse_y = 0.0f;
    sdl.mouse_initialized = false;
    memset(&sdl.pointer_mode, 0, sizeof(sdl.pointer_mode));
    SDL_ShowCursor();
}

static bool init_mouse(void)
{
    if (sdl.headless || Com_IsHeadless()) {
        return false;
    }

    if (!SDL_WasInit(SDL_INIT_VIDEO) || !sdl.window) {
        return false;
    }

    sdl.window_id = SDL_GetWindowID(sdl.window);
    sdl.mouse_x = 0.0f;
    sdl.mouse_y = 0.0f;
    sdl.mouse_initialized = true;
    sdl_reset_wheel_accumulator();
    Com_Printf("SDL3 mouse initialized.\n");
    return true;
}

static void grab_mouse(bool grab)
{
    in_pointer_mode_t mode = IN_GetPointerMode();
    if (!grab) {
        mode.relative_motion = false;
        mode.confine_to_window = false;
        mode.show_system_cursor = true;
        mode.recenter_pointer = false;
    }
    apply_pointer_mode(&mode);
}

static bool is_headless(void)
{
    return sdl.headless;
}

static bool has_screen_keyboard_support(void)
{
    return SDL_HasScreenKeyboardSupport();
}

static bool probe(void)
{
    return true;
}

const vid_driver_t vid_sdl = {
    .name = "sdl",

    .probe = probe,
    .init = init,
    .shutdown = shutdown,
    .fatal_shutdown = fatal_shutdown,
    .pump_events = pump_events,

    .get_mode_list = get_mode_list,
    .get_displays = get_displays,
    .get_dpi_scale = get_dpi_scale,
    .get_dpi_scale_float = get_dpi_scale_float,
    .set_mode = set_mode,
    .minimize = minimize,
    .update_icon = update_icon,
    .set_screensaver_inhibit = set_screensaver_inhibit,
    .set_minimize_on_focus_loss = set_minimize_on_focus_loss,
    .flash_window = flash_window,
    .center_window = center_window,
    .set_maximized = set_maximized,
    .is_maximized = is_maximized,
    .get_window_hdr_state = get_window_hdr_state,

    .get_proc_addr = get_proc_addr,
    .swap_buffers = swap_buffers,
    .swap_interval = swap_interval,

    .get_selection_data = get_selection_data,
    .get_clipboard_data = get_clipboard_data,
    .set_clipboard_data = set_clipboard_data,

    .init_mouse = init_mouse,
    .shutdown_mouse = shutdown_mouse,
    .grab_mouse = grab_mouse,
    .apply_pointer_mode = apply_pointer_mode,
    .set_text_input = set_text_input,
    .get_mouse_mode = get_mouse_mode,
    .warp_mouse = warp_mouse,
    .get_mouse_motion = get_mouse_motion,
    .get_native_window = get_native_window,
    .is_headless = is_headless,
    .has_screen_keyboard_support = has_screen_keyboard_support,

    .native_text_input = true,
};
