/*
Copyright (C) 2022 Andrey Nazarov

This program is free software; you can redistribute it and/or
modify it under the terms of the GNU General Public License
as published by the Free Software Foundation; either version 2
of the License, or (at your option) any later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.

See the GNU General Public License for more details.

You should have received a copy of the GNU General Public License
along with this program; if not, write to the Free Software
Foundation, Inc., 59 Temple Place - Suite 330, Boston, MA  02111-1307, USA.
*/

#include "shared/shared.h"
#include "common/cvar.h"
#include "common/cmd.h"
#include "common/common.h"
#include "common/game_icon.h"
#include "common/game_profile.h"
#include "common/zone.h"
#include "client/client.h"
#include "client/input.h"
#include "client/keys.h"
#include "client/video.h"
#include "client/ui.h"
#include "refresh/refresh.h"
#include "system/system.h"
#include "keytables/keytables.h"

#include <wayland-client.h>
#include <wayland-cursor.h>
#include <wayland-egl.h>

#include <libdecor.h>

#include "relative-pointer-unstable-v1.h"
#include "pointer-constraints-unstable-v1.h"
#include "primary-selection-unstable-v1.h"
#if USE_WAYLAND_CURSOR_SHAPE
#include "cursor-shape-v1.h"
#endif
#if USE_WAYLAND_FRACTIONAL_SCALE
#include "fractional-scale-v1.h"
#include "viewporter.h"
#endif
#if USE_WAYLAND_IDLE_INHIBIT
#include "idle-inhibit-unstable-v1.h"
#endif
#if USE_WAYLAND_TEARING_CONTROL
#include "tearing-control-v1.h"
#endif
#if USE_WAYLAND_CONTENT_TYPE
#include "content-type-v1.h"
#endif
#if USE_WAYLAND_XDG_ACTIVATION
#include "xdg-activation-v1.h"
#endif

#include <linux/input-event-codes.h>

#include <EGL/egl.h>

#include <fcntl.h>
#include <unistd.h>
#include <poll.h>

struct output {
    struct wl_list link;
    struct wl_list surf;
    uint32_t id;
    int scale;
    int x;
    int y;
    int width;
    int height;
    int refresh_rate;
    bool done_once;
    char name[64];
    struct wl_output *wl_output;
};

static struct {
    struct wl_display *display;
    struct wl_registry *registry;
    struct wl_compositor *compositor;
    struct wl_surface *surface;
    struct libdecor *libdecor;
    struct libdecor_frame *frame;
    struct wl_egl_window *egl_window;
    struct wl_seat *seat;
    struct wl_pointer *pointer;
    struct wl_keyboard *keyboard;
    struct wl_shm *shm;
    struct wl_cursor_theme *cursor_theme;
    struct wl_surface *cursor_surface;
    struct wl_buffer *cursor_buffer;
    int cursor_width;
    int cursor_height;
#if USE_WAYLAND_CURSOR_SHAPE
    struct wp_cursor_shape_manager_v1 *cursor_shape_manager;
    struct wp_cursor_shape_device_v1 *cursor_shape_device;
#endif
#if USE_WAYLAND_FRACTIONAL_SCALE
    struct wp_fractional_scale_manager_v1 *fractional_scale_manager;
    struct wp_fractional_scale_v1 *fractional_scale;
    struct wp_viewporter *viewporter;
    struct wp_viewport *viewport;
    uint32_t fractional_scale_120;
#endif
#if USE_WAYLAND_IDLE_INHIBIT
    struct zwp_idle_inhibit_manager_v1 *idle_inhibit_manager;
    struct zwp_idle_inhibitor_v1 *idle_inhibitor;
#endif
#if USE_WAYLAND_TEARING_CONTROL
    struct wp_tearing_control_manager_v1 *tearing_control_manager;
    struct wp_tearing_control_v1 *tearing_control;
#endif
#if USE_WAYLAND_CONTENT_TYPE
    struct wp_content_type_manager_v1 *content_type_manager;
    struct wp_content_type_v1 *content_type;
#endif
#if USE_WAYLAND_XDG_ACTIVATION
    struct xdg_activation_v1 *xdg_activation;
    struct xdg_activation_token_v1 *activation_token;
#endif
    int preferred_buffer_scale;
    bool maximized;
    struct wl_data_device_manager *data_device_manager;
    struct wl_data_device *data_device;
    struct wl_data_offer *data_offer;
    struct wl_data_offer *pending_data_offer;
    struct wl_data_source *data_source;
    struct zwp_relative_pointer_manager_v1 *rel_pointer_manager;
    struct zwp_relative_pointer_v1 *rel_pointer;
    struct zwp_pointer_constraints_v1 *pointer_constraints;
    struct zwp_locked_pointer_v1 *locked_pointer;
    struct zwp_primary_selection_device_manager_v1 *selection_device_manager;
    struct zwp_primary_selection_device_v1 *selection_device;
    struct zwp_primary_selection_offer_v1 *selection_offer;
    struct zwp_primary_selection_offer_v1 *pending_selection_offer;

    EGLDisplay egl_display;
    EGLSurface egl_surface;
    EGLContext egl_context;

    int scale_factor;
    int width;
    int height;
    vidFlags_t flags;
    bool configured;
    bool ready;

    bool mouse_grabbed;
    in_pointer_mode_t pointer_mode;
    wl_fixed_t rel_mouse_x;
    wl_fixed_t rel_mouse_y;
    wl_fixed_t abs_mouse_x;
    wl_fixed_t abs_mouse_y;

    bool pointer_focus;
    uint32_t pointer_enter_serial;
    int cursor_hotspot_x;
    int cursor_hotspot_y;

    uint32_t keyboard_enter_serial;
    int32_t keyrepeat_delta;
    int32_t keyrepeat_delay;
    int lastkeydown;
    unsigned keydown_time;
    unsigned keyrepeat_time;

    char *clipboard_data;
    const char *data_offer_type;
    const char *pending_data_offer_type;
    const char *selection_offer_type;
    const char *pending_selection_offer_type;

    struct wl_list outputs;
    struct wl_list surface_outputs;
} wl;

static const char *proxy_tag = APPLICATION;

static bool wl_using_fractional_scale(void)
{
#if USE_WAYLAND_FRACTIONAL_SCALE
    return wl.viewport != NULL && wl.fractional_scale_120 > 0u;
#else
    return false;
#endif
}

static float wl_get_scale_float(void)
{
#if USE_WAYLAND_FRACTIONAL_SCALE
    if (wl_using_fractional_scale())
        return VID_NormalizeDpiScale((float)wl.fractional_scale_120 / 120.0f);
#endif
    return VID_NormalizeDpiScale((float)(wl.scale_factor > 0 ? wl.scale_factor : 1));
}

static void wl_get_buffer_size(int *out_w, int *out_h)
{
    int w = wl.width;
    int h = wl.height;
#if USE_WAYLAND_FRACTIONAL_SCALE
    if (wl_using_fractional_scale()) {
        w = (int)(((int64_t)wl.width * (int64_t)wl.fractional_scale_120 + 60) / 120);
        h = (int)(((int64_t)wl.height * (int64_t)wl.fractional_scale_120 + 60) / 120);
    } else
#endif
    {
        int s = wl.scale_factor > 0 ? wl.scale_factor : 1;
        w = wl.width * s;
        h = wl.height * s;
    }
    if (out_w)
        *out_w = w;
    if (out_h)
        *out_h = h;
}

static void wl_apply_surface_scale(void)
{
    if (!wl.surface)
        return;

#if USE_WAYLAND_FRACTIONAL_SCALE
    if (wl_using_fractional_scale()) {
        wl_surface_set_buffer_scale(wl.surface, 1);
        if (wl.width > 0 && wl.height > 0)
            wp_viewport_set_destination(wl.viewport, wl.width, wl.height);
        return;
    }
    if (wl.viewport)
        wp_viewport_set_destination(wl.viewport, -1, -1);
#endif
    wl_surface_set_buffer_scale(wl.surface, wl.scale_factor > 0 ? wl.scale_factor : 1);
}


/*
===============================================================================

SEAT

===============================================================================
*/

static void set_cursor(void)
{
    if (!wl.pointer || !wl.pointer_focus)
        return;

    if (!wl.pointer_mode.show_system_cursor) {
        wl_pointer_set_cursor(wl.pointer, wl.pointer_enter_serial, NULL, 0, 0);
        return;
    }

#if USE_WAYLAND_CURSOR_SHAPE
    if (wl.cursor_shape_manager && !wl.cursor_shape_device) {
        wl.cursor_shape_device = wp_cursor_shape_manager_v1_get_pointer(
            wl.cursor_shape_manager, wl.pointer);
    }
    if (wl.cursor_shape_device) {
        wp_cursor_shape_device_v1_set_shape(
            wl.cursor_shape_device, wl.pointer_enter_serial,
            WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_DEFAULT);
        return;
    }
#endif

    if (wl.cursor_surface && wl.cursor_buffer) {
        wl_surface_set_buffer_scale(wl.cursor_surface, wl.scale_factor);
        wl_surface_attach(wl.cursor_surface, wl.cursor_buffer, 0, 0);
        wl_surface_damage(wl.cursor_surface, 0, 0, wl.cursor_width, wl.cursor_height);
        wl_surface_commit(wl.cursor_surface);
        wl_pointer_set_cursor(wl.pointer, wl.pointer_enter_serial, wl.cursor_surface,
                              wl.cursor_hotspot_x, wl.cursor_hotspot_y);
    }
}

static void pointer_dispatch_absolute(wl_fixed_t sx, wl_fixed_t sy)
{
    if (!IN_GetPointerMode().report_absolute)
        return;

    int host_w = 0, host_h = 0;
    wl_get_buffer_size(&host_w, &host_h);
    float scale = wl_get_scale_float();
    in_pointer_pos_t pos = IN_ProjectPointerToDrawable(
        Q_rint(wl_fixed_to_double(sx) * scale),
        Q_rint(wl_fixed_to_double(sy) * scale),
        host_w, host_h,
        r_config.width, r_config.height);
    UI_MouseEvent(pos.x, pos.y);
}

static void pointer_handle_enter(void *data, struct wl_pointer *pointer,
                                 uint32_t serial, struct wl_surface *surface,
                                 wl_fixed_t sx, wl_fixed_t sy)
{
    if (surface == wl.surface) {
        wl.pointer_enter_serial = serial;
        wl.pointer_focus = true;
        IN_NotifyPointerWindowState(true);
        UI_MouseEnter();
        set_cursor();
        pointer_dispatch_absolute(sx, sy);
    }
}

static void pointer_handle_leave(void *data, struct wl_pointer *pointer,
                                 uint32_t serial, struct wl_surface *surface)
{
    if (surface == wl.surface) {
        wl.pointer_focus = false;
        IN_NotifyPointerWindowState(false);
        UI_MouseLeave();
    }
}

static void pointer_handle_motion(void *data, struct wl_pointer *pointer,
                                  uint32_t time, wl_fixed_t sx, wl_fixed_t sy)
{
    if (wl.pointer_focus) {
        pointer_dispatch_absolute(sx, sy);
    }
}

static void pointer_handle_button(void *data, struct wl_pointer *wl_pointer,
                                  uint32_t serial, uint32_t time, uint32_t button,
                                  uint32_t state)
{
    bool down = state == WL_POINTER_BUTTON_STATE_PRESSED;
    int key;

    if (!wl.pointer_focus && down)
        return;

    switch (button) {
    case BTN_LEFT:    key = K_MOUSE1; break;
    case BTN_RIGHT:   key = K_MOUSE2; break;
    case BTN_MIDDLE:  key = K_MOUSE3; break;
    case BTN_SIDE:    key = K_MOUSE4; break;
    case BTN_EXTRA:   key = K_MOUSE5; break;
    case BTN_BACK:    key = K_MOUSE6; break;
    case BTN_FORWARD: key = K_MOUSE7; break;
    default:
        Com_DPrintf("Unknown button %d\n", button);
        return;
    }

    Key_Event(key, down, time);
}

static void pointer_handle_axis(void *data, struct wl_pointer *wl_pointer,
                                uint32_t time, uint32_t axis, wl_fixed_t value)
{
    if (!wl.pointer_focus)
        return;

    switch (axis) {
    case WL_POINTER_AXIS_VERTICAL_SCROLL:
        if (value < 0) {
            Key_Event(K_MWHEELUP, true, time);
            Key_Event(K_MWHEELUP, false, time);
        } else if (value > 0) {
            Key_Event(K_MWHEELDOWN, true, time);
            Key_Event(K_MWHEELDOWN, false, time);
        }
        break;
    case WL_POINTER_AXIS_HORIZONTAL_SCROLL:
        if (value > 0) {
            Key_Event(K_MWHEELRIGHT, true, time);
            Key_Event(K_MWHEELRIGHT, false, time);
        } else if (value < 0) {
            Key_Event(K_MWHEELLEFT, true, time);
            Key_Event(K_MWHEELLEFT, false, time);
        }
        break;
    }
}

static const struct wl_pointer_listener pointer_listener = {
    pointer_handle_enter,
    pointer_handle_leave,
    pointer_handle_motion,
    pointer_handle_button,
    pointer_handle_axis,
};

static void keyboard_handle_keymap(void *data, struct wl_keyboard *wl_keyboard,
                                   uint32_t format, int32_t fd, uint32_t size)
{
    close(fd);
}

static void keyboard_handle_enter(void *data, struct wl_keyboard *wl_keyboard,
                                  uint32_t serial, struct wl_surface *surface,
                                  struct wl_array *keys)
{
    if (surface == wl.surface) {
        wl.keyboard_enter_serial = serial;
        CL_Activate(ACT_ACTIVATED);
    }
}

static void keyboard_handle_leave(void *data, struct wl_keyboard *wl_keyboard,
                                  uint32_t serial, struct wl_surface *surface)
{
    if (surface != wl.surface)
        return;

    CL_Activate(ACT_RESTORED);

    if (wl.data_offer) {
        wl_data_offer_destroy(wl.data_offer);
        wl.data_offer = NULL;
    }

    if (wl.selection_offer) {
        zwp_primary_selection_offer_v1_destroy(wl.selection_offer);
        wl.selection_offer = NULL;
    }

    wl.lastkeydown = 0;
}

static void keyboard_handle_key(void *data, struct wl_keyboard *wl_keyboard,
                                uint32_t serial, uint32_t time, uint32_t ev_key,
                                uint32_t state)
{
    bool down = state == WL_KEYBOARD_KEY_STATE_PRESSED;
    int key = 0;

    if (ev_key < keytable_evdev.count)
        key = keytable_evdev.keys[ev_key];

    if (!key) {
        Com_DPrintf("Unknown key %d\n", ev_key);
        return;
    }

    Key_Event2(key, down, time);

    if (down) {
        wl.lastkeydown = key;
        wl.keydown_time = com_eventTime;
    } else if (key == wl.lastkeydown) {
        wl.lastkeydown = 0;
    }
}

static void keyboard_handle_modifiers(void *data, struct wl_keyboard *wl_keyboard,
                                      uint32_t serial, uint32_t mods_depressed,
                                      uint32_t mods_latched, uint32_t mods_confined,
                                      uint32_t group)
{
}

static void keyboard_handle_repeat_info(void *data, struct wl_keyboard *wl_keyboard,
                                        int32_t rate, int32_t delay)
{
    wl.keyrepeat_delta = rate ? 1000 / rate : 0;
    wl.keyrepeat_delay = delay;
}

static const struct wl_keyboard_listener keyboard_listener = {
    keyboard_handle_keymap,
    keyboard_handle_enter,
    keyboard_handle_leave,
    keyboard_handle_key,
    keyboard_handle_modifiers,
    keyboard_handle_repeat_info,
};

static void apply_pointer_mode(const in_pointer_mode_t *mode);

static void seat_handle_caps(void *data, struct wl_seat *seat, enum wl_seat_capability caps)
{
    if ((caps & WL_SEAT_CAPABILITY_POINTER) && !wl.pointer) {
        wl.pointer = wl_seat_get_pointer(seat);
        wl_pointer_add_listener(wl.pointer, &pointer_listener, NULL);
#if USE_WAYLAND_CURSOR_SHAPE
        if (wl.cursor_shape_manager && !wl.cursor_shape_device) {
            wl.cursor_shape_device = wp_cursor_shape_manager_v1_get_pointer(
                wl.cursor_shape_manager, wl.pointer);
        }
#endif
        if (wl.pointer_mode.relative_motion && wl.surface) {
            in_pointer_mode_t mode = wl.pointer_mode;
            apply_pointer_mode(&mode);
        }
    } else if (!(caps & WL_SEAT_CAPABILITY_POINTER) && wl.pointer) {
        if (wl.rel_pointer) {
            zwp_relative_pointer_v1_destroy(wl.rel_pointer);
            wl.rel_pointer = NULL;
        }
        if (wl.locked_pointer) {
            zwp_locked_pointer_v1_destroy(wl.locked_pointer);
            wl.locked_pointer = NULL;
        }
        wl.mouse_grabbed = false;
        wl.pointer_focus = false;
        wl.rel_mouse_x = 0;
        wl.rel_mouse_y = 0;
#if USE_WAYLAND_CURSOR_SHAPE
        if (wl.cursor_shape_device) {
            wp_cursor_shape_device_v1_destroy(wl.cursor_shape_device);
            wl.cursor_shape_device = NULL;
        }
#endif
        wl_pointer_destroy(wl.pointer);
        wl.pointer = NULL;
    }

    if ((caps & WL_SEAT_CAPABILITY_KEYBOARD) && !wl.keyboard) {
        wl.keyboard = wl_seat_get_keyboard(seat);
        wl_keyboard_add_listener(wl.keyboard, &keyboard_listener, NULL);
    } else if (!(caps & WL_SEAT_CAPABILITY_KEYBOARD) && wl.keyboard) {
        wl_keyboard_destroy(wl.keyboard);
        wl.keyboard = NULL;
    }
}

static const struct wl_seat_listener seat_listener = {
    seat_handle_caps,
};


/*
===============================================================================

SURFACE

===============================================================================
*/

static void reload_cursor(void)
{
    if (!wl.shm)
        return;

    const char *size_str = getenv("XCURSOR_SIZE");
    int size = 24;
    if (size_str) {
        char *end;
        long s = strtol(size_str, &end, 10);
        if (s > 0 && s <= INT_MAX / wl.scale_factor && !*end)
            size = s;
    }

    if (wl.cursor_theme) {
        wl_cursor_theme_destroy(wl.cursor_theme);
        wl.cursor_theme = NULL;
    }
    wl.cursor_buffer = NULL;
    wl.cursor_width = 0;
    wl.cursor_height = 0;

    const char *theme = getenv("XCURSOR_THEME");
    if (!(wl.cursor_theme = wl_cursor_theme_load(theme, size * wl.scale_factor, wl.shm)))
        return;

    static const char *const cursor_names[] = { "default", "left_ptr", "arrow" };
    struct wl_cursor *cursor = NULL;
    for (size_t i = 0; i < q_countof(cursor_names) && !cursor; i++) {
        cursor = wl_cursor_theme_get_cursor(wl.cursor_theme, cursor_names[i]);
    }
    if (!cursor || !cursor->image_count)
        return;

    struct wl_cursor_image *image = cursor->images[0];
    wl.cursor_hotspot_x = image->hotspot_x / wl.scale_factor;
    wl.cursor_hotspot_y = image->hotspot_y / wl.scale_factor;

    struct wl_buffer *buffer = wl_cursor_image_get_buffer(image);
    if (!buffer)
        return;

    wl.cursor_buffer = buffer;
    wl.cursor_width = image->width;
    wl.cursor_height = image->height;
    wl_surface_set_buffer_scale(wl.cursor_surface, wl.scale_factor);
    wl_surface_attach(wl.cursor_surface, buffer, 0, 0);
    wl_surface_damage(wl.cursor_surface, 0, 0, image->width, image->height);
    wl_surface_commit(wl.cursor_surface);
    if (wl.pointer_focus && wl.pointer_mode.show_system_cursor) {
        set_cursor();
    }
}

static void mode_changed(void)
{
    int width = 0, height = 0;
    wl_get_buffer_size(&width, &height);
    if (width < 4 || height < 4)
        return;

    wl_apply_surface_scale();

    if (wl.egl_window)
        wl_egl_window_resize(wl.egl_window, width, height, 0, 0);

    if (!wl.ready)
        return;

    VID_CancelWindowResize();
    R_ModeChanged(width, height, wl.flags);
    SCR_ModeChanged();
}

static void schedule_mode_changed(void)
{
    int width = 0, height = 0;
    wl_get_buffer_size(&width, &height);
    if (width < 4 || height < 4)
        return;

    wl_apply_surface_scale();

    if (wl.egl_window)
        wl_egl_window_resize(wl.egl_window, width, height, 0, 0);

    if (!wl.ready)
        return;

    VID_NotifyWindowResize(width, height, wl.flags, true);
}

static void update_scale(void)
{
    if (wl_using_fractional_scale()) {
        wl_apply_surface_scale();
        wl_surface_commit(wl.surface);
        return;
    }

    if (wl.preferred_buffer_scale > 0)
        return;

    struct output *output;
    int scale = 1;

    wl_list_for_each(output, &wl.surface_outputs, surf)
        scale = max(scale, output->scale);

    int prev_scale = wl.scale_factor;
    wl.scale_factor = scale;
    wl_apply_surface_scale();
    wl_surface_commit(wl.surface);
    if (prev_scale != scale) {
        reload_cursor();
        mode_changed();
    }
}

#if USE_WAYLAND_FRACTIONAL_SCALE
static void fractional_scale_handle_preferred(void *data,
                                              struct wp_fractional_scale_v1 *fs,
                                              uint32_t scale_120)
{
    (void)data;
    (void)fs;
    if (scale_120 == 0u)
        return;
    if (wl.fractional_scale_120 != scale_120) {
        wl.fractional_scale_120 = scale_120;
        int rounded = VID_RoundDpiScale((float)scale_120 / 120.0f);
        if (wl.scale_factor != rounded) {
            wl.scale_factor = rounded;
            reload_cursor();
        }
        wl_apply_surface_scale();
        if (wl.surface)
            wl_surface_commit(wl.surface);
        mode_changed();
    }
}

static const struct wp_fractional_scale_v1_listener fractional_scale_listener = {
    .preferred_scale = fractional_scale_handle_preferred,
};
#endif

static void surface_handle_enter(void *data, struct wl_surface *wl_surface,
                                 struct wl_output *wl_output)
{
    if (wl_proxy_get_tag((struct wl_proxy *)wl_output) != &proxy_tag)
        return;

    struct output *output = wl_output_get_user_data(wl_output);
    if (!output)
        return;
    if (!wl_list_empty(&output->surf))
        return;

    wl_list_insert(&wl.surface_outputs, &output->surf);
    update_scale();
}

static void surface_handle_leave(void *data, struct wl_surface *wl_surface,
                                 struct wl_output *wl_output)
{
    if (wl_proxy_get_tag((struct wl_proxy *)wl_output) != &proxy_tag)
        return;

    struct output *output = wl_output_get_user_data(wl_output);
    if (!output)
        return;
    if (wl_list_empty(&output->surf))
        return;

    wl_list_remove(&output->surf);
    wl_list_init(&output->surf);
    update_scale();
}

#ifdef WL_SURFACE_PREFERRED_BUFFER_SCALE_SINCE_VERSION
static void surface_handle_preferred_buffer_scale(void *data,
                                                  struct wl_surface *wl_surface,
                                                  int32_t factor)
{
    (void)data;
    (void)wl_surface;
    if (factor < 1)
        return;
    wl.preferred_buffer_scale = factor;
#if USE_WAYLAND_FRACTIONAL_SCALE
    if (wl.fractional_scale_120 > 0u)
        return;
#endif
    if (wl.scale_factor != factor) {
        wl.scale_factor = factor;
        wl_apply_surface_scale();
        reload_cursor();
        mode_changed();
    }
}

static void surface_handle_preferred_buffer_transform(void *data,
                                                      struct wl_surface *wl_surface,
                                                      uint32_t transform)
{
    (void)data;
    (void)wl_surface;
    (void)transform;
}
#endif

static const struct wl_surface_listener surface_listener = {
    .enter = surface_handle_enter,
    .leave = surface_handle_leave,
#ifdef WL_SURFACE_PREFERRED_BUFFER_SCALE_SINCE_VERSION
    .preferred_buffer_scale = surface_handle_preferred_buffer_scale,
    .preferred_buffer_transform = surface_handle_preferred_buffer_transform,
#endif
};


/*
===============================================================================

FRAME

===============================================================================
*/

static void get_default_geometry(int *width, int *height)
{
    vrect_t rc;
    VID_GetGeometry(&rc);
    *width = rc.width;
    *height = rc.height;
}

static void frame_configure(struct libdecor_frame *frame,
                            struct libdecor_configuration *configuration,
                            void *user_data)
{
    int width, height;

    if (!libdecor_configuration_get_content_size(configuration, frame, &width, &height) ||
        width < 4 || height < 4)
        get_default_geometry(&width, &height);

    bool was_configured = wl.configured;
    bool was_fs = (wl.flags & QVF_FULLSCREEN) != 0;
    bool maximized = false;

    wl.width = width;
    wl.height = height;

    enum libdecor_window_state window_state;
    if (libdecor_configuration_get_window_state(configuration, &window_state)) {
        if (window_state & LIBDECOR_WINDOW_STATE_FULLSCREEN)
            wl.flags |= QVF_FULLSCREEN;
        else
            wl.flags &= ~QVF_FULLSCREEN;
        maximized = (window_state & LIBDECOR_WINDOW_STATE_MAXIMIZED) != 0;
    }

    struct libdecor_state *state = libdecor_state_new(width, height);
    libdecor_frame_commit(frame, state, configuration);
    libdecor_state_free(state);

    wl.configured = true;
    wl.maximized = maximized;
    if (!(wl.flags & QVF_FULLSCREEN))
        VID_SyncMaximizedState(maximized);

    if (libdecor_frame_is_floating(wl.frame) && !maximized && !(wl.flags & QVF_FULLSCREEN))
        Cvar_SetByVar(vid_geometry, va("%dx%d", width, height), FROM_CODE);

    bool is_fs = (wl.flags & QVF_FULLSCREEN) != 0;
    if (was_configured && was_fs == is_fs)
        schedule_mode_changed();
    else
        mode_changed();
}

static void frame_close(struct libdecor_frame *frame, void *user_data)
{
    Cbuf_AddText(&cmd_buffer, "quit\n");
}

static void frame_commit(struct libdecor_frame *frame, void *user_data)
{
    wl_surface_commit(wl.surface);
}

static struct libdecor_frame_interface frame_interface = {
    frame_configure,
    frame_close,
    frame_commit,
};

static void libdecor_error(struct libdecor *context, enum libdecor_error error, const char *message)
{
    Com_EPrintf("libdecor: %s\n", message);
}

static struct libdecor_interface libdecor_interface = {
    libdecor_error,
};


/*
===============================================================================

OUTPUTS

===============================================================================
*/

static void output_handle_geometry(void *data, struct wl_output *wl_output, int32_t x, int32_t y,
                                   int32_t physical_width, int32_t physical_height, int32_t subpixel,
                                   const char *make, const char *model, int32_t transform)
{
    struct output *output = data;
    output->x = x;
    output->y = y;
    if (make && make[0] && model && model[0])
        Q_snprintf(output->name, sizeof(output->name), "%s %s", make, model);
    else if (model && model[0])
        Q_strlcpy(output->name, model, sizeof(output->name));
}

static void output_handle_mode(void *data, struct wl_output *wl_output, uint32_t flags,
                               int32_t width, int32_t height, int32_t refresh)
{
    struct output *output = data;
    if (flags & WL_OUTPUT_MODE_CURRENT) {
        output->width = width;
        output->height = height;
        output->refresh_rate = refresh > 0 ? (refresh + 500) / 1000 : 0;
    }
}

static void output_handle_done(void *data, struct wl_output *wl_output)
{
    struct output *output = data;
    if (!wl_list_empty(&output->surf))
        update_scale();
    if (wl.ready && output->done_once)
        VID_NotifyDisplayTopologyChanged();
    output->done_once = true;
}

static void output_handle_scale(void *data, struct wl_output *wl_output, int32_t factor)
{
    struct output *output = data;
    if (factor > 0)
        output->scale = factor;
}

static const struct wl_output_listener output_listener = {
    output_handle_geometry,
    output_handle_mode,
    output_handle_done,
    output_handle_scale,
};


/*
===============================================================================

REGISTRY

===============================================================================
*/

static void registry_global(void *data, struct wl_registry *wl_registry,
                            uint32_t name, const char *interface, uint32_t version)
{
    if (!strcmp(interface, wl_compositor_interface.name)) {
#ifdef WL_SURFACE_PREFERRED_BUFFER_SCALE_SINCE_VERSION
        uint32_t bind_ver = version >= 6 ? 6 : (version >= 3 ? version : 3);
#else
        uint32_t bind_ver = 3;
#endif
        wl.compositor = wl_registry_bind(wl_registry, name, &wl_compositor_interface, bind_ver);
        return;
    }

    if (!strcmp(interface, wl_seat_interface.name)) {
        wl.seat = wl_registry_bind(wl_registry, name, &wl_seat_interface, 1);
        wl_seat_add_listener(wl.seat, &seat_listener, NULL);
        return;
    }

    if (!strcmp(interface, wl_shm_interface.name)) {
        wl.shm = wl_registry_bind(wl_registry, name, &wl_shm_interface, 1);
        return;
    }

    if (!strcmp(interface, wl_output_interface.name)) {
        struct output *output = Z_Mallocz(sizeof(*output));
        output->id = name;
        output->scale = 1;
        output->wl_output = wl_registry_bind(wl_registry, name, &wl_output_interface, 2);
        wl_list_init(&output->surf);
        wl_proxy_set_tag((struct wl_proxy *)output->wl_output, &proxy_tag);
        wl_output_add_listener(output->wl_output, &output_listener, output);
        wl_list_insert(wl.outputs.prev, &output->link);
        if (wl.ready)
            VID_NotifyDisplayTopologyChanged();
        return;
    }

    if (!strcmp(interface, wl_data_device_manager_interface.name)) {
        wl.data_device_manager = wl_registry_bind(wl_registry, name, &wl_data_device_manager_interface, 1);
        return;
    }

    if (!strcmp(interface, zwp_relative_pointer_manager_v1_interface.name)) {
        wl.rel_pointer_manager = wl_registry_bind(wl_registry, name, &zwp_relative_pointer_manager_v1_interface, 1);
        return;
    }

    if (!strcmp(interface, zwp_pointer_constraints_v1_interface.name)) {
        wl.pointer_constraints = wl_registry_bind(wl_registry, name, &zwp_pointer_constraints_v1_interface, 1);
        return;
    }

    if (!strcmp(interface, zwp_primary_selection_device_manager_v1_interface.name)) {
        wl.selection_device_manager = wl_registry_bind(wl_registry, name, &zwp_primary_selection_device_manager_v1_interface, 1);
        return;
    }

#if USE_WAYLAND_CURSOR_SHAPE
    if (!strcmp(interface, wp_cursor_shape_manager_v1_interface.name)) {
        wl.cursor_shape_manager = wl_registry_bind(wl_registry, name, &wp_cursor_shape_manager_v1_interface, 1);
        return;
    }
#endif
#if USE_WAYLAND_FRACTIONAL_SCALE
    if (!strcmp(interface, wp_fractional_scale_manager_v1_interface.name)) {
        wl.fractional_scale_manager = wl_registry_bind(wl_registry, name, &wp_fractional_scale_manager_v1_interface, 1);
        return;
    }
    if (!strcmp(interface, wp_viewporter_interface.name)) {
        wl.viewporter = wl_registry_bind(wl_registry, name, &wp_viewporter_interface, 1);
        return;
    }
#endif
#if USE_WAYLAND_IDLE_INHIBIT
    if (!strcmp(interface, zwp_idle_inhibit_manager_v1_interface.name)) {
        wl.idle_inhibit_manager = wl_registry_bind(wl_registry, name, &zwp_idle_inhibit_manager_v1_interface, 1);
        return;
    }
#endif
#if USE_WAYLAND_TEARING_CONTROL
    if (!strcmp(interface, wp_tearing_control_manager_v1_interface.name)) {
        wl.tearing_control_manager = wl_registry_bind(wl_registry, name, &wp_tearing_control_manager_v1_interface, 1);
        return;
    }
#endif
#if USE_WAYLAND_CONTENT_TYPE
    if (!strcmp(interface, wp_content_type_manager_v1_interface.name)) {
        wl.content_type_manager = wl_registry_bind(wl_registry, name, &wp_content_type_manager_v1_interface, 1);
        return;
    }
#endif
#if USE_WAYLAND_XDG_ACTIVATION
    if (!strcmp(interface, xdg_activation_v1_interface.name)) {
        wl.xdg_activation = wl_registry_bind(wl_registry, name, &xdg_activation_v1_interface, 1);
        return;
    }
#endif
}

static void registry_global_remove(void *data, struct wl_registry *wl_registry, uint32_t name)
{
    struct output *output;

    wl_list_for_each(output, &wl.outputs, link) {
        if (output->id == name) {
            wl_list_remove(&output->link);
            wl_list_remove(&output->surf);
            wl_output_destroy(output->wl_output);
            Z_Free(output);
            if (wl.ready)
                VID_NotifyDisplayTopologyChanged();
            break;
        }
    }
}

static const struct wl_registry_listener wl_registry_listener = {
    registry_global,
    registry_global_remove,
};


/*
===============================================================================

INIT / SHUTDOWN

===============================================================================
*/

#define CHECK(cond, stmt)   if (!(cond)) { stmt; goto fail; }
#define CHECK_ERR(cond, what) CHECK(cond, Com_EPrintf("%s failed: %s\n", what, strerror(errno)))
#define CHECK_UNK(cond, what) CHECK(cond, Com_EPrintf("%s failed\n", what))
#define CHECK_EGL(cond, what) CHECK(cond, egl_error(what))

#define DESTROY(x, f)   if (x) f(x)

static void init_clipboard(void);

static void shutdown(void)
{
    if (wl.outputs.next) {
        struct output *output, *next;
        wl_list_for_each_safe(output, next, &wl.outputs, link) {
            wl_output_destroy(output->wl_output);
            Z_Free(output);
        }
    }

    if (wl.egl_display)
        eglMakeCurrent(wl.egl_display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);

    if (wl.egl_context)
        eglDestroyContext(wl.egl_display, wl.egl_context);

    if (wl.egl_surface)
        eglDestroySurface(wl.egl_display, wl.egl_surface);

    DESTROY(wl.egl_window, wl_egl_window_destroy);
    DESTROY(wl.egl_display, eglTerminate);
    DESTROY(wl.frame, libdecor_frame_unref);
    DESTROY(wl.libdecor, libdecor_unref);
    DESTROY(wl.rel_pointer, zwp_relative_pointer_v1_destroy);
    DESTROY(wl.rel_pointer_manager, zwp_relative_pointer_manager_v1_destroy);
    DESTROY(wl.locked_pointer, zwp_locked_pointer_v1_destroy);
    DESTROY(wl.pointer_constraints, zwp_pointer_constraints_v1_destroy);
#if USE_WAYLAND_FRACTIONAL_SCALE
    DESTROY(wl.fractional_scale, wp_fractional_scale_v1_destroy);
    DESTROY(wl.fractional_scale_manager, wp_fractional_scale_manager_v1_destroy);
    DESTROY(wl.viewport, wp_viewport_destroy);
    DESTROY(wl.viewporter, wp_viewporter_destroy);
#endif
#if USE_WAYLAND_IDLE_INHIBIT
    DESTROY(wl.idle_inhibitor, zwp_idle_inhibitor_v1_destroy);
    DESTROY(wl.idle_inhibit_manager, zwp_idle_inhibit_manager_v1_destroy);
#endif
#if USE_WAYLAND_TEARING_CONTROL
    DESTROY(wl.tearing_control, wp_tearing_control_v1_destroy);
    DESTROY(wl.tearing_control_manager, wp_tearing_control_manager_v1_destroy);
#endif
#if USE_WAYLAND_CONTENT_TYPE
    DESTROY(wl.content_type, wp_content_type_v1_destroy);
    DESTROY(wl.content_type_manager, wp_content_type_manager_v1_destroy);
#endif
#if USE_WAYLAND_XDG_ACTIVATION
    DESTROY(wl.activation_token, xdg_activation_token_v1_destroy);
    DESTROY(wl.xdg_activation, xdg_activation_v1_destroy);
#endif
    DESTROY(wl.surface, wl_surface_destroy);
    DESTROY(wl.cursor_surface, wl_surface_destroy);
    DESTROY(wl.compositor, wl_compositor_destroy);
    DESTROY(wl.cursor_theme, wl_cursor_theme_destroy);
    DESTROY(wl.shm, wl_shm_destroy);
    DESTROY(wl.data_source, wl_data_source_destroy);
    DESTROY(wl.pending_data_offer, wl_data_offer_destroy);
    DESTROY(wl.data_offer, wl_data_offer_destroy);
    DESTROY(wl.data_device, wl_data_device_destroy);
    DESTROY(wl.data_device_manager, wl_data_device_manager_destroy);
    DESTROY(wl.pending_selection_offer, zwp_primary_selection_offer_v1_destroy);
    DESTROY(wl.selection_offer, zwp_primary_selection_offer_v1_destroy);
    DESTROY(wl.selection_device, zwp_primary_selection_device_v1_destroy);
    DESTROY(wl.selection_device_manager, zwp_primary_selection_device_manager_v1_destroy);
#if USE_WAYLAND_CURSOR_SHAPE
    DESTROY(wl.cursor_shape_device, wp_cursor_shape_device_v1_destroy);
    DESTROY(wl.cursor_shape_manager, wp_cursor_shape_manager_v1_destroy);
#endif
    DESTROY(wl.pointer, wl_pointer_destroy);
    DESTROY(wl.keyboard, wl_keyboard_destroy);
    DESTROY(wl.seat, wl_seat_destroy);
    DESTROY(wl.registry, wl_registry_destroy);
    DESTROY(wl.display, wl_display_disconnect);

    Z_Free(wl.clipboard_data);

    memset(&wl, 0, sizeof(wl));
}

static void egl_error(const char *what)
{
    Com_EPrintf("%s failed with error %#x\n", what, eglGetError());
}

static bool choose_config(r_opengl_config_t cfg, EGLConfig *config)
{
    EGLint cfg_attr[] = {
        EGL_SURFACE_TYPE, EGL_WINDOW_BIT,
        EGL_RENDERABLE_TYPE, EGL_OPENGL_BIT,
        EGL_RED_SIZE, 5,
        EGL_GREEN_SIZE, 5,
        EGL_BLUE_SIZE, 5,
        EGL_DEPTH_SIZE, cfg.depthbits,
        EGL_STENCIL_SIZE, cfg.stencilbits,
        EGL_SAMPLE_BUFFERS, (bool)cfg.multisamples,
        EGL_SAMPLES, cfg.multisamples,
        EGL_NONE
    };

    EGLint num_configs;
    if (!eglChooseConfig(wl.egl_display, cfg_attr, config, 1, &num_configs)) {
        egl_error("eglChooseConfig");
        return false;
    }

    if (num_configs == 0) {
        Com_EPrintf("eglChooseConfig returned 0 configs\n");
        return false;
    }

    return true;
}

static bool init(void)
{
    wl_list_init(&wl.outputs);
    wl_list_init(&wl.surface_outputs);

    wl.scale_factor = 1;
    get_default_geometry(&wl.width, &wl.height);

    wl.keyrepeat_delta = 30;
    wl.keyrepeat_delay = 600;

    CHECK_ERR(wl.display = wl_display_connect(NULL), "wl_display_connect");
    CHECK_ERR(wl.registry = wl_display_get_registry(wl.display), "wl_display_get_registry");
    wl_registry_add_listener(wl.registry, &wl_registry_listener, NULL);
    wl_display_roundtrip(wl.display);
    wl_display_roundtrip(wl.display);

    if (!wl.compositor || !wl.seat) {
        Com_EPrintf("Required wayland interfaces missing\n");
        goto fail;
    }

    bool use_vulkan = VID_IsVulkanRenderer();
    EGLConfig config = NULL;
    EGLint egl_major = 0, egl_minor = 0;
    r_opengl_config_t cfg = { 0 };

    if (!use_vulkan) {
        CHECK_UNK(wl.egl_display = eglGetDisplay(wl.display), "eglGetDisplay");

        CHECK_EGL(eglInitialize(wl.egl_display, &egl_major, &egl_minor), "eglInitialize");
        if (egl_major == 1 && egl_minor < 4) {
            Com_EPrintf("At least EGL 1.4 required\n");
            goto fail;
        }

        CHECK_EGL(eglBindAPI(EGL_OPENGL_API), "eglBindAPI");

        cfg = R_GetGLConfig();

        if (!choose_config(cfg, &config)) {
            Com_Printf("Falling back to failsafe config\n");
            r_opengl_config_t failsafe = { .depthbits = 24 };
            if (!choose_config(failsafe, &config))
                goto fail;
        }
    }

    struct output *output;
    wl_list_for_each(output, &wl.outputs, link)
        wl.scale_factor = max(wl.scale_factor, output->scale);

    CHECK_ERR(wl.surface = wl_compositor_create_surface(wl.compositor), "wl_compositor_create_surface");
    wl_surface_add_listener(wl.surface, &surface_listener, NULL);
#if USE_WAYLAND_FRACTIONAL_SCALE
    if (wl.fractional_scale_manager && wl.viewporter) {
        wl.viewport = wp_viewporter_get_viewport(wl.viewporter, wl.surface);
        wl.fractional_scale = wp_fractional_scale_manager_v1_get_fractional_scale(
            wl.fractional_scale_manager, wl.surface);
        if (wl.fractional_scale) {
            wp_fractional_scale_v1_add_listener(wl.fractional_scale, &fractional_scale_listener, NULL);
        }
    }
#endif
#if USE_WAYLAND_TEARING_CONTROL
    if (wl.tearing_control_manager) {
        wl.tearing_control = wp_tearing_control_manager_v1_get_tearing_control(
            wl.tearing_control_manager, wl.surface);
    }
#endif
#if USE_WAYLAND_CONTENT_TYPE
    if (wl.content_type_manager) {
        wl.content_type = wp_content_type_manager_v1_get_surface_content_type(
            wl.content_type_manager, wl.surface);
        if (wl.content_type) {
            wp_content_type_v1_set_content_type(wl.content_type, WP_CONTENT_TYPE_V1_TYPE_GAME);
        }
    }
#endif
    wl_apply_surface_scale();

    CHECK_UNK(wl.libdecor = libdecor_new(wl.display, &libdecor_interface), "libdecor_new");
    CHECK_UNK(wl.frame = libdecor_decorate(wl.libdecor, wl.surface, &frame_interface, NULL), "libdecor_decorate");
    libdecor_frame_set_title(wl.frame, PRODUCT);
    libdecor_frame_set_app_id(wl.frame, APPLICATION);
    libdecor_frame_set_min_content_size(wl.frame, 320, 240);

    CHECK_ERR(wl.cursor_surface = wl_compositor_create_surface(wl.compositor), "wl_compositor_create_surface");
    reload_cursor();

    if (!use_vulkan) {
        EGLint ctx_attr[] = {
            EGL_CONTEXT_OPENGL_DEBUG, cfg.debug,
            EGL_NONE
        };
        if (egl_major == 1 && egl_minor < 5)
            ctx_attr[0] = EGL_NONE;

        int init_w = 0, init_h = 0;
        wl_get_buffer_size(&init_w, &init_h);
        CHECK_ERR(wl.egl_window = wl_egl_window_create(wl.surface, init_w, init_h), "wl_egl_window_create");
        CHECK_EGL(wl.egl_surface = eglCreateWindowSurface(wl.egl_display, config, wl.egl_window, NULL), "eglCreateWindowSurface");
        CHECK_EGL(wl.egl_context = eglCreateContext(wl.egl_display, config, EGL_NO_CONTEXT, ctx_attr), "eglCreateContext");
        CHECK_EGL(eglMakeCurrent(wl.egl_display, wl.egl_surface, wl.egl_surface, wl.egl_context), "eglMakeCurrent");
        CHECK_EGL(eglSwapInterval(wl.egl_display, 0), "eglSwapInterval");
    }

    init_clipboard();

    wl.configured = false;
    wl.ready = false;
    libdecor_frame_map(wl.frame);

    /* Wait for the compositor's initial xdg_surface.configure + libdecor_frame_commit
     * ack before Vulkan/OpenGL swapchain creation attaches any buffer to wl.surface. */
    unsigned wait_start = Sys_Milliseconds();
    while (!wl.configured) {
        if (libdecor_dispatch(wl.libdecor, 50) < 0) {
            Com_EPrintf("libdecor_dispatch failed while waiting for initial configure\n");
            goto fail;
        }
        if (Sys_Milliseconds() - wait_start > 2000u) {
            Com_WPrintf("Wayland: timed out waiting for initial xdg_surface.configure\n");
            break;
        }
    }
    wl_display_roundtrip(wl.display);

    CL_Activate(ACT_RESTORED);
    return true;

fail:
    shutdown();
    return false;
}

static void set_screensaver_inhibit(bool inhibit)
{
#if USE_WAYLAND_IDLE_INHIBIT
    if (!wl.display || !wl.surface || !wl.idle_inhibit_manager)
        return;

    if (inhibit) {
        if (!wl.idle_inhibitor) {
            wl.idle_inhibitor = zwp_idle_inhibit_manager_v1_create_inhibitor(
                wl.idle_inhibit_manager, wl.surface);
            wl_display_flush(wl.display);
        }
    } else if (wl.idle_inhibitor) {
        zwp_idle_inhibitor_v1_destroy(wl.idle_inhibitor);
        wl.idle_inhibitor = NULL;
        wl_display_flush(wl.display);
    }
#else
    (void)inhibit;
#endif
}

static void swap_interval(int val)
{
#if USE_WAYLAND_TEARING_CONTROL
    if (wl.tearing_control) {
        wp_tearing_control_v1_set_presentation_hint(
            wl.tearing_control,
            val == 0 ? WP_TEARING_CONTROL_V1_PRESENTATION_HINT_ASYNC
                     : WP_TEARING_CONTROL_V1_PRESENTATION_HINT_VSYNC);
    }
#endif

    if (!wl.egl_display || !wl.egl_context)
        return;

    // EGL does not standardize negative swap intervals across all Wayland drivers;
    // clamp adaptive requests cleanly to interval 1 if negative fails.
    if (eglSwapInterval(wl.egl_display, val))
        return;

    if (val < 0 && eglSwapInterval(wl.egl_display, -val))
        return;

    Com_EPrintf("eglSwapInterval(%d) failed with error %#x\n", val, eglGetError());
}

static int get_displays(vid_display_info_t *out, int max_displays)
{
    if (!out || max_displays <= 0)
        return 0;

    int count = 0;
    struct output *output;
    wl_list_for_each(output, &wl.outputs, link) {
        if (count >= max_displays)
            break;
        vid_display_info_t *d = &out[count];
        memset(d, 0, sizeof(*d));
        d->index       = count;
        d->x           = output->x;
        d->y           = output->y;
        d->width       = output->width > 0 ? output->width : wl.width;
        d->height      = output->height > 0 ? output->height : wl.height;
        d->work_x      = d->x;
        d->work_y      = d->y;
        d->work_width  = d->width;
        d->work_height = d->height;
        d->refresh_rate = output->refresh_rate;
        d->primary     = (count == 0);
        if (output->name[0])
            Q_strlcpy(d->name, output->name, sizeof(d->name));
        else
            Q_snprintf(d->name, sizeof(d->name), "Wayland Output %d", count + 1);
        count++;
    }
    return count;
}

static struct wl_output *get_selected_wl_output(void)
{
    int target = VID_GetDisplayIndex();
    int idx = 0;
    struct output *output;
    wl_list_for_each(output, &wl.outputs, link) {
        if (idx == target)
            return output->wl_output;
        idx++;
    }
    return NULL;
}

static void update_icon(void)
{
    if (!wl.frame)
        return;

    int mode = cl_gameIcon ? cl_gameIcon->integer : FNTECH2_ICON_MODE_BUILTIN;
    const fntech2_game_profile_t *profile = Com_ActiveGameProfile();
    char title[128], app_id[96];

    Com_GameIcon_FormatWindowTitle(profile, mode, false, title, sizeof(title));
    Com_GameIcon_FormatAppId(profile, mode, app_id, sizeof(app_id));
    libdecor_frame_set_title(wl.frame, title);
    libdecor_frame_set_app_id(wl.frame, app_id);
}

static bool is_headless(void)
{
    // Wayland is never driver-inherently headless (unlike SDL dummy/offscreen);
    // com_headless/com_runtime_headless are checked in Com_HeadlessMode()
    // before consulting vid->is_headless(), so calling Com_IsWindowless()
    // here would infinitely recurse.
    return false;
}

static void minimize(void)
{
    if (!wl.frame || Com_IsHeadless())
        return;

    libdecor_frame_set_minimized(wl.frame);
}

static void set_mode(void)
{
    wl.ready = true;

    if (VID_GetDisplayMode() != VID_MODE_WINDOWED && !Com_IsHeadless()) {
        libdecor_frame_set_fullscreen(wl.frame, get_selected_wl_output());
    } else {
        libdecor_frame_unset_fullscreen(wl.frame);
        libdecor_frame_set_visibility(wl.frame, !(r_noborder && r_noborder->integer != 0));
    }

    if (wl.width > 0 && wl.height > 0)
        mode_changed();
}

static char *get_mode_list(void)
{
    return Z_CopyString("desktop");
}

static int get_dpi_scale(void)
{
    return VID_RoundDpiScale(wl_get_scale_float());
}

static float get_dpi_scale_float(void)
{
    return wl_get_scale_float();
}

static void pump_events(void)
{
    libdecor_dispatch(wl.libdecor, 0);

    if (wl.lastkeydown && wl.keyrepeat_delta
        && com_eventTime - wl.keydown_time   > wl.keyrepeat_delay
        && com_eventTime - wl.keyrepeat_time > wl.keyrepeat_delta)
    {
        Key_Event2(wl.lastkeydown, true, com_eventTime);
        wl.keyrepeat_time = com_eventTime;
    }
}

static void *get_proc_addr(const char *sym)
{
    if (!wl.egl_context)
        return NULL;
    return eglGetProcAddress(sym);
}

static void swap_buffers(void)
{
    if (!wl.egl_display || !wl.egl_surface)
        return;
    eglSwapBuffers(wl.egl_display, wl.egl_surface);
}

static bool get_native_window(vid_native_window_t *out)
{
    if (!out || !wl.display || !wl.surface)
        return false;

    out->platform = VID_NATIVE_WAYLAND;
    out->handle.wayland.display = wl.display;
    out->handle.wayland.surface = wl.surface;
    return true;
}


/*
===============================================================================

RELATIVE MOUSE

===============================================================================
*/

// input-event-codes.h defines this
#undef KEY_MENU

static void handle_relative_motion(void *data, struct zwp_relative_pointer_v1 *zwp_relative_pointer_v1,
                                   uint32_t utime_hi, uint32_t utime_lo, wl_fixed_t dx, wl_fixed_t dy,
                                   wl_fixed_t dx_unaccel, wl_fixed_t dy_unaccel)
{
    if (IN_GetPointerMode().report_absolute) {
        int host_w = 0, host_h = 0;
        wl_get_buffer_size(&host_w, &host_h);
        wl.abs_mouse_x = Q_clip(wl.abs_mouse_x + dx, 0, wl_fixed_from_int(host_w) - 1);
        wl.abs_mouse_y = Q_clip(wl.abs_mouse_y + dy, 0, wl_fixed_from_int(host_h) - 1);
        in_pointer_pos_t pos = IN_ProjectPointerToDrawable(
            wl_fixed_to_int(wl.abs_mouse_x), wl_fixed_to_int(wl.abs_mouse_y),
            host_w, host_h,
            r_config.width, r_config.height);
        UI_MouseEvent(pos.x, pos.y);
        return;
    }

    if (wl.pointer_mode.relative_motion) {
        wl.rel_mouse_x += dx_unaccel;
        wl.rel_mouse_y += dy_unaccel;
    }
}

static const struct zwp_relative_pointer_v1_listener rel_pointer_listener = {
    handle_relative_motion,
};

static bool init_mouse(void)
{
    if (Com_IsHeadless())
        return false;

    return true;
}

static void shutdown_mouse(void)
{
    if (wl.rel_pointer) {
        zwp_relative_pointer_v1_destroy(wl.rel_pointer);
        wl.rel_pointer = NULL;
    }
    if (wl.locked_pointer) {
        zwp_locked_pointer_v1_destroy(wl.locked_pointer);
        wl.locked_pointer = NULL;
    }
    wl.mouse_grabbed = false;
    memset(&wl.pointer_mode, 0, sizeof(wl.pointer_mode));
    wl.pointer_mode.show_system_cursor = true;
    set_cursor();
    if (wl.display)
        wl_display_flush(wl.display);
}

static void apply_pointer_mode(const in_pointer_mode_t *mode)
{
    if (!mode)
        return;

    if (Com_IsHeadless()) {
        if (wl.rel_pointer) {
            zwp_relative_pointer_v1_destroy(wl.rel_pointer);
            wl.rel_pointer = NULL;
        }
        if (wl.locked_pointer) {
            zwp_locked_pointer_v1_destroy(wl.locked_pointer);
            wl.locked_pointer = NULL;
        }
        wl.mouse_grabbed = false;
        memset(&wl.pointer_mode, 0, sizeof(wl.pointer_mode));
        wl.pointer_mode.show_system_cursor = true;
        set_cursor();
        return;
    }

    // Only lock pointer during active relative mouselook; never confine menus/console.
    bool want_lock = mode->relative_motion;
    wl.rel_mouse_x = 0;
    wl.rel_mouse_y = 0;
    wl.pointer_mode = *mode;
    wl.pointer_mode.confine_to_window = want_lock;

    if (want_lock != wl.mouse_grabbed) {
        if (want_lock) {
            if (wl.pointer && wl.rel_pointer_manager && wl.pointer_constraints) {
                wl.locked_pointer = zwp_pointer_constraints_v1_lock_pointer(
                    wl.pointer_constraints, wl.surface, wl.pointer, NULL,
                    ZWP_POINTER_CONSTRAINTS_V1_LIFETIME_PERSISTENT);
                wl.rel_pointer = zwp_relative_pointer_manager_v1_get_relative_pointer(wl.rel_pointer_manager, wl.pointer);
                if (wl.rel_pointer)
                    zwp_relative_pointer_v1_add_listener(wl.rel_pointer, &rel_pointer_listener, NULL);
                wl.mouse_grabbed = true;
            }
        } else {
            if (wl.rel_pointer) {
                zwp_relative_pointer_v1_destroy(wl.rel_pointer);
                wl.rel_pointer = NULL;
            }
            if (wl.locked_pointer) {
                zwp_locked_pointer_v1_destroy(wl.locked_pointer);
                wl.locked_pointer = NULL;
            }
            wl.mouse_grabbed = false;
        }
    }

    set_cursor();
    if (wl.display)
        wl_display_flush(wl.display);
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

static const char *get_mouse_mode(void)
{
    if (wl.pointer_mode.relative_motion && wl.mouse_grabbed)
        return "wayland-relative";
    if (wl.pointer_mode.report_absolute)
        return "wayland-absolute";
    return "wayland-idle";
}

static void warp_mouse(int x, int y)
{
    wl.abs_mouse_x = wl_fixed_from_int(x);
    wl.abs_mouse_y = wl_fixed_from_int(y);
}

static bool get_mouse_motion(int *dx, int *dy)
{
    if (!wl.mouse_grabbed || !wl.pointer_mode.relative_motion) {
        wl.rel_mouse_x = 0;
        wl.rel_mouse_y = 0;
        return false;
    }
    *dx = wl_fixed_to_int(wl.rel_mouse_x);
    *dy = wl_fixed_to_int(wl.rel_mouse_y);
    wl.rel_mouse_x -= wl_fixed_from_int(*dx);
    wl.rel_mouse_y -= wl_fixed_from_int(*dy);
    return true;
}


/*
===============================================================================

CLIPBOARD

===============================================================================
*/

/* Ordered from lowest to highest preference (UTF-8 preferred over legacy). */
static const char *const text_types[] = {
    "TEXT",
    "STRING",
    "text/plain",
    "UTF8_STRING",
    "text/plain;charset=utf-8",
};

static int mime_type_priority(const char *mime_type)
{
    if (!mime_type)
        return -1;
    for (int i = 0; i < (int)q_countof(text_types); i++)
        if (!strcmp(mime_type, text_types[i]))
            return i;
    return -1;
}

static const char *pick_better_mime_type(const char *current, const char *candidate)
{
    int cand_prio = mime_type_priority(candidate);
    if (cand_prio < 0)
        return current;
    int cur_prio = mime_type_priority(current);
    return (cand_prio > cur_prio) ? text_types[cand_prio] : current;
}

static void data_offer_handle_offer(void *data, struct wl_data_offer *offer, const char *mime_type)
{
    (void)data;
    if (offer == wl.pending_data_offer)
        wl.pending_data_offer_type = pick_better_mime_type(wl.pending_data_offer_type, mime_type);
    else if (offer == wl.data_offer)
        wl.data_offer_type = pick_better_mime_type(wl.data_offer_type, mime_type);
}

static const struct wl_data_offer_listener data_offer_listener = {
    .offer = data_offer_handle_offer,
};

static void data_device_handle_data_offer(void *data, struct wl_data_device *data_device,
                                          struct wl_data_offer *offer)
{
    (void)data;
    (void)data_device;
    if (wl.pending_data_offer && wl.pending_data_offer != wl.data_offer)
        wl_data_offer_destroy(wl.pending_data_offer);
    wl.pending_data_offer = offer;
    wl.pending_data_offer_type = NULL;
    wl_data_offer_add_listener(offer, &data_offer_listener, NULL);
}

static void data_device_handle_selection(void *data, struct wl_data_device *data_device,
                                         struct wl_data_offer *offer)
{
    (void)data;
    (void)data_device;
    if (wl.data_offer && wl.data_offer != offer)
        wl_data_offer_destroy(wl.data_offer);
    if (offer && offer == wl.pending_data_offer) {
        wl.data_offer = offer;
        wl.data_offer_type = wl.pending_data_offer_type;
        wl.pending_data_offer = NULL;
        wl.pending_data_offer_type = NULL;
    } else {
        wl.data_offer = offer;
        if (!offer)
            wl.data_offer_type = NULL;
    }
}

static const struct wl_data_device_listener data_device_listener = {
    .data_offer = data_device_handle_data_offer,
    .selection = data_device_handle_selection,
};

static void selection_offer_handle_offer(void *data, struct zwp_primary_selection_offer_v1 *offer,
                                         const char *mime_type)
{
    (void)data;
    if (offer == wl.pending_selection_offer)
        wl.pending_selection_offer_type = pick_better_mime_type(wl.pending_selection_offer_type, mime_type);
    else if (offer == wl.selection_offer)
        wl.selection_offer_type = pick_better_mime_type(wl.selection_offer_type, mime_type);
}

static const struct zwp_primary_selection_offer_v1_listener selection_offer_listener = {
    .offer = selection_offer_handle_offer,
};

static void selection_device_handle_data_offer(void *data,
                                               struct zwp_primary_selection_device_v1 *device,
                                               struct zwp_primary_selection_offer_v1 *offer)
{
    (void)data;
    (void)device;
    if (wl.pending_selection_offer && wl.pending_selection_offer != wl.selection_offer)
        zwp_primary_selection_offer_v1_destroy(wl.pending_selection_offer);
    wl.pending_selection_offer = offer;
    wl.pending_selection_offer_type = NULL;
    zwp_primary_selection_offer_v1_add_listener(offer, &selection_offer_listener, NULL);
}

static void selection_device_handle_selection(void *data,
                                              struct zwp_primary_selection_device_v1 *device,
                                              struct zwp_primary_selection_offer_v1 *offer)
{
    (void)data;
    (void)device;
    if (wl.selection_offer && wl.selection_offer != offer)
        zwp_primary_selection_offer_v1_destroy(wl.selection_offer);
    if (offer && offer == wl.pending_selection_offer) {
        wl.selection_offer = offer;
        wl.selection_offer_type = wl.pending_selection_offer_type;
        wl.pending_selection_offer = NULL;
        wl.pending_selection_offer_type = NULL;
    } else {
        wl.selection_offer = offer;
        if (!offer)
            wl.selection_offer_type = NULL;
    }
}

static const struct zwp_primary_selection_device_v1_listener selection_device_listener = {
    .data_offer = selection_device_handle_data_offer,
    .selection = selection_device_handle_selection,
};

static void init_clipboard(void)
{
    if (wl.data_device_manager) {
        wl.data_device = wl_data_device_manager_get_data_device(wl.data_device_manager, wl.seat);
        if (wl.data_device)
            wl_data_device_add_listener(wl.data_device, &data_device_listener, NULL);
    }

    if (wl.selection_device_manager) {
        wl.selection_device = zwp_primary_selection_device_manager_v1_get_device(wl.selection_device_manager, wl.seat);
        if (wl.selection_device)
            zwp_primary_selection_device_v1_add_listener(wl.selection_device, &selection_device_listener, NULL);
    }
}

static char *get_selection(int fd)
{
    wl_display_roundtrip(wl.display);

    if (!Sys_SetNonBlock(fd, true)) {
        close(fd);
        return NULL;
    }

    struct pollfd pfd = {
        .fd = fd,
        .events = POLLIN,
    };

    if (poll(&pfd, 1, 50) < 1 || !(pfd.revents & POLLIN)) {
        close(fd);
        return NULL;
    }

    char buf[MAX_STRING_CHARS];
    int r = read(fd, buf, sizeof(buf) - 1);
    close(fd);

    if (r < 1)
        return NULL;

    buf[r] = 0;
    return UTF8_TranslitString(buf);
}

static char *get_selection_data(void)
{
    if (!wl.selection_offer || !wl.selection_offer_type)
        return NULL;

    int fds[2];
    if (pipe2(fds, O_CLOEXEC) < 0)
        return NULL;

    zwp_primary_selection_offer_v1_receive(wl.selection_offer, wl.selection_offer_type, fds[1]);
    close(fds[1]);

    return get_selection(fds[0]);
}

static char *get_clipboard_data(void)
{
    if (!wl.data_offer || !wl.data_offer_type)
        return NULL;

    int fds[2];
    if (pipe2(fds, O_CLOEXEC) < 0)
        return NULL;

    wl_data_offer_receive(wl.data_offer, wl.data_offer_type, fds[1]);
    close(fds[1]);

    return get_selection(fds[0]);
}

static void handle_data_source_send(void *data, struct wl_data_source *source, const char *mime_type, int fd)
{
    if (wl.clipboard_data && mime_type_priority(mime_type) >= 0 && Sys_SetNonBlock(fd, true))
        if (write(fd, wl.clipboard_data, strlen(wl.clipboard_data)) < 0)
            (void)"why should I care?";
    close(fd);
}

static void handle_data_source_cancelled(void *data, struct wl_data_source *source)
{
    if (wl.data_source) {
        wl_data_source_destroy(wl.data_source);
        wl.data_source = NULL;
    }

    Z_Freep(&wl.clipboard_data);
}

static const struct wl_data_source_listener data_source_listener = {
    .send = handle_data_source_send,
    .cancelled = handle_data_source_cancelled,
};

static void set_clipboard_data(const char *data)
{
    if (!data || !*data)
        return;
    if (!wl.data_device_manager || !wl.data_device)
        return;

    Z_Free(wl.clipboard_data);
    wl.clipboard_data = Z_CopyString(data);

    if (!wl.data_source) {
        wl.data_source = wl_data_device_manager_create_data_source(wl.data_device_manager);
        wl_data_source_add_listener(wl.data_source, &data_source_listener, NULL);
        for (int i = 0; i < q_countof(text_types); i++)
            wl_data_source_offer(wl.data_source, text_types[i]);
    }

    wl_data_device_set_selection(wl.data_device, wl.data_source, wl.keyboard_enter_serial);
}


/*
===============================================================================

ENTRY POINT

===============================================================================
*/

#if USE_WAYLAND_XDG_ACTIVATION
static void activation_token_done(void *data,
                                  struct xdg_activation_token_v1 *token,
                                  const char *token_str)
{
    (void)data;
    if (wl.xdg_activation && wl.surface && token_str && token_str[0]) {
        xdg_activation_v1_activate(wl.xdg_activation, token_str, wl.surface);
        wl_display_flush(wl.display);
    }
    if (wl.activation_token == token)
        wl.activation_token = NULL;
    xdg_activation_token_v1_destroy(token);
}

static const struct xdg_activation_token_v1_listener activation_token_listener = {
    .done = activation_token_done,
};
#endif

static void flash_window(bool urgent)
{
    (void)urgent;
#if USE_WAYLAND_XDG_ACTIVATION
    if (!wl.display || !wl.surface || !wl.xdg_activation)
        return;
    if (wl.activation_token) {
        xdg_activation_token_v1_destroy(wl.activation_token);
        wl.activation_token = NULL;
    }
    wl.activation_token = xdg_activation_v1_get_activation_token(wl.xdg_activation);
    if (!wl.activation_token)
        return;
    xdg_activation_token_v1_add_listener(wl.activation_token, &activation_token_listener, NULL);
    xdg_activation_token_v1_set_app_id(wl.activation_token, APPLICATION);
    xdg_activation_token_v1_set_surface(wl.activation_token, wl.surface);
    xdg_activation_token_v1_commit(wl.activation_token);
    wl_display_flush(wl.display);
#endif
}

static void set_maximized(bool maximized)
{
    if (!wl.frame || (wl.flags & QVF_FULLSCREEN))
        return;
    if (maximized)
        libdecor_frame_set_maximized(wl.frame);
    else
        libdecor_frame_unset_maximized(wl.frame);
    wl.maximized = maximized;
    VID_SyncMaximizedState(maximized);
}

static bool is_maximized(void)
{
    return wl.maximized && !(wl.flags & QVF_FULLSCREEN);
}

static bool probe(void)
{
    struct wl_display *dpy = wl_display_connect(NULL);

    if (dpy) {
        wl_display_disconnect(dpy);
        return true;
    }

    return false;
}

const vid_driver_t vid_wayland = {
    .name = "wayland",

    .probe = probe,
    .init = init,
    .shutdown = shutdown,
    .fatal_shutdown = shutdown,
    .pump_events = pump_events,

    .set_mode = set_mode,
    .minimize = minimize,
    .get_mode_list = get_mode_list,
    .get_displays = get_displays,
    .get_dpi_scale = get_dpi_scale,
    .get_dpi_scale_float = get_dpi_scale_float,
    .update_icon = update_icon,
    .set_screensaver_inhibit = set_screensaver_inhibit,
    .flash_window = flash_window,
    .set_maximized = set_maximized,
    .is_maximized = is_maximized,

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
    .get_mouse_mode = get_mouse_mode,
    .warp_mouse = warp_mouse,
    .get_mouse_motion = get_mouse_motion,
    .get_native_window = get_native_window,
    .is_headless = is_headless,
};
