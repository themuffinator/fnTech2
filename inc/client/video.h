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

#define VID_MAX_DISPLAYS 16

typedef struct {
    int  index;
    int  x;
    int  y;
    int  width;
    int  height;
    int  work_x;
    int  work_y;
    int  work_width;
    int  work_height;
    bool primary;
    char name[64];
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
    void (*set_mode)(void);
    void (*update_gamma)(const byte *table);
    void (*update_icon)(void);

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

extern const vid_driver_t   *vid;

vid_display_mode_t VID_GetDisplayMode(void);
bool VID_GetFullscreen(vrect_t *rc, int *freq_p, int *depth_p);
bool VID_GetGeometry(vrect_t *rc);
void VID_SetGeometry(const vrect_t *rc);
int  VID_GetDisplayIndex(void);
int  VID_GetDisplays(vid_display_info_t *out, int max_displays);
void VID_ClampWindowRectToWorkAreas(vrect_t *rc,
                                    const vid_display_info_t *displays,
                                    int display_count,
                                    int preferred_display);
bool VID_ShouldUseHardwareGamma(int vid_hwgamma_val, int r_ignorehwgamma_val);
bool VID_TryFastRestart(void);
void VID_UpdateIcon(void);
void VID_ToggleFullscreen(void);
bool VID_IsVulkanRenderer(void);
