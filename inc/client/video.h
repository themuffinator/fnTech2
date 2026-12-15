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

#pragma once

#include <stdint.h>
#include "client/input_policy.h"

typedef enum {
    VID_NATIVE_NONE = 0,
    VID_NATIVE_WIN32,
    VID_NATIVE_X11,
    VID_NATIVE_WAYLAND,
    VID_NATIVE_SDL,
} vid_native_platform_t;

typedef struct vid_native_window_s {
    vid_native_platform_t platform;
    union {
        struct {
            void *hinstance;
            void *hwnd;
            void *hdc;
        } win32;
        struct {
            void *display;
            uintptr_t window;
        } x11;
        struct {
            void *display;
            void *surface;
        } wayland;
        struct {
            void *window;
        } sdl;
    } handle;
} vid_native_window_t;

typedef enum {
    VID_MODE_WINDOWED = 0,
    VID_MODE_BORDERLESS = 1,
    VID_MODE_EXCLUSIVE = 2,
} vid_display_mode_t;

#define VID_MAX_DISPLAYS        16
#define VID_RESIZE_DEBOUNCE_MS  100u

typedef struct {
    int x;
    int y;
} vid_window_pos_t;

typedef struct {
    int x;
    int y;
    int width;
    int height;
} vid_window_bounds_t;

typedef struct {
    int left;
    int top;
    int right;
    int bottom;
} vid_window_insets_t;

typedef struct {
    int width;
    int height;
    int refresh_rate;
} vid_mode_desc_t;

typedef struct {
    int  width;
    int  height;
    int  flags;
    bool preserve_window;
} vid_resize_request_t;

typedef struct {
    vid_resize_request_t request;
    uint32_t             deadline;
    bool                 pending;
} vid_resize_scheduler_t;

typedef struct {
    int   index;
    int   x;
    int   y;
    int   width;
    int   height;
    int   work_x;
    int   work_y;
    int   work_width;
    int   work_height;
    int   refresh_rate;
    bool  primary;
    bool  hdr_supported;
    bool  hdr_enabled;
    float sdr_white_nits;
    float hdr_headroom;
    char  name[64];
} vid_display_info_t;

typedef struct {
    const char *name;

    bool (*probe)(void);
    bool (*init)(void);
    void (*shutdown)(void);
    void (*fatal_shutdown)(void);
    void (*pump_events)(void);

    char *(*get_mode_list)(void);
    int (*get_displays)(vid_display_info_t *out, int max_displays);
    int (*get_dpi_scale)(void);
    float (*get_dpi_scale_float)(void);
    void (*set_mode)(void);
    void (*minimize)(void);
    void (*update_gamma)(const byte *table);
    void (*update_icon)(void);
    void (*set_screensaver_inhibit)(bool inhibit);
    void (*set_minimize_on_focus_loss)(bool minimize);
    void (*flash_window)(bool urgent);
    void (*center_window)(void);
    void (*set_maximized)(bool maximized);
    bool (*is_maximized)(void);
    bool (*get_window_hdr_state)(bool *hdr_enabled, float *sdr_white_nits,
                                 float *hdr_headroom);

    void *(*get_proc_addr)(const char *sym);
    void (*swap_buffers)(void);
    void (*swap_interval)(int val);

    char *(*get_selection_data)(void);
    char *(*get_clipboard_data)(void);
    void (*set_clipboard_data)(const char *data);

    bool (*init_mouse)(void);
    void (*shutdown_mouse)(void);
    void (*grab_mouse)(bool grab);
    void (*apply_pointer_mode)(const in_pointer_mode_t *mode);
    void (*set_text_input)(bool active);
    const char *(*get_mouse_mode)(void);
    void (*warp_mouse)(int x, int y);
    bool (*get_mouse_motion)(int *dx, int *dy);
    bool (*get_native_window)(vid_native_window_t *out);
    bool (*is_headless)(void);
    bool (*has_screen_keyboard_support)(void);

    bool native_text_input;
} vid_driver_t;

extern cvar_t       *vid_geometry;
extern cvar_t       *vid_modelist;
extern cvar_t       *vid_fullscreen;
extern cvar_t       *_vid_fullscreen;
extern cvar_t       *vid_display;
extern cvar_t       *cl_gameIcon;
extern cvar_t       *r_ignorehwgamma;
extern cvar_t       *r_noFastRestart;
extern cvar_t       *r_noborder;
extern cvar_t       *r_displayRefresh;
extern cvar_t       *r_centerWindow;
extern cvar_t       *r_inhibitScreenSaver;
extern cvar_t       *r_minimizeOnFocusLoss;
extern cvar_t       *cl_flashWindow;
extern cvar_t       *vid_maximized;

extern const vid_driver_t   *vid;

vid_display_mode_t VID_GetDisplayMode(void);
bool VID_GetFullscreen(vrect_t *rc, int *freq_p, int *depth_p);
bool VID_GetGeometry(vrect_t *rc);
void VID_SetGeometry(const vrect_t *rc);
int  VID_GetDisplayIndex(void);
int  VID_GetDisplays(vid_display_info_t *out, int max_displays);
int  VID_GetEffectiveRefreshRate(int mode_freq);
bool VID_IsDisplayMovePending(void);
float VID_GetDpiScaleFloat(void);

int  VID_SaturateInt64ToInt(int64_t value);
float VID_NormalizeDpiScale(float raw_scale);
int  VID_RoundDpiScale(float raw_scale);
int  VID_ComputeUnfocusedFpsCap(int unfocused_cvar, bool in_game);
bool VID_ShouldInhibitScreenSaver(int inhibit_cvar, bool focused, bool minimized);
bool VID_ShouldMinimizeOnFocusLoss(int policy_cvar, int display_count,
                                   bool exclusive_fullscreen);
int  VID_NextDisplayIndex(int current_display, int display_count);
int  VID_PrevDisplayIndex(int current_display, int display_count);
bool VID_ShouldEnableHdrOutput(int hdr_cvar, bool os_hdr_enabled);
float VID_ResolvePaperWhiteNits(float paper_white_cvar, float os_sdr_white_nits);
bool VID_ShouldThrottleOccluded(bool occluded, bool minimized, bool focused);
bool VID_FormatWindowGeometry(int width, int height, bool include_pos,
                              int x, int y, char *out, size_t out_size);
vid_window_pos_t VID_OuterOriginFromClient(vid_window_pos_t client_origin,
                                           vid_window_insets_t decorations);
vid_window_bounds_t VID_OuterBoundsFromClient(vid_window_pos_t client_origin,
                                              int client_width, int client_height,
                                              vid_window_insets_t decorations);
vid_window_pos_t VID_ConstrainClientOrigin(vid_window_pos_t desired,
                                           int client_width, int client_height,
                                           vid_window_bounds_t usable,
                                           vid_window_insets_t decorations);
vid_window_pos_t VID_CenterClientOrigin(int client_width, int client_height,
                                        vid_window_bounds_t usable,
                                        vid_window_insets_t decorations);
int  VID_SelectDisplayForRect(vid_window_bounds_t rect,
                              const vid_display_info_t *displays,
                              int display_count,
                              int preferred_display);
vid_window_pos_t VID_ConstrainWindowToDisplays(vid_window_pos_t desired_client_origin,
                                               int client_width, int client_height,
                                               vid_window_insets_t decorations,
                                               const vid_display_info_t *displays,
                                               int display_count,
                                               int preferred_display,
                                               int *selected_display_out);
vid_window_pos_t VID_CenterWindowOnDisplay(int client_width, int client_height,
                                           vid_window_insets_t decorations,
                                           const vid_display_info_t *displays,
                                           int display_count,
                                           int preferred_display,
                                           int *selected_display_out);
void VID_SortDisplaysPrimaryFirst(vid_display_info_t *displays, int count);
bool VID_ShouldUseExclusiveFullscreen(vid_display_mode_t requested_mode,
                                      const vid_mode_desc_t *requested_fullscreen,
                                      const vid_mode_desc_t *desktop_mode,
                                      int explicit_refresh_rate,
                                      bool platform_allows_exclusive);

void VID_ResizeScheduler_Reset(vid_resize_scheduler_t *sched);
bool VID_ResizeScheduler_Notify(vid_resize_scheduler_t *sched, uint32_t now_ms,
                                int width, int height, int flags, bool preserve_window);
void VID_ResizeScheduler_Complete(vid_resize_scheduler_t *sched, uint32_t now_ms);
bool VID_ResizeScheduler_ConsumeIfReady(vid_resize_scheduler_t *sched, uint32_t now_ms,
                                        vid_resize_request_t *out_request);
bool VID_ResizeScheduler_Pending(const vid_resize_scheduler_t *sched);

void VID_NotifyWindowResize(int width, int height, int flags, bool preserve_window);
void VID_CompleteWindowResize(void);
void VID_CancelWindowResize(void);
void VID_NotifyDisplayTopologyChanged(void);
void VID_UpdatePowerAndFocusPolicies(void);
void VID_SyncDisplayIndexFromWindow(int display_index);
void VID_SyncMaximizedState(bool maximized);
void VID_NotifyWindowOccluded(bool occluded);
bool VID_IsWindowOccluded(void);
void VID_FlashWindow(bool urgent);
bool VID_GetActiveDisplayHdrState(bool *hdr_enabled, float *sdr_white_nits,
                                  float *hdr_headroom);
float VID_GetEffectivePaperWhiteNits(float cvar_value);

void VID_ClampWindowRectToWorkAreas(vrect_t *rc,
                                    const vid_display_info_t *displays,
                                    int display_count,
                                    int preferred_display);
bool VID_ShouldUseHardwareGamma(int vid_hwgamma_val, int r_ignorehwgamma_val);
bool VID_TryFastRestart(void);
void VID_UpdateIcon(void);
void VID_ToggleFullscreen(void);
bool VID_IsVulkanRenderer(void);
