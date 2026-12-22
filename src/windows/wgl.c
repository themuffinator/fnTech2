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

#include <GL/gl.h>
#include <GL/wglext.h>

static struct {
    HGLRC       context;        // handle to GL rendering context
    HMODULE     handle;         // handle to GL library
    unsigned    extensions;
    PFNWGLSWAPINTERVALEXTPROC           SwapIntervalEXT;
} wgl;

typedef struct {
    ATOM        window_class;
    HWND        wnd;
    HGLRC       context;
    PFNWGLCREATECONTEXTATTRIBSARBPROC   CreateContextAttribsARB;
    PFNWGLCHOOSEPIXELFORMATARBPROC      ChoosePixelFormatARB;
} wgl_bootstrap_t;

static cvar_t   *gl_allow_software;

enum {
    QWGL_ARB_create_context             = BIT(0),
    QWGL_ARB_multisample                = BIT(1),
    QWGL_ARB_pixel_format               = BIT(2),
    QWGL_EXT_create_context_es_profile  = BIT(3),
    QWGL_EXT_swap_control               = BIT(4),
    QWGL_EXT_swap_control_tear          = BIT(5),
};

static unsigned wgl_parse_extension_string(const char *s)
{
    static const char *const extnames[] = {
        "WGL_ARB_create_context",
        "WGL_ARB_multisample",
        "WGL_ARB_pixel_format",
        "WGL_EXT_create_context_es_profile",
        "WGL_EXT_swap_control",
        "WGL_EXT_swap_control_tear",
        NULL
    };

    return Com_ParseExtensionString(s, extnames);
}

static void *wgl_extension(const char *name)
{
    // Some ICDs return small sentinel values for unsupported entry points.
    uintptr_t addr = (uintptr_t)wglGetProcAddress(name);
    return addr > 3 && addr != (uintptr_t)-1 ? (void *)addr : NULL;
}

static void wgl_destroy_context(HGLRC context)
{
    if (!context)
        return;
    if (wglGetCurrentContext() == context)
        wglMakeCurrent(NULL, NULL);
    wglDeleteContext(context);
}

static void wgl_shutdown(void)
{
    wgl_destroy_context(wgl.context);
    Win_Shutdown();

    memset(&wgl, 0, sizeof(wgl));
}

static void print_error(const char *what)
{
    DWORD error = GetLastError();
    Com_EPrintf("%s failed (%lu): %s\n", what, error, Sys_ErrorString(error));
}

static bool wgl_setup_gl(r_opengl_config_t cfg, const wgl_bootstrap_t *bootstrap)
{
    PIXELFORMATDESCRIPTOR pfd;
    int pixelformat;

    // create the main window
    Com_DPrintf("WGL: creating window\n");
    if (!Win_Init())
        return false;

    // choose pixel format
    Com_DPrintf("WGL: selecting pixel format (%d samples)\n", cfg.multisamples);
    if (cfg.multisamples && bootstrap->ChoosePixelFormatARB) {
        int attr[] = {
            WGL_DRAW_TO_WINDOW_ARB, TRUE,
            WGL_SUPPORT_OPENGL_ARB, TRUE,
            WGL_DOUBLE_BUFFER_ARB, TRUE,
            WGL_PIXEL_TYPE_ARB, WGL_TYPE_RGBA_ARB,
            WGL_COLOR_BITS_ARB, cfg.colorbits,
            WGL_DEPTH_BITS_ARB, cfg.depthbits,
            WGL_STENCIL_BITS_ARB, cfg.stencilbits,
            WGL_SAMPLE_BUFFERS_ARB, 1,
            WGL_SAMPLES_ARB, cfg.multisamples,
            0
        };
        UINT num_formats;

        if (!bootstrap->ChoosePixelFormatARB(win.dc, attr, NULL, 1, &pixelformat, &num_formats)) {
            print_error("wglChoosePixelFormatARB");
            goto fail;
        }
        if (num_formats == 0) {
            Com_EPrintf("No suitable OpenGL pixelformat found for %d multisamples\n", cfg.multisamples);
            goto fail;
        }
    } else {
        pfd = (PIXELFORMATDESCRIPTOR) {
            .nSize = sizeof(pfd),
            .nVersion = 1,
            .dwFlags = PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER,
            .iPixelType = PFD_TYPE_RGBA,
            .cColorBits = cfg.colorbits,
            .cDepthBits = cfg.depthbits,
            .cStencilBits = cfg.stencilbits,
            .iLayerType = PFD_MAIN_PLANE,
        };

        if (!(pixelformat = ChoosePixelFormat(win.dc, &pfd))) {
            print_error("ChoosePixelFormat");
            goto fail;
        }
    }

    // set pixel format
    if (!DescribePixelFormat(win.dc, pixelformat, sizeof(pfd), &pfd)) {
        print_error("DescribePixelFormat");
        goto fail;
    }

    Com_DPrintf("WGL: setting pixel format %d\n", pixelformat);
    if (!SetPixelFormat(win.dc, pixelformat, &pfd)) {
        print_error("SetPixelFormat");
        goto fail;
    }

    // check for software emulation
    if (pfd.dwFlags & PFD_GENERIC_FORMAT) {
        if (!gl_allow_software->integer) {
            Com_EPrintf("No hardware OpenGL acceleration detected\n");
            goto fail;
        }
        Com_WPrintf("Using software emulation\n");
    } else if (pfd.dwFlags & PFD_GENERIC_ACCELERATED) {
        Com_DPrintf("MCD acceleration found\n");
    } else {
        Com_DPrintf("ICD acceleration found\n");
    }

    // startup the OpenGL subsystem by creating a context and making it current
    if ((cfg.debug || cfg.profile) && bootstrap->CreateContextAttribsARB) {
        int attr[9];
        int i = 0;

        if (cfg.profile) {
            attr[i++] = WGL_CONTEXT_MAJOR_VERSION_ARB;
            attr[i++] = cfg.major_ver;
            attr[i++] = WGL_CONTEXT_MINOR_VERSION_ARB;
            attr[i++] = cfg.minor_ver;
        }
        if (cfg.profile == QGL_PROFILE_ES) {
            attr[i++] = WGL_CONTEXT_PROFILE_MASK_ARB;
            attr[i++] = WGL_CONTEXT_ES_PROFILE_BIT_EXT;
        } else if (cfg.profile == QGL_PROFILE_CORE) {
            attr[i++] = WGL_CONTEXT_PROFILE_MASK_ARB;
            attr[i++] = WGL_CONTEXT_CORE_PROFILE_BIT_ARB;
        }
        if (cfg.debug) {
            attr[i++] = WGL_CONTEXT_FLAGS_ARB;
            attr[i++] = WGL_CONTEXT_DEBUG_BIT_ARB;
        }
        attr[i] = 0;

        Com_DPrintf("WGL: creating context with attributes\n");
        if (!(wgl.context = bootstrap->CreateContextAttribsARB(win.dc, NULL, attr))) {
            print_error("wglCreateContextAttribsARB");
            goto fail;
        }
    } else {
        Com_DPrintf("WGL: creating legacy context\n");
        if (!(wgl.context = wglCreateContext(win.dc))) {
            print_error("wglCreateContext");
            goto fail;
        }
    }

    Com_DPrintf("WGL: binding context\n");
    if (!wglMakeCurrent(win.dc, wgl.context)) {
        print_error("wglMakeCurrent");
        goto fail;
    }

    return true;

fail:
    wgl_destroy_context(wgl.context);
    wgl.context = NULL;
    Win_Shutdown();
    return false;
}

static const char *wgl_extensions(HDC dc)
{
    PFNWGLGETEXTENSIONSSTRINGARBPROC get_arb = wgl_extension("wglGetExtensionsStringARB");
    const char *extensions = get_arb ? get_arb(dc) : NULL;
    if (extensions && *extensions)
        return extensions;

    PFNWGLGETEXTENSIONSSTRINGEXTPROC get_ext = wgl_extension("wglGetExtensionsStringEXT");
    return get_ext ? get_ext() : NULL;
}

static unsigned wgl_bootstrap(wgl_bootstrap_t *probe)
{
    WNDCLASSEXA wc = {
        .cbSize = sizeof(wc),
        .style = CS_OWNDC,
        .lpfnWndProc = DefWindowProcA,
        .hInstance = hGlobalInstance,
        .lpszClassName = PRODUCT " WGL probe",
    };

    Com_DPrintf("WGL: probing extensions\n");
    probe->window_class = RegisterClassExA(&wc);
    if (!probe->window_class)
        return 0;

    probe->wnd = CreateWindowExA(WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW,
                                  wc.lpszClassName, PRODUCT, WS_POPUP,
                                  0, 0, 1, 1, NULL, NULL, hGlobalInstance, NULL);
    if (!probe->wnd)
        return 0;
    HDC dc = GetDC(probe->wnd);
    if (!dc)
        return 0;

    PIXELFORMATDESCRIPTOR pfd = {
        .nSize = sizeof(pfd),
        .nVersion = 1,
        .dwFlags = PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER,
        .iPixelType = PFD_TYPE_RGBA,
        .cColorBits = 24,
        .cDepthBits = 24,
        .iLayerType = PFD_MAIN_PLANE,
    };

    int pixelformat = ChoosePixelFormat(dc, &pfd);
    if (!pixelformat || !SetPixelFormat(dc, pixelformat, &pfd))
        return 0;

    probe->context = wglCreateContext(dc);
    if (!probe->context || !wglMakeCurrent(dc, probe->context))
        return 0;

    unsigned extensions = wgl_parse_extension_string(wgl_extensions(dc));

    if (extensions & QWGL_ARB_create_context)
        probe->CreateContextAttribsARB = wgl_extension("wglCreateContextAttribsARB");

    if (extensions & QWGL_ARB_pixel_format)
        probe->ChoosePixelFormatARB = wgl_extension("wglChoosePixelFormatARB");

    return extensions;
}

static void wgl_finish_bootstrap(wgl_bootstrap_t *probe)
{
    wgl_destroy_context(probe->context);
    if (probe->wnd)
        DestroyWindow(probe->wnd);
    if (probe->window_class)
        UnregisterClassA(MAKEINTATOM(probe->window_class), hGlobalInstance);
    memset(probe, 0, sizeof(*probe));
}

static bool wgl_init(void)
{
    wgl_bootstrap_t probe = { 0 };
    unsigned extensions = 0;
    r_opengl_config_t cfg;

    if (VID_IsVulkanRenderer())
        return Win_Init();

    gl_allow_software = Cvar_Get("gl_allow_software", "0", 0);

    wgl.handle = GetModuleHandle("opengl32");
    if (!wgl.handle) {
        print_error("GetModuleHandle");
        return false;
    }

    cfg = R_GetGLConfig();

    // Keep the probe current while using its driver-specific entry points.
    if (cfg.multisamples || cfg.debug || cfg.profile)
        extensions = wgl_bootstrap(&probe);

    if (cfg.multisamples) {
        if (extensions & QWGL_ARB_multisample) {
            if (!probe.ChoosePixelFormatARB) {
                Com_WPrintf("Ignoring WGL_ARB_multisample, WGL_ARB_pixel_format not found\n");
                cfg.multisamples = 0;
            }
        } else {
            Com_WPrintf("WGL_ARB_multisample not found for %d multisamples\n", cfg.multisamples);
            cfg.multisamples = 0;
        }
    }

    if ((cfg.debug || cfg.profile) && !probe.CreateContextAttribsARB) {
        Com_WPrintf("WGL_ARB_create_context not found\n");
        cfg.debug = false;
        cfg.profile = QGL_PROFILE_NONE;
    }

    if (cfg.profile == QGL_PROFILE_ES && !(extensions & QWGL_EXT_create_context_es_profile)) {
        Com_WPrintf("WGL_EXT_create_context_es_profile not found\n");
        cfg.profile = QGL_PROFILE_NONE;
    }

    // create window, choose PFD, setup OpenGL context
    bool ready = wgl_setup_gl(cfg, &probe);
    wgl_finish_bootstrap(&probe);

    // A window's pixel format can only be set once. Retry on a fresh window
    // even if the driver failed while creating or binding the first context.
    if (!ready) {
        Com_Printf("Falling back to failsafe config\n");
        r_opengl_config_t failsafe = {
            .colorbits = 24,
            .depthbits = 24,
        };
        ready = wgl_setup_gl(failsafe, &probe);
    }

    if (!ready) {
        // it failed, clean up
        memset(&wgl, 0, sizeof(wgl));
        return false;
    }

    // initialize WGL extensions
    Com_DPrintf("WGL: context current, loading swap control\n");
    const char *real_extensions = wgl_extensions(win.dc);

    // fall back to GL_EXTENSIONS for legacy drivers
    if (!real_extensions || !*real_extensions)
        real_extensions = (const char *)glGetString(GL_EXTENSIONS);

    wgl.extensions = wgl_parse_extension_string(real_extensions);

    if (wgl.extensions & QWGL_EXT_swap_control)
        wgl.SwapIntervalEXT = wgl_extension("wglSwapIntervalEXT");

    if (!wgl.SwapIntervalEXT)
        Com_WPrintf("WGL_EXT_swap_control not found\n");

    return true;
}

static void *wgl_get_proc_addr(const char *sym)
{
    if (!wgl.context)
        return NULL;

    void *entry = wgl_extension(sym);
    if (entry)
        return entry;

    return GetProcAddress(wgl.handle, sym);
}

static void wgl_swap_buffers(void)
{
    if (!wgl.context)
        return;

    SwapBuffers(win.dc);
}

static void wgl_swap_interval(int val)
{
    if (!wgl.context)
        return;

    if (val < 0 && !(wgl.extensions & QWGL_EXT_swap_control_tear)) {
        Com_Printf("Negative swap interval is not supported on this system.\n");
        val = -val;
    }

    if (wgl.SwapIntervalEXT && !wgl.SwapIntervalEXT(val))
        print_error("wglSwapIntervalEXT");
}

static bool wgl_get_native_window(vid_native_window_t *out)
{
    if (!out || !win.wnd)
        return false;

    out->platform = VID_NATIVE_WIN32;
    out->handle.win32.hinstance = hGlobalInstance;
    out->handle.win32.hwnd = win.wnd;
    out->handle.win32.hdc = win.dc;
    return true;
}

static bool wgl_probe(void)
{
    return true;
}

const vid_driver_t vid_win32wgl = {
    .name = "win32wgl",

    .probe = wgl_probe,
    .init = wgl_init,
    .shutdown = wgl_shutdown,
    .fatal_shutdown = Win_FatalShutdown,
    .pump_events = Win_PumpEvents,

    .get_mode_list = Win_GetModeList,
    .get_displays = Win_GetDisplays,
    .get_dpi_scale = Win_GetDpiScale,
    .get_dpi_scale_float = Win_GetDpiScaleFloat,
    .set_mode = Win_SetMode,
    .minimize = Win_Minimize,
    .update_gamma = Win_UpdateGamma,
    .update_icon = Win_UpdateIcon,
    .set_screensaver_inhibit = Win_SetScreenSaverInhibit,
    .flash_window = Win_FlashWindow,
    .center_window = Win_CenterWindow,
    .set_maximized = Win_SetMaximized,
    .is_maximized = Win_IsMaximized,
    .get_window_hdr_state = Win_GetWindowHdrState,

    .get_proc_addr = wgl_get_proc_addr,
    .swap_buffers = wgl_swap_buffers,
    .swap_interval = wgl_swap_interval,

    .get_clipboard_data = Win_GetClipboardData,
    .set_clipboard_data = Win_SetClipboardData,

    .init_mouse = Win_InitMouse,
    .shutdown_mouse = Win_ShutdownMouse,
    .grab_mouse = Win_GrabMouse,
    .apply_pointer_mode = Win_ApplyPointerMode,
    .set_text_input = Win_SetTextInput,
    .get_mouse_mode = Win_GetMouseMode,
    .warp_mouse = Win_WarpMouse,
    .get_mouse_motion = Win_GetMouseMotion,
    .get_native_window = wgl_get_native_window,
    .is_headless = Win_IsHeadless,

    .native_text_input = true,
};
