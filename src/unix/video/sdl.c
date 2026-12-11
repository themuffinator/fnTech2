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
#include "common/zone.h"
#include "client/client.h"
#include "client/input.h"
#include "client/keys.h"
#include "client/ui.h"
#include "client/video.h"
#include "refresh/refresh.h"
#include "system/system.h"
#include "../res/q2pro.xbm"
#include <SDL3/SDL.h>

static struct {
    SDL_Window      *window;
    SDL_GLContext   context;
    vidFlags_t      flags;

    int             width;
    int             height;
    int             win_width;
    int             win_height;

    float           mouse_x;
    float           mouse_y;

    bool            wayland;
    SDL_WindowFlags focus_hack;
} sdl;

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

static SDL_DisplayID get_window_display(void)
{
    SDL_DisplayID display = sdl.window ? SDL_GetDisplayForWindow(sdl.window) : 0;
    return display ? display : SDL_GetPrimaryDisplay();
}

static void mode_changed(void)
{
    SDL_GetWindowSize(sdl.window, &sdl.win_width, &sdl.win_height);
    SDL_GetWindowSizeInPixels(sdl.window, &sdl.width, &sdl.height);

    SDL_WindowFlags flags = SDL_GetWindowFlags(sdl.window);
    if (flags & SDL_WINDOW_FULLSCREEN)
        sdl.flags |= QVF_FULLSCREEN;
    else
        sdl.flags &= ~QVF_FULLSCREEN;

    R_ModeChanged(sdl.width, sdl.height, sdl.flags);
    SCR_ModeChanged();
}

static void set_mode(void)
{
    vrect_t rc;
    int freq;

    if (vid_fullscreen->integer) {
        if (VID_GetFullscreen(&rc, &freq, NULL)) {
            SDL_DisplayMode mode;
            if (SDL_GetClosestFullscreenDisplayMode(get_window_display(),
                                                    rc.width, rc.height,
                                                    (float)freq, true, &mode)) {
                if (!SDL_SetWindowFullscreenMode(sdl.window, &mode))
                    Com_EPrintf("Couldn't set fullscreen mode: %s\n", SDL_GetError());
            } else {
                Com_WPrintf("Couldn't find fullscreen mode for %dx%d@%d (%s), using desktop mode.\n",
                            rc.width, rc.height, freq, SDL_GetError());
                SDL_SetWindowFullscreenMode(sdl.window, NULL);
            }
        } else {
            SDL_SetWindowFullscreenMode(sdl.window, NULL);
        }

        if (!SDL_SetWindowFullscreen(sdl.window, true))
            Com_EPrintf("Couldn't enter fullscreen mode: %s\n", SDL_GetError());
    } else {
        if (!SDL_SetWindowFullscreen(sdl.window, false))
            Com_EPrintf("Couldn't leave fullscreen mode: %s\n", SDL_GetError());

        if (VID_GetGeometry(&rc)) {
            SDL_SetWindowSize(sdl.window, rc.width, rc.height);
            SDL_SetWindowPosition(sdl.window, rc.x, rc.y);
        }
    }

    SDL_SyncWindow(sdl.window);
    mode_changed();
}

static void fatal_shutdown(void)
{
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

    SDL_DisplayMode **modes = SDL_GetFullscreenDisplayModes(get_window_display(), &num_modes);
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

static int get_dpi_scale(void)
{
    if (sdl.window) {
        float scale = SDL_GetWindowDisplayScale(sdl.window);
        if (scale > 0.0f)
            return Q_clip((int)(scale + 0.5f), 1, 10);
    }

    if (sdl.win_width && sdl.win_height) {
        int scale_x = (sdl.width + sdl.win_width / 2) / sdl.win_width;
        int scale_y = (sdl.height + sdl.win_height / 2) / sdl.win_height;
        if (scale_x == scale_y)
            return Q_clip(scale_x, 1, 10);
    }

    return 1;
}

static void shutdown(void)
{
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
        if (!create_window_and_context(&rc, false)) {
            shutdown();
            return false;
        }
    }

    SDL_SetWindowMinimumSize(sdl.window, 320, 240);

    SDL_Surface *icon = SDL_CreateSurfaceFrom(q2icon_width, q2icon_height,
                                              SDL_PIXELFORMAT_INDEX1LSB,
                                              q2icon_bits, q2icon_width / 8);
    if (icon) {
        SDL_Palette *palette = SDL_CreateSurfacePalette(icon);
        if (palette) {
            const SDL_Color colors[2] = {
                { 255, 255, 255, SDL_ALPHA_OPAQUE },
                {   0, 128, 128, SDL_ALPHA_OPAQUE }
            };
            SDL_SetPaletteColors(palette, colors, 0, 2);
            SDL_SetSurfaceColorKey(icon, true, 0);
            SDL_SetWindowIcon(sdl.window, icon);
        }
        SDL_DestroySurface(icon);
    }

    cvar_t *vid_hwgamma = Cvar_Get("vid_hwgamma", "0", CVAR_REFRESH);
    if (vid_hwgamma->integer) {
        // SDL3 dropped gamma ramp support: https://github.com/libsdl-org/SDL/pull/6617
        Com_Printf("...hardware gamma not supported\n");
        Cvar_Reset(vid_hwgamma);
    }

    const char *driver = SDL_GetCurrentVideoDriver();
    int ver = SDL_GetVersion();
    Com_Printf("Using SDL %d.%d.%d video driver: %s\n",
               SDL_VERSIONNUM_MAJOR(ver), SDL_VERSIONNUM_MINOR(ver), SDL_VERSIONNUM_MICRO(ver),
               driver ? driver : "unknown");

    // activate wayland focus tracking fallback
    sdl.wayland = driver && !strcmp(driver, "wayland");

    return true;
}

/*
==========================================================================

EVENTS

==========================================================================
*/

static void window_event(SDL_WindowEvent *event)
{
    if (!sdl.window || event->windowID != SDL_GetWindowID(sdl.window))
        return;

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
    case SDL_EVENT_WINDOW_MINIMIZED:
    case SDL_EVENT_WINDOW_RESTORED:
    case SDL_EVENT_WINDOW_MOUSE_ENTER:
    case SDL_EVENT_WINDOW_MOUSE_LEAVE:
    case SDL_EVENT_WINDOW_FOCUS_GAINED:
    case SDL_EVENT_WINDOW_FOCUS_LOST:
    case SDL_EVENT_WINDOW_SHOWN:
    case SDL_EVENT_WINDOW_HIDDEN:
        if (flags & (SDL_WINDOW_INPUT_FOCUS | SDL_WINDOW_MOUSE_FOCUS)) {
            active = ACT_ACTIVATED;
        } else if (flags & (SDL_WINDOW_MINIMIZED | SDL_WINDOW_HIDDEN)) {
            active = ACT_MINIMIZED;
        } else {
            active = ACT_RESTORED;
        }
        CL_Activate(active);
        break;

    case SDL_EVENT_WINDOW_MOVED:
        if (!(flags & SDL_WINDOW_FULLSCREEN)) {
            SDL_GetWindowSize(sdl.window, &rc.width, &rc.height);
            rc.x = event->data1;
            rc.y = event->data2;
            VID_SetGeometry(&rc);
        }
        break;

    case SDL_EVENT_WINDOW_RESIZED:
        if (!(flags & SDL_WINDOW_FULLSCREEN)) {
            SDL_GetWindowPosition(sdl.window, &rc.x, &rc.y);
            rc.width = event->data1;
            rc.height = event->data2;
            VID_SetGeometry(&rc);
        }
        mode_changed();
        break;

    case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED:
    case SDL_EVENT_WINDOW_DISPLAY_SCALE_CHANGED:
    case SDL_EVENT_WINDOW_ENTER_FULLSCREEN:
    case SDL_EVENT_WINDOW_LEAVE_FULLSCREEN:
        mode_changed();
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

static void mouse_button_event(SDL_MouseButtonEvent *event)
{
    unsigned key;

    switch (event->button) {
    case SDL_BUTTON_LEFT:
        key = K_MOUSE1;
        break;
    case SDL_BUTTON_RIGHT:
        key = K_MOUSE2;
        break;
    case SDL_BUTTON_MIDDLE:
        key = K_MOUSE3;
        break;
    case SDL_BUTTON_X1:
        key = K_MOUSE4;
        break;
    case SDL_BUTTON_X2:
        key = K_MOUSE5;
        break;
    case 6:
        key = K_MOUSE6;
        break;
    case 7:
        key = K_MOUSE7;
        break;
    case 8:
        key = K_MOUSE8;
        break;
    default:
        Com_DPrintf("%s: unknown button %d\n", __func__, event->button);
        return;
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
    unsigned time = event_time_ms(event->timestamp);

    if (event->integer_x > 0)
        emit_wheel_steps(K_MWHEELRIGHT, event->integer_x, time);
    else if (event->integer_x < 0)
        emit_wheel_steps(K_MWHEELLEFT, -event->integer_x, time);

    if (event->integer_y > 0)
        emit_wheel_steps(K_MWHEELUP, event->integer_y, time);
    else if (event->integer_y < 0)
        emit_wheel_steps(K_MWHEELDOWN, -event->integer_y, time);
}

static void pump_events(void)
{
    SDL_Event    event;

    while (SDL_PollEvent(&event)) {
        switch (event.type) {
        case SDL_EVENT_QUIT:
            Com_Quit(NULL, ERR_DISCONNECT);
            break;
        case SDL_EVENT_KEY_DOWN:
        case SDL_EVENT_KEY_UP:
            key_event(&event.key);
            break;
        case SDL_EVENT_MOUSE_MOTION:
            if (sdl.win_width && sdl.win_height)
                UI_MouseEvent((int)(event.motion.x * sdl.width / sdl.win_width),
                              (int)(event.motion.y * sdl.height / sdl.win_height));
            break;
        case SDL_EVENT_MOUSE_BUTTON_DOWN:
        case SDL_EVENT_MOUSE_BUTTON_UP:
            mouse_button_event(&event.button);
            break;
        case SDL_EVENT_MOUSE_WHEEL:
            mouse_wheel_event(&event.wheel);
            break;
        default:
            if (event.type >= SDL_EVENT_WINDOW_FIRST && event.type <= SDL_EVENT_WINDOW_LAST)
                window_event(&event.window);
            break;
        }
    }
}

/*
===============================================================================

MOUSE

===============================================================================
*/

static bool get_mouse_motion(int *dx, int *dy)
{
    if (!sdl.window || !SDL_GetWindowRelativeMouseMode(sdl.window)) {
        return false;
    }

    float mx, my;
    SDL_GetRelativeMouseState(&mx, &my);
    sdl.mouse_x += mx;
    sdl.mouse_y += my;

    *dx = (int)sdl.mouse_x;
    *dy = (int)sdl.mouse_y;
    sdl.mouse_x -= *dx;
    sdl.mouse_y -= *dy;
    return true;
}

static void warp_mouse(int x, int y)
{
    if (!sdl.window)
        return;

    if (sdl.width && sdl.height)
        SDL_WarpMouseInWindow(sdl.window,
                              (float)x * sdl.win_width / sdl.width,
                              (float)y * sdl.win_height / sdl.height);
    else
        SDL_WarpMouseInWindow(sdl.window, (float)x, (float)y);

    sdl.mouse_x = 0.0f;
    sdl.mouse_y = 0.0f;
    SDL_GetRelativeMouseState(NULL, NULL);
}

static void shutdown_mouse(void)
{
    if (sdl.window) {
        SDL_SetWindowKeyboardGrab(sdl.window, false);
        SDL_SetWindowRelativeMouseMode(sdl.window, false);
    }
    sdl.mouse_x = 0.0f;
    sdl.mouse_y = 0.0f;
    SDL_ShowCursor();
}

static bool init_mouse(void)
{
    if (!SDL_WasInit(SDL_INIT_VIDEO)) {
        return false;
    }

    sdl.mouse_x = 0.0f;
    sdl.mouse_y = 0.0f;
    Com_Printf("SDL mouse initialized.\n");
    return true;
}

static void grab_mouse(bool grab)
{
    if (!sdl.window)
        return;

    SDL_SetWindowKeyboardGrab(sdl.window, grab);
    SDL_SetWindowRelativeMouseMode(sdl.window, grab && !(Key_GetDest() & KEY_MENU));
    sdl.mouse_x = 0.0f;
    sdl.mouse_y = 0.0f;
    SDL_GetRelativeMouseState(NULL, NULL);
    if (!(sdl.flags & QVF_FULLSCREEN))
        SDL_ShowCursor();
    else
        SDL_HideCursor();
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
    .get_dpi_scale = get_dpi_scale,
    .set_mode = set_mode,

    .get_proc_addr = get_proc_addr,
    .swap_buffers = swap_buffers,
    .swap_interval = swap_interval,

    .get_selection_data = get_selection_data,
    .get_clipboard_data = get_clipboard_data,
    .set_clipboard_data = set_clipboard_data,

    .init_mouse = init_mouse,
    .shutdown_mouse = shutdown_mouse,
    .grab_mouse = grab_mouse,
    .warp_mouse = warp_mouse,
    .get_mouse_motion = get_mouse_motion,
    .get_native_window = get_native_window,
};
