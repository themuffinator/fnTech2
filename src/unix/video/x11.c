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

#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/Xatom.h>
#include <X11/Xresource.h>
#include <X11/XKBlib.h>
#include <X11/extensions/XInput2.h>

#include <GL/glx.h>

#include <poll.h>
#include <dlfcn.h>

#define XA(x)   XInternAtom(x11.dpy, #x, False)
#define XAs(x)  XGetAtomName(x11.dpy, x)

/* Dynamic XRandR 1.2/1.3/1.5 ABI declarations (loaded via dlopen("libXrandr.so.2")
 * so builds without libXrandr development headers still compile cleanly). */
typedef XID x11_rr_output_t;
typedef XID x11_rr_crtc_t;
typedef XID x11_rr_mode_t;
typedef unsigned short x11_rr_rotation_t;
typedef unsigned short x11_rr_connection_t;
typedef unsigned short x11_rr_subpixel_t;
typedef unsigned long x11_rr_mode_flags_t;

#define X11_RR_SCREEN_CHANGE_NOTIFY_MASK  (1L << 0)
#define X11_RR_OUTPUT_CHANGE_NOTIFY_MASK  (1L << 2)
#define X11_RR_SCREEN_CHANGE_NOTIFY       0
#define X11_RR_NOTIFY                     1
#define X11_RR_ROTATE_90                  2
#define X11_RR_ROTATE_270                 8
#define X11_RR_SET_CONFIG_SUCCESS         0
#define X11_RR_INTERLACE                  0x00000010UL
#define X11_RR_DOUBLESCAN                 0x00000020UL

typedef struct {
    x11_rr_mode_t       id;
    unsigned int        width;
    unsigned int        height;
    unsigned long       dotClock;
    unsigned int        hSyncStart;
    unsigned int        hSyncEnd;
    unsigned int        hTotal;
    unsigned int        hSkew;
    unsigned int        vSyncStart;
    unsigned int        vSyncEnd;
    unsigned int        vTotal;
    char                *name;
    unsigned int        nameLength;
    x11_rr_mode_flags_t modeFlags;
} x11_rr_mode_info_t;

typedef struct {
    Time                timestamp;
    Time                configTimestamp;
    int                 ncrtc;
    x11_rr_crtc_t       *crtcs;
    int                 noutput;
    x11_rr_output_t     *outputs;
    int                 nmode;
    x11_rr_mode_info_t  *modes;
} x11_rr_screen_resources_t;

typedef struct {
    Time                timestamp;
    x11_rr_crtc_t       crtc;
    char                *name;
    int                 nameLen;
    unsigned long       mm_width;
    unsigned long       mm_height;
    x11_rr_connection_t connection;
    x11_rr_subpixel_t   subpixel_order;
    int                 ncrtc;
    x11_rr_crtc_t       *crtcs;
    int                 nclone;
    x11_rr_output_t     *clones;
    int                 nmode;
    int                 npreferred;
    x11_rr_mode_t       *modes;
} x11_rr_output_info_t;

typedef struct {
    Time                timestamp;
    int                 x, y;
    unsigned int        width, height;
    x11_rr_mode_t       mode;
    x11_rr_rotation_t   rotation;
    int                 noutput;
    x11_rr_output_t     *outputs;
    x11_rr_rotation_t   rotations;
    int                 npossible;
    x11_rr_output_t     *possible;
} x11_rr_crtc_info_t;

typedef struct {
    Atom    name;
    Bool    primary;
    Bool    automatic;
    int     noutput;
    int     x, y;
    int     width, height;
    int     mwidth, mheight;
    XID     *outputs;
} x11_rr_monitor_info_t;

typedef Bool (*pfnXRRQueryExtension)(Display *, int *, int *);
typedef void (*pfnXRRSelectInput)(Display *, Window, int);
typedef int  (*pfnXRRUpdateConfiguration)(XEvent *);
typedef x11_rr_monitor_info_t *(*pfnXRRGetMonitors)(Display *, Window, Bool, int *);
typedef void (*pfnXRRFreeMonitors)(x11_rr_monitor_info_t *);
typedef x11_rr_screen_resources_t *(*pfnXRRGetScreenResources)(Display *, Window);
typedef void (*pfnXRRFreeScreenResources)(x11_rr_screen_resources_t *);
typedef x11_rr_output_info_t *(*pfnXRRGetOutputInfo)(Display *, x11_rr_screen_resources_t *, x11_rr_output_t);
typedef void (*pfnXRRFreeOutputInfo)(x11_rr_output_info_t *);
typedef x11_rr_crtc_info_t *(*pfnXRRGetCrtcInfo)(Display *, x11_rr_screen_resources_t *, x11_rr_crtc_t);
typedef void (*pfnXRRFreeCrtcInfo)(x11_rr_crtc_info_t *);
typedef Status (*pfnXRRSetCrtcConfig)(Display *, x11_rr_screen_resources_t *, x11_rr_crtc_t,
                                      Time, int, int, x11_rr_mode_t, x11_rr_rotation_t,
                                      x11_rr_output_t *, int);
typedef void (*pfnXScreenSaverSuspend)(Display *, Bool);

static struct {
    Display     *dpy;
    int         screen;
    Window      win;
    Window      root;
    Cursor      empty_cursor;
    vidFlags_t  flags;
    vrect_t     rc;
    bool        mapped, configured;
    bool        maximized, hidden;
    bool        placement_pending;
    bool        evdev;
    char        *clipboard_data;
    int         dpi_scale;
    float       dpi_scale_f;

    void        *xrandr_lib;
    bool        xrandr_probed;
    void        *xss_lib;
    bool        xss_probed;
    pfnXScreenSaverSuspend XScreenSaverSuspend;
    bool        screensaver_inhibited;
    unsigned    last_screensaver_reset_ms;

    struct {
        bool                        available;
        int                         event_base;
        int                         error_base;
        bool                        internal_mode_change;
        bool                        active_mode_switch;
        bool                        exclusive_suspended;
        x11_rr_crtc_t               saved_crtc;
        x11_rr_mode_t               saved_mode;
        x11_rr_rotation_t           saved_rotation;
        int                         saved_x, saved_y;
        int                         saved_width, saved_height;
        int                         saved_refresh;
        int                         saved_noutputs;
        x11_rr_output_t             saved_outputs[16];
        pfnXRRQueryExtension        QueryExtension;
        pfnXRRSelectInput           SelectInput;
        pfnXRRUpdateConfiguration   UpdateConfiguration;
        pfnXRRGetMonitors           GetMonitors;
        pfnXRRFreeMonitors          FreeMonitors;
        pfnXRRGetScreenResources    GetScreenResourcesCurrent;
        pfnXRRGetScreenResources    GetScreenResources;
        pfnXRRFreeScreenResources   FreeScreenResources;
        pfnXRRGetOutputInfo         GetOutputInfo;
        pfnXRRFreeOutputInfo        FreeOutputInfo;
        pfnXRRGetCrtcInfo           GetCrtcInfo;
        pfnXRRFreeCrtcInfo          FreeCrtcInfo;
        pfnXRRSetCrtcConfig         SetCrtcConfig;
    } rr;

    struct {
        Atom    delete;
        Atom    wm_state;
        Atom    fs;
        Atom    fs_monitors;
        Atom    hidden;
        Atom    max_horz;
        Atom    max_vert;
        Atom    frame_extents;
        Atom    workarea;
        Atom    current_desktop;
        Atom    motif_hints;
        Atom    bypass_compositor;
        Atom    demands_attention;
        Atom    moveresize;
    } atom;

    struct {
        bool                initialized;
        bool                grabbed;
        bool                grab_pending;
        bool                in_window;
        bool                warp_pending;
        int                 warp_x, warp_y;
        int                 xi_opcode;
        double              x, y;
        in_pointer_mode_t   mode;
    } mouse;

    GLXContext                  ctx;
    unsigned                    extensions;
    PFNGLXSWAPINTERVALEXTPROC   SwapIntervalEXT;
} x11;

enum {
    QGLX_ARB_create_context             = BIT(0),
    QGLX_ARB_multisample                = BIT(1),
    QGLX_EXT_create_context_es_profile  = BIT(2),
    QGLX_EXT_swap_control               = BIT(3),
    QGLX_EXT_swap_control_tear          = BIT(4),
};

static unsigned glx_parse_extension_string(const char *s)
{
    static const char *const extnames[] = {
        "GLX_ARB_create_context",
        "GLX_ARB_multisample",
        "GLX_EXT_create_context_es_profile",
        "GLX_EXT_swap_control",
        "GLX_EXT_swap_control_tear",
        NULL
    };

    return Com_ParseExtensionString(s, extnames);
}

static void *get_proc_addr(const char *sym)
{
    if (!x11.ctx)
        return NULL;
    return glXGetProcAddressARB((const GLubyte *)sym);
}

static void swap_buffers(void)
{
    if (!x11.ctx)
        return;
    glXSwapBuffers(x11.dpy, x11.win);
}

static void swap_interval(int val)
{
    if (!x11.ctx)
        return;
    if (val < 0 && !(x11.extensions & QGLX_EXT_swap_control_tear)) {
        Com_Printf("Negative swap interval is not supported on this system.\n");
        val = -val;
    }

    if (x11.SwapIntervalEXT)
        x11.SwapIntervalEXT(x11.dpy, x11.win, val);
}

static bool get_native_window(vid_native_window_t *out)
{
    if (!out || !x11.dpy || !x11.win)
        return false;

    out->platform = VID_NATIVE_X11;
    out->handle.x11.display = x11.dpy;
    out->handle.x11.window = (uintptr_t)x11.win;
    return true;
}

static void x11_rr_restore_mode(void);

static void set_screensaver_inhibit(bool inhibit);

static void shutdown(void)
{
    if (x11.dpy) {
        set_screensaver_inhibit(false);
        x11_rr_restore_mode();

        if (x11.ctx) {
            glXMakeCurrent(x11.dpy, None, NULL);
            glXDestroyContext(x11.dpy, x11.ctx);
        }

        if (x11.mouse.grabbed)
            XUngrabPointer(x11.dpy, CurrentTime);

        if (x11.win)
            XDestroyWindow(x11.dpy, x11.win);

        if (x11.empty_cursor)
            XFreeCursor(x11.dpy, x11.empty_cursor);

        XCloseDisplay(x11.dpy);
    }

    // Close libXrandr only after XCloseDisplay() so Xlib extension close
    // callbacks registered by libXrandr remain mapped during display teardown.
    if (x11.xrandr_lib)
        dlclose(x11.xrandr_lib);
    if (x11.xss_lib)
        dlclose(x11.xss_lib);

    Z_Free(x11.clipboard_data);

    memset(&x11, 0, sizeof(x11));
}

static void *get_prop_list(Window win, Atom atom, Atom req_type, int req_format, int *nitems_p)
{
    Atom type;
    int format;
    unsigned long nitems;
    unsigned long bytes_left;
    unsigned char *data;

    if (nitems_p)
        *nitems_p = 0;

    if (XGetWindowProperty(x11.dpy, win, atom, 0, 1024, False, req_type,
                           &type, &format, &nitems, &bytes_left, &data))
        return NULL;

    if (type != req_type || format != req_format || bytes_left) {
        XFree(data);
        return NULL;
    }

    if (nitems_p)
        *nitems_p = nitems;
    return data;
}

static int io_error_handler(Display *dpy)
{
    Com_Error(ERR_FATAL, "X input/output error");
}

static int error_handler(Display *dpy, XErrorEvent *event)
{
    char buffer[MAX_STRING_CHARS];

    XGetErrorText(dpy, event->error_code, buffer, sizeof(buffer));
    Com_EPrintf("X request (major %u, minor %u) failed: %s\n",
                event->request_code, event->minor_code, buffer);
    return 0;
}

static bool choose_fb_config(r_opengl_config_t cfg, GLXFBConfig *fbc)
{
    int glx_attr[] = {
        GLX_X_RENDERABLE, True,
        GLX_X_VISUAL_TYPE, GLX_TRUE_COLOR,
        GLX_RED_SIZE, 5,
        GLX_GREEN_SIZE, 5,
        GLX_BLUE_SIZE, 5,
        GLX_DOUBLEBUFFER, True,
        GLX_DEPTH_SIZE, cfg.depthbits,
        GLX_STENCIL_SIZE, cfg.stencilbits,
        GLX_SAMPLE_BUFFERS, 1,
        GLX_SAMPLES, cfg.multisamples,
        None
    };

    if (!cfg.multisamples)
        glx_attr[16] = None;

    int num_configs;
    GLXFBConfig *configs = glXChooseFBConfig(x11.dpy, x11.screen, glx_attr, &num_configs);
    if (!configs) {
        Com_EPrintf("Failed to choose FB config\n");
        return false;
    }

    if (num_configs == 0) {
        Com_EPrintf("glXChooseFBConfig returned 0 configs\n");
        XFree(configs);
        return false;
    }

    *fbc = configs[0];
    XFree(configs);
    return true;
}

static bool get_dpi_scale_xft(void)
{
    char *resman = XResourceManagerString(x11.dpy);
    if (!resman)
        return false;

    XrmInitialize();

    XrmDatabase db = XrmGetStringDatabase(resman);
    if (!db)
        return false;

    bool ret = false;
    char *type, *end;
    XrmValue value;
    if (XrmGetResource(db, "Xft.dpi", "String", &type, &value) &&
        value.addr && !strcmp(type, "String") && *value.addr) {
        double dpi = strtod(value.addr, &end);
        if (dpi > 0.0 && end != value.addr && !*end) {
            x11.dpi_scale_f = VID_NormalizeDpiScale((float)(dpi / 96.0));
            x11.dpi_scale = VID_RoundDpiScale(x11.dpi_scale_f);
            Com_DPrintf("Using Xft DPI scale: %.2f (%d)\n", x11.dpi_scale_f, x11.dpi_scale);
            ret = true;
        }
    }
    XrmDestroyDatabase(db);
    return ret;
}

static void get_dpi_scale_physical(void)
{
    int width = DisplayWidth(x11.dpy, x11.screen);
    int height = DisplayHeight(x11.dpy, x11.screen);
    int mm_width = DisplayWidthMM(x11.dpy, x11.screen);
    int mm_height = DisplayHeightMM(x11.dpy, x11.screen);

    if (mm_width > 0 && mm_height > 0) {
        float dpi_x = width * 25.4f / mm_width;
        float dpi_y = height * 25.4f / mm_height;
        int scale_x = Q_rint(dpi_x / 96.0f);
        int scale_y = Q_rint(dpi_y / 96.0f);
        if (scale_x == scale_y && scale_x > 0) {
            x11.dpi_scale_f = VID_NormalizeDpiScale((dpi_x + dpi_y) * 0.5f / 96.0f);
            x11.dpi_scale = VID_RoundDpiScale(x11.dpi_scale_f);
            Com_DPrintf("Using physical DPI scale: %.2f (%d)\n", x11.dpi_scale_f, x11.dpi_scale);
        }
    }
}

static void x11_rr_init(void)
{
    if (x11.xrandr_probed)
        return;
    x11.xrandr_probed = true;

    x11.xrandr_lib = dlopen("libXrandr.so.2", RTLD_LAZY | RTLD_LOCAL);
    if (!x11.xrandr_lib)
        return;

    x11.rr.QueryExtension = (pfnXRRQueryExtension)dlsym(x11.xrandr_lib, "XRRQueryExtension");
    x11.rr.SelectInput = (pfnXRRSelectInput)dlsym(x11.xrandr_lib, "XRRSelectInput");
    x11.rr.UpdateConfiguration = (pfnXRRUpdateConfiguration)dlsym(x11.xrandr_lib, "XRRUpdateConfiguration");
    x11.rr.GetMonitors = (pfnXRRGetMonitors)dlsym(x11.xrandr_lib, "XRRGetMonitors");
    x11.rr.FreeMonitors = (pfnXRRFreeMonitors)dlsym(x11.xrandr_lib, "XRRFreeMonitors");
    x11.rr.GetScreenResourcesCurrent = (pfnXRRGetScreenResources)dlsym(x11.xrandr_lib, "XRRGetScreenResourcesCurrent");
    x11.rr.GetScreenResources = (pfnXRRGetScreenResources)dlsym(x11.xrandr_lib, "XRRGetScreenResources");
    x11.rr.FreeScreenResources = (pfnXRRFreeScreenResources)dlsym(x11.xrandr_lib, "XRRFreeScreenResources");
    x11.rr.GetOutputInfo = (pfnXRRGetOutputInfo)dlsym(x11.xrandr_lib, "XRRGetOutputInfo");
    x11.rr.FreeOutputInfo = (pfnXRRFreeOutputInfo)dlsym(x11.xrandr_lib, "XRRFreeOutputInfo");
    x11.rr.GetCrtcInfo = (pfnXRRGetCrtcInfo)dlsym(x11.xrandr_lib, "XRRGetCrtcInfo");
    x11.rr.FreeCrtcInfo = (pfnXRRFreeCrtcInfo)dlsym(x11.xrandr_lib, "XRRFreeCrtcInfo");
    x11.rr.SetCrtcConfig = (pfnXRRSetCrtcConfig)dlsym(x11.xrandr_lib, "XRRSetCrtcConfig");

    if (x11.dpy && x11.rr.QueryExtension &&
        x11.rr.QueryExtension(x11.dpy, &x11.rr.event_base, &x11.rr.error_base)) {
        x11.rr.available = true;
        if (x11.rr.SelectInput) {
            x11.rr.SelectInput(x11.dpy, x11.root,
                               X11_RR_SCREEN_CHANGE_NOTIFY_MASK | X11_RR_OUTPUT_CHANGE_NOTIFY_MASK);
        }
    }
}

static bool init(void)
{
    if (!(x11.dpy = XOpenDisplay(NULL))) {
        Com_EPrintf("Failed to open X display\n");
        return false;
    }

    XSetIOErrorHandler(io_error_handler);
    XSetErrorHandler(error_handler);

    x11.screen = DefaultScreen(x11.dpy);
    x11.root = RootWindow(x11.dpy, x11.screen);

    bool use_vulkan = VID_IsVulkanRenderer();
    GLXFBConfig fbc = NULL;
    r_opengl_config_t cfg = { 0 };
    XVisualInfo *visinfo = NULL;

    if (!use_vulkan) {
        int glx_major, glx_minor;
        if (!glXQueryVersion(x11.dpy, &glx_major, &glx_minor)) {
            Com_EPrintf("GLX not available\n");
            goto fail;
        }
        if (glx_major == 1 && glx_minor < 3) {
            Com_EPrintf("At least GLX 1.3 required\n");
            goto fail;
        }

        x11.extensions = glx_parse_extension_string(glXQueryExtensionsString(x11.dpy, x11.screen));

        cfg = R_GetGLConfig();

        if (cfg.multisamples && !(x11.extensions & QGLX_ARB_multisample)) {
            Com_WPrintf("GLX_ARB_multisample not found for %d multisamples\n", cfg.multisamples);
            cfg.multisamples = 0;
        }

        if (!choose_fb_config(cfg, &fbc)) {
            Com_Printf("Falling back to failsafe config\n");
            r_opengl_config_t failsafe = { .depthbits = 24 };
            if (!choose_fb_config(failsafe, &fbc))
                goto fail;
        }

        int fbid = -1;
        if (!glXGetFBConfigAttrib(x11.dpy, fbc, GLX_FBCONFIG_ID, &fbid))
            Com_DPrintf("Chosen FB config ID %#x\n", fbid);

        visinfo = glXGetVisualFromFBConfig(x11.dpy, fbc);
        if (!visinfo) {
            Com_EPrintf("Failed to get visual\n");
            goto fail;
        }
        Com_DPrintf("Chosen visual ID %#lx\n", visinfo->visualid);
    }

    Visual *visual = visinfo ? visinfo->visual : DefaultVisual(x11.dpy, x11.screen);
    int depth = visinfo ? visinfo->depth : DefaultDepth(x11.dpy, x11.screen);

    unsigned long mask = CWBackPixel | CWBorderPixel | CWColormap | CWEventMask;
    XSetWindowAttributes attr = {
        .background_pixel = BlackPixel(x11.dpy, x11.screen),
        .border_pixel = 0,
        .colormap = XCreateColormap(x11.dpy, x11.root, visual, AllocNone),
        .event_mask = StructureNotifyMask | ExposureMask | FocusChangeMask |
            KeyPressMask | KeyReleaseMask | ButtonPressMask | ButtonReleaseMask |
            PointerMotionMask | PropertyChangeMask | EnterWindowMask | LeaveWindowMask |
            VisibilityChangeMask,
    };

    VID_GetGeometry(&x11.rc);

    x11.win = XCreateWindow(x11.dpy, x11.root, x11.rc.x, x11.rc.y, x11.rc.width, x11.rc.height,
                            0, depth, InputOutput, visual, mask, &attr);
    if (visinfo)
        XFree(visinfo);
    if (!x11.win) {
        Com_EPrintf("Failed to create window\n");
        goto fail;
    }

    x11.dpi_scale = 1;
    x11.dpi_scale_f = 1.0f;
    if (!get_dpi_scale_xft())
        get_dpi_scale_physical();

    XSizeHints hints = {
        .flags = PMinSize,
        .min_width = 320 * x11.dpi_scale,
        .min_height = 240 * x11.dpi_scale,
    };

    XSetWMNormalHints(x11.dpy, x11.win, &hints);

    XWMHints wm_hints = {
        .flags = InputHint | StateHint,
        .input = True,
        .initial_state = NormalState,
    };

    XSetWMHints(x11.dpy, x11.win, &wm_hints);

    XStoreName(x11.dpy, x11.win, PRODUCT);
    XSetIconName(x11.dpy, x11.win, PRODUCT);

    x11.atom.delete = XA(WM_DELETE_WINDOW);
    XSetWMProtocols(x11.dpy, x11.win, &x11.atom.delete, 1);

    x11.atom.wm_state = XA(_NET_WM_STATE);
    x11.atom.frame_extents = XA(_NET_FRAME_EXTENTS);
    x11.atom.workarea = XA(_NET_WORKAREA);
    x11.atom.current_desktop = XA(_NET_CURRENT_DESKTOP);
    x11.atom.motif_hints = XA(_MOTIF_WM_HINTS);
    x11.atom.bypass_compositor = XA(_NET_WM_BYPASS_COMPOSITOR);
    x11.atom.demands_attention = XA(_NET_WM_STATE_DEMANDS_ATTENTION);
    x11.atom.moveresize = XA(_NET_WM_MOVERESIZE);

    int nitems;
    Atom *list = get_prop_list(x11.root, XA(_NET_SUPPORTED), XA_ATOM, 32, &nitems);
    if (list) {
        Atom fs = XA(_NET_WM_STATE_FULLSCREEN);
        Atom fs_monitors = XA(_NET_WM_FULLSCREEN_MONITORS);
        Atom hidden = XA(_NET_WM_STATE_HIDDEN);
        Atom max_horz = XA(_NET_WM_STATE_MAXIMIZED_HORZ);
        Atom max_vert = XA(_NET_WM_STATE_MAXIMIZED_VERT);
        for (int i = 0; i < nitems; i++) {
            if (list[i] == fs)
                x11.atom.fs = fs;
            else if (list[i] == fs_monitors)
                x11.atom.fs_monitors = fs_monitors;
            else if (list[i] == hidden)
                x11.atom.hidden = hidden;
            else if (list[i] == max_horz)
                x11.atom.max_horz = max_horz;
            else if (list[i] == max_vert)
                x11.atom.max_vert = max_vert;
        }
        XFree(list);
    }

    XSelectInput(x11.dpy, x11.root, PropertyChangeMask);
    x11_rr_init();

    if (!use_vulkan) {
        if (cfg.profile == QGL_PROFILE_ES && !(x11.extensions & QGLX_EXT_create_context_es_profile)) {
            Com_WPrintf("GLX_EXT_create_context_es_profile not found\n");
            cfg.profile = QGL_PROFILE_NONE;
        }

        if (cfg.debug || cfg.profile) {
            PFNGLXCREATECONTEXTATTRIBSARBPROC glXCreateContextAttribsARB = NULL;

            if (x11.extensions & QGLX_ARB_create_context)
                glXCreateContextAttribsARB = (PFNGLXCREATECONTEXTATTRIBSARBPROC)glXGetProcAddressARB((const GLubyte *)"glXCreateContextAttribsARB");

            if (glXCreateContextAttribsARB) {
                int ctx_attr[9];
                int i = 0;

                if (cfg.profile) {
                    ctx_attr[i++] = GLX_CONTEXT_MAJOR_VERSION_ARB;
                    ctx_attr[i++] = cfg.major_ver;
                    ctx_attr[i++] = GLX_CONTEXT_MINOR_VERSION_ARB;
                    ctx_attr[i++] = cfg.minor_ver;
                }
                if (cfg.profile == QGL_PROFILE_ES) {
                    ctx_attr[i++] = GLX_CONTEXT_PROFILE_MASK_ARB;
                    ctx_attr[i++] = GLX_CONTEXT_ES_PROFILE_BIT_EXT;
                }
                if (cfg.debug) {
                    ctx_attr[i++] = GLX_CONTEXT_FLAGS_ARB;
                    ctx_attr[i++] = GLX_CONTEXT_DEBUG_BIT_ARB;
                }
                ctx_attr[i] = None;

                if (!(x11.ctx = glXCreateContextAttribsARB(x11.dpy, fbc, NULL, True, ctx_attr)))
                    Com_EPrintf("Failed to create GL context with attributes\n");
            } else {
                Com_WPrintf("GLX_ARB_create_context not found\n");
            }
        }
        if (!x11.ctx && !(x11.ctx = glXCreateNewContext(x11.dpy, fbc, GLX_RGBA_TYPE, NULL, True))) {
            Com_EPrintf("Failed to create GL context\n");
            goto fail;
        }

        if (!glXIsDirect(x11.dpy, x11.ctx))
            Com_WPrintf("Indirect GL context obtained\n");

        if (!glXMakeCurrent(x11.dpy, x11.win, x11.ctx)) {
            Com_EPrintf("Failed to make GL context current\n");
            goto fail;
        }

        if (x11.extensions & QGLX_EXT_swap_control)
            x11.SwapIntervalEXT = get_proc_addr("glXSwapIntervalEXT");

        if (!x11.SwapIntervalEXT)
            Com_WPrintf("GLX_EXT_swap_control not found\n");
    }

    char data = 0;
    Pixmap pixmap = XCreateBitmapFromData(x11.dpy, x11.win, &data, 1, 1);
    if (pixmap) {
        XColor color = { 0 };
        x11.empty_cursor = XCreatePixmapCursor(x11.dpy, pixmap, pixmap, &color, &color, 0, 0);
        XFreePixmap(x11.dpy, pixmap);
    }

    char *rules = get_prop_list(x11.root, XA(_XKB_RULES_NAMES), XA_STRING, 8, NULL);
    if (rules) {
        x11.evdev = !strcmp(rules, "evdev");
        XFree(rules);
    }

    Bool set;
    XkbSetDetectableAutoRepeat(x11.dpy, True, &set);
    return true;

fail:
    shutdown();
    return false;
}

static void set_fullscreen(bool fs)
{
    if (!x11.atom.fs)
        return;

    XEvent event = {
        .xclient = {
            .type = ClientMessage,
            .send_event = True,
            .message_type = x11.atom.wm_state,
            .window = x11.win,
            .format = 32,
            .data = { .l = { fs, x11.atom.fs, 0, 1 } }
        }
    };
    XSendEvent(x11.dpy, x11.root, False, SubstructureRedirectMask | SubstructureNotifyMask, &event);
}

static void x11_set_fullscreen_monitors(int wm_mon_idx)
{
    if (!x11.dpy || !x11.win || !x11.atom.fs_monitors || wm_mon_idx < 0)
        return;

    XEvent event = {
        .xclient = {
            .type = ClientMessage,
            .send_event = True,
            .message_type = x11.atom.fs_monitors,
            .window = x11.win,
            .format = 32,
            .data = { .l = { wm_mon_idx, wm_mon_idx, wm_mon_idx, wm_mon_idx, 1 } }
        }
    };
    XSendEvent(x11.dpy, x11.root, False, SubstructureRedirectMask | SubstructureNotifyMask, &event);
}

static x11_rr_screen_resources_t *x11_rr_get_resources(void)
{
    if (!x11.dpy || !x11.rr.available)
        return NULL;
    if (x11.rr.GetScreenResourcesCurrent)
        return x11.rr.GetScreenResourcesCurrent(x11.dpy, x11.root);
    if (x11.rr.GetScreenResources)
        return x11.rr.GetScreenResources(x11.dpy, x11.root);
    return NULL;
}

static int x11_rr_mode_refresh(const x11_rr_mode_info_t *m)
{
    if (!m || !m->hTotal || !m->vTotal || !m->dotClock)
        return 0;
    double vtotal = (double)m->vTotal;
    if (m->modeFlags & X11_RR_DOUBLESCAN)
        vtotal *= 2.0;
    if (m->modeFlags & X11_RR_INTERLACE)
        vtotal /= 2.0;
    double denom = (double)m->hTotal * vtotal;
    if (denom <= 0.0)
        return 0;
    return (int)((double)m->dotClock / denom + 0.5);
}

static const x11_rr_mode_info_t *x11_rr_find_mode_by_id(const x11_rr_screen_resources_t *res,
                                                        x11_rr_mode_t id)
{
    if (!res || !id)
        return NULL;
    for (int i = 0; i < res->nmode; i++) {
        if (res->modes[i].id == id)
            return &res->modes[i];
    }
    return NULL;
}

static int x11_rr_get_output_refresh(x11_rr_screen_resources_t *res, x11_rr_output_t output)
{
    if (!res || !output || !x11.rr.GetOutputInfo || !x11.rr.FreeOutputInfo ||
        !x11.rr.GetCrtcInfo || !x11.rr.FreeCrtcInfo)
        return 0;

    x11_rr_output_info_t *oi = x11.rr.GetOutputInfo(x11.dpy, res, output);
    if (!oi)
        return 0;

    int hz = 0;
    if (oi->crtc) {
        x11_rr_crtc_info_t *ci = x11.rr.GetCrtcInfo(x11.dpy, res, oi->crtc);
        if (ci) {
            const x11_rr_mode_info_t *mi = x11_rr_find_mode_by_id(res, ci->mode);
            if (mi)
                hz = x11_rr_mode_refresh(mi);
            x11.rr.FreeCrtcInfo(ci);
        }
    }
    x11.rr.FreeOutputInfo(oi);
    return hz;
}

static void x11_rr_restore_mode(void)
{
    if (!x11.dpy || !x11.rr.active_mode_switch || !x11.rr.SetCrtcConfig ||
        !x11.rr.FreeScreenResources)
        return;

    x11_rr_screen_resources_t *res = x11_rr_get_resources();
    if (!res) {
        x11.rr.active_mode_switch = false;
        return;
    }

    x11.rr.internal_mode_change = true;
    Status st = x11.rr.SetCrtcConfig(
        x11.dpy, res, x11.rr.saved_crtc, CurrentTime,
        x11.rr.saved_x, x11.rr.saved_y,
        x11.rr.saved_mode, x11.rr.saved_rotation,
        x11.rr.saved_outputs, x11.rr.saved_noutputs);
    XSync(x11.dpy, False);
    x11.rr.internal_mode_change = false;
    x11.rr.FreeScreenResources(res);

    if (st != X11_RR_SET_CONFIG_SUCCESS) {
        Com_WPrintf("X11 RandR: failed to restore desktop mode (status %d)\n", st);
    }
    x11.rr.active_mode_switch = false;
}

typedef struct {
    x11_rr_output_t output;
    int             wm_mon_idx;
    int             x, y;
    int             width, height;
    int             refresh_rate;
    bool            primary;
} x11_rr_mon_entry_t;

static bool x11_rr_find_target_monitor(int target_idx, x11_rr_mon_entry_t *out)
{
    if (!out || !x11.dpy)
        return false;
    memset(out, 0, sizeof(*out));
    out->wm_mon_idx = -1;

    x11_rr_init();
    if (!x11.rr.available || !x11.rr.GetMonitors || !x11.rr.FreeMonitors)
        return false;

    int nmon = 0;
    x11_rr_monitor_info_t *mons = x11.rr.GetMonitors(x11.dpy, x11.root, True, &nmon);
    if (!mons || nmon <= 0)
        return false;

    x11_rr_screen_resources_t *res = x11_rr_get_resources();
    x11_rr_mon_entry_t entries[VID_MAX_DISPLAYS];
    int count = 0;
    for (int i = 0; i < nmon && count < VID_MAX_DISPLAYS; i++) {
        x11_rr_mon_entry_t *e = &entries[count];
        memset(e, 0, sizeof(*e));
        e->wm_mon_idx = i;
        e->x = mons[i].x;
        e->y = mons[i].y;
        e->width = mons[i].width;
        e->height = mons[i].height;
        e->primary = mons[i].primary != False;
        if (mons[i].noutput > 0 && mons[i].outputs) {
            e->output = mons[i].outputs[0];
            if (res)
                e->refresh_rate = x11_rr_get_output_refresh(res, e->output);
        }
        count++;
    }
    if (res && x11.rr.FreeScreenResources)
        x11.rr.FreeScreenResources(res);
    x11.rr.FreeMonitors(mons);

    if (count <= 0)
        return false;

    // Apply the exact same primary-first ordering used by VID_SortDisplaysPrimaryFirst().
    for (int i = 1; i < count; i++) {
        if (entries[i].primary) {
            x11_rr_mon_entry_t primary = entries[i];
            memmove(&entries[1], &entries[0], (size_t)i * sizeof(entries[0]));
            entries[0] = primary;
            break;
        }
    }

    int idx = (target_idx >= 0 && target_idx < count) ? target_idx : 0;
    *out = entries[idx];
    return true;
}

static bool x11_rr_apply_exclusive_mode(int target_idx)
{
    vid_display_mode_t dm = VID_GetDisplayMode();
    if (dm != VID_MODE_EXCLUSIVE) {
        x11_rr_restore_mode();
        x11.rr.exclusive_suspended = false;
        return false;
    }

    vrect_t fs_rc;
    int fs_freq = 0;
    if (!VID_GetFullscreen(&fs_rc, &fs_freq, NULL)) {
        x11_rr_restore_mode();
        return false;
    }
    int req_hz = VID_GetEffectiveRefreshRate(fs_freq);

    x11_rr_mon_entry_t mon;
    if (!x11_rr_find_target_monitor(target_idx, &mon) || !mon.output) {
        x11_rr_restore_mode();
        return false;
    }
    if (!x11.rr.GetOutputInfo || !x11.rr.FreeOutputInfo ||
        !x11.rr.GetCrtcInfo || !x11.rr.FreeCrtcInfo ||
        !x11.rr.SetCrtcConfig || !x11.rr.FreeScreenResources) {
        return false;
    }

    x11_rr_screen_resources_t *res = x11_rr_get_resources();
    if (!res)
        return false;

    x11_rr_output_info_t *oi = x11.rr.GetOutputInfo(x11.dpy, res, mon.output);
    if (!oi || !oi->crtc) {
        if (oi)
            x11.rr.FreeOutputInfo(oi);
        x11.rr.FreeScreenResources(res);
        return false;
    }

    x11_rr_crtc_t crtc = oi->crtc;
    x11_rr_crtc_info_t *ci = x11.rr.GetCrtcInfo(x11.dpy, res, crtc);
    if (!ci) {
        x11.rr.FreeOutputInfo(oi);
        x11.rr.FreeScreenResources(res);
        return false;
    }

    // If switching exclusive fullscreen to a different CRTC, restore the previous one first.
    if (x11.rr.active_mode_switch && x11.rr.saved_crtc != crtc) {
        x11.rr.FreeCrtcInfo(ci);
        x11.rr.FreeOutputInfo(oi);
        x11.rr.FreeScreenResources(res);
        x11_rr_restore_mode();
        res = x11_rr_get_resources();
        if (!res)
            return false;
        oi = x11.rr.GetOutputInfo(x11.dpy, res, mon.output);
        ci = (oi && oi->crtc) ? x11.rr.GetCrtcInfo(x11.dpy, res, oi->crtc) : NULL;
        if (!oi || !ci) {
            if (ci) x11.rr.FreeCrtcInfo(ci);
            if (oi) x11.rr.FreeOutputInfo(oi);
            x11.rr.FreeScreenResources(res);
            return false;
        }
        crtc = oi->crtc;
    }

    const bool rotated = (ci->rotation & (X11_RR_ROTATE_90 | X11_RR_ROTATE_270)) != 0;
    int cur_w = (int)ci->width;
    int cur_h = (int)ci->height;
    const x11_rr_mode_info_t *cur_mi = x11_rr_find_mode_by_id(res, ci->mode);
    int cur_hz = cur_mi ? x11_rr_mode_refresh(cur_mi) : mon.refresh_rate;

    int desk_w = x11.rr.active_mode_switch ? x11.rr.saved_width : cur_w;
    int desk_h = x11.rr.active_mode_switch ? x11.rr.saved_height : cur_h;
    int desk_hz = x11.rr.active_mode_switch ? x11.rr.saved_refresh : cur_hz;

    const vid_mode_desc_t req_mode = {
        .width = fs_rc.width,
        .height = fs_rc.height,
        .refresh_rate = fs_freq,
    };
    const vid_mode_desc_t desk_mode = {
        .width = desk_w,
        .height = desk_h,
        .refresh_rate = desk_hz,
    };
    if (!VID_ShouldUseExclusiveFullscreen(dm, &req_mode, &desk_mode,
                                          r_displayRefresh ? r_displayRefresh->integer : 0, true)) {
        x11.rr.FreeCrtcInfo(ci);
        x11.rr.FreeOutputInfo(oi);
        x11.rr.FreeScreenResources(res);
        x11_rr_restore_mode();
        x11.rr.exclusive_suspended = false;
        return false;
    }

    // Choose best matching RRMode on the target output.
    // Preserve desktop refresh when scaling down without an explicit r_displayRefresh.
    int target_hz = req_hz;
    if (target_hz <= 0 && fs_rc.width <= desk_w && fs_rc.height <= desk_h && desk_hz > 0)
        target_hz = desk_hz;

    x11_rr_mode_t best_mode = 0;
    int best_hz = 0;
    int best_diff = INT_MAX;

    for (int i = 0; i < oi->nmode; i++) {
        const x11_rr_mode_info_t *mi = x11_rr_find_mode_by_id(res, oi->modes[i]);
        if (!mi)
            continue;
        int mw = rotated ? (int)mi->height : (int)mi->width;
        int mh = rotated ? (int)mi->width : (int)mi->height;
        if (mw != fs_rc.width || mh != fs_rc.height)
            continue;
        int hz = x11_rr_mode_refresh(mi);
        if (target_hz > 0) {
            int diff = abs(hz - target_hz);
            if (!best_mode || diff < best_diff || (diff == best_diff && hz > best_hz)) {
                best_mode = mi->id;
                best_hz = hz;
                best_diff = diff;
            }
        } else {
            if (!best_mode || hz > best_hz) {
                best_mode = mi->id;
                best_hz = hz;
            }
        }
    }

    if (!best_mode) {
        Com_WPrintf("X11 RandR: requested exclusive mode %dx%d not available on display %d; using desktop fullscreen.\n",
                    fs_rc.width, fs_rc.height, target_idx);
        x11.rr.FreeCrtcInfo(ci);
        x11.rr.FreeOutputInfo(oi);
        x11.rr.FreeScreenResources(res);
        x11_rr_restore_mode();
        return false;
    }

    if (ci->mode == best_mode) {
        x11.rr.exclusive_suspended = false;
        x11.rr.FreeCrtcInfo(ci);
        x11.rr.FreeOutputInfo(oi);
        x11.rr.FreeScreenResources(res);
        return x11.rr.active_mode_switch;
    }

    if (!x11.rr.active_mode_switch) {
        x11.rr.saved_crtc = crtc;
        x11.rr.saved_mode = ci->mode;
        x11.rr.saved_rotation = ci->rotation;
        x11.rr.saved_x = ci->x;
        x11.rr.saved_y = ci->y;
        x11.rr.saved_width = cur_w;
        x11.rr.saved_height = cur_h;
        x11.rr.saved_refresh = cur_hz;
        x11.rr.saved_noutputs = min(ci->noutput, (int)q_countof(x11.rr.saved_outputs));
        for (int i = 0; i < x11.rr.saved_noutputs; i++)
            x11.rr.saved_outputs[i] = ci->outputs[i];
    }

    x11.rr.internal_mode_change = true;
    Status st = x11.rr.SetCrtcConfig(
        x11.dpy, res, crtc, CurrentTime,
        ci->x, ci->y, best_mode, ci->rotation,
        ci->outputs, ci->noutput);
    XSync(x11.dpy, False);
    x11.rr.internal_mode_change = false;

    x11.rr.FreeCrtcInfo(ci);
    x11.rr.FreeOutputInfo(oi);
    x11.rr.FreeScreenResources(res);

    if (st != X11_RR_SET_CONFIG_SUCCESS) {
        Com_WPrintf("X11 RandR: XRRSetCrtcConfig failed for %dx%d@%dHz (status %d); falling back to desktop fullscreen.\n",
                    fs_rc.width, fs_rc.height, best_hz, st);
        return false;
    }

    x11.rr.active_mode_switch = true;
    x11.rr.exclusive_suspended = false;
    Com_DPrintf("X11 RandR: switched display %d to %dx%d@%dHz\n",
                target_idx, fs_rc.width, fs_rc.height, best_hz);
    return true;
}

static bool x11_get_active_workarea(vid_window_bounds_t *out)
{
    if (!out || !x11.dpy || !x11.atom.workarea)
        return false;

    unsigned long desktop = 0;
    if (x11.atom.current_desktop) {
        int ncur = 0;
        unsigned long *cur = get_prop_list(x11.root, x11.atom.current_desktop, XA_CARDINAL, 32, &ncur);
        if (cur) {
            if (ncur >= 1)
                desktop = cur[0];
            XFree(cur);
        }
    }

    int nitems = 0;
    unsigned long *wa = get_prop_list(x11.root, x11.atom.workarea, XA_CARDINAL, 32, &nitems);
    if (!wa)
        return false;

    int num_desktops = nitems / 4;
    bool ok = false;
    if (num_desktops > 0) {
        int idx = ((int)desktop >= 0 && (int)desktop < num_desktops) ? (int)desktop : 0;
        int wx = (int)wa[idx * 4 + 0];
        int wy = (int)wa[idx * 4 + 1];
        int ww = (int)wa[idx * 4 + 2];
        int wh = (int)wa[idx * 4 + 3];
        if (ww > 0 && wh > 0) {
            out->x = wx;
            out->y = wy;
            out->width = ww;
            out->height = wh;
            ok = true;
        }
    }
    XFree(wa);
    return ok;
}

static int get_displays(vid_display_info_t *out, int max_displays)
{
    if (!out || max_displays <= 0 || !x11.dpy)
        return 0;

    int count = 0;
    x11_rr_init();
    if (x11.rr.available && x11.rr.GetMonitors && x11.rr.FreeMonitors) {
        int nmon = 0;
        x11_rr_monitor_info_t *mons = x11.rr.GetMonitors(x11.dpy, x11.root, True, &nmon);
        if (mons && nmon > 0) {
            x11_rr_screen_resources_t *res = x11_rr_get_resources();
            for (int i = 0; i < nmon && count < max_displays; i++) {
                vid_display_info_t *d = &out[count];
                memset(d, 0, sizeof(*d));
                d->index       = count;
                d->x           = mons[i].x;
                d->y           = mons[i].y;
                d->width       = mons[i].width;
                d->height      = mons[i].height;
                d->work_x      = mons[i].x;
                d->work_y      = mons[i].y;
                d->work_width  = mons[i].width;
                d->work_height = mons[i].height;
                d->primary     = mons[i].primary != False;
                if (res && mons[i].noutput > 0 && mons[i].outputs) {
                    d->refresh_rate = x11_rr_get_output_refresh(res, mons[i].outputs[0]);
                }
                char *aname = mons[i].name ? XGetAtomName(x11.dpy, mons[i].name) : NULL;
                if (aname) {
                    Q_strlcpy(d->name, aname, sizeof(d->name));
                    XFree(aname);
                } else {
                    Q_snprintf(d->name, sizeof(d->name), "X11 Display %d", count + 1);
                }
                count++;
            }
            if (res && x11.rr.FreeScreenResources)
                x11.rr.FreeScreenResources(res);
            x11.rr.FreeMonitors(mons);
        }
    }

    if (count == 0) {
        vid_display_info_t *d = &out[0];
        memset(d, 0, sizeof(*d));
        d->index       = 0;
        d->width       = DisplayWidth(x11.dpy, x11.screen);
        d->height      = DisplayHeight(x11.dpy, x11.screen);
        d->work_width  = d->width;
        d->work_height = d->height;
        d->primary     = true;
        Q_strlcpy(d->name, "X11 Default Screen", sizeof(d->name));
        count = 1;
    }

    // Intersect each monitor with EWMH _NET_WORKAREA so panels/docks are respected.
    vid_window_bounds_t workarea;
    if (x11_get_active_workarea(&workarea)) {
        const int64_t wa_x1 = workarea.x;
        const int64_t wa_y1 = workarea.y;
        const int64_t wa_x2 = wa_x1 + workarea.width;
        const int64_t wa_y2 = wa_y1 + workarea.height;
        for (int i = 0; i < count; i++) {
            vid_display_info_t *d = &out[i];
            int64_t ix1 = max((int64_t)d->x, wa_x1);
            int64_t iy1 = max((int64_t)d->y, wa_y1);
            int64_t ix2 = min((int64_t)d->x + d->width, wa_x2);
            int64_t iy2 = min((int64_t)d->y + d->height, wa_y2);
            if (ix2 > ix1 && iy2 > iy1) {
                d->work_x      = VID_SaturateInt64ToInt(ix1);
                d->work_y      = VID_SaturateInt64ToInt(iy1);
                d->work_width  = VID_SaturateInt64ToInt(ix2 - ix1);
                d->work_height = VID_SaturateInt64ToInt(iy2 - iy1);
            }
        }
    }

    // Put primary display at index 0 for predictable vid_display 0 behavior.
    VID_SortDisplaysPrimaryFirst(out, count);

    return count;
}

static bool x11_get_client_root_origin(int *out_x, int *out_y)
{
    if (!x11.dpy || !x11.win)
        return false;

    int rx = 0, ry = 0;
    Window child = None;
    if (!XTranslateCoordinates(x11.dpy, x11.win, x11.root, 0, 0, &rx, &ry, &child))
        return false;

    if (out_x)
        *out_x = rx;
    if (out_y)
        *out_y = ry;
    return true;
}

static vid_window_insets_t x11_get_frame_insets(void)
{
    vid_window_insets_t insets = { 0, 0, 0, 0 };
    if (!x11.dpy || !x11.win)
        return insets;

    if ((x11.flags & QVF_FULLSCREEN) || (r_noborder && r_noborder->integer != 0))
        return insets;

    if (x11.atom.frame_extents) {
        int nitems = 0;
        unsigned long *ext = get_prop_list(x11.win, x11.atom.frame_extents, XA_CARDINAL, 32, &nitems);
        if (ext) {
            if (nitems >= 4) {
                insets.left   = (int)ext[0];
                insets.right  = (int)ext[1];
                insets.top    = (int)ext[2];
                insets.bottom = (int)ext[3];
                XFree(ext);
                return insets;
            }
            XFree(ext);
        }
    }

    // Fallback: inspect reparented WM frame via XQueryTree.
    Window cur = x11.win;
    Window frame = None;
    for (int depth = 0; depth < 16; depth++) {
        Window root = None, parent = None;
        Window *children = NULL;
        unsigned int nchildren = 0;
        if (!XQueryTree(x11.dpy, cur, &root, &parent, &children, &nchildren))
            break;
        if (children)
            XFree(children);
        if (parent == None || parent == root) {
            if (cur != x11.win)
                frame = cur;
            break;
        }
        cur = parent;
    }

    if (frame != None) {
        Window root = None;
        int fx = 0, fy = 0;
        unsigned int fw = 0, fh = 0, fb = 0, fd = 0;
        int cx = 0, cy = 0;
        unsigned int cw = 0, ch = 0, cb = 0, cd = 0;
        int rel_x = 0, rel_y = 0;
        Window child = None;
        if (XGetGeometry(x11.dpy, frame, &root, &fx, &fy, &fw, &fh, &fb, &fd) &&
            XGetGeometry(x11.dpy, x11.win, &root, &cx, &cy, &cw, &ch, &cb, &cd) &&
            XTranslateCoordinates(x11.dpy, x11.win, frame, 0, 0, &rel_x, &rel_y, &child)) {
            int left = max(0, rel_x);
            int top  = max(0, rel_y);
            int right = max(0, (int)fw - (rel_x + (int)cw));
            int bottom = max(0, (int)fh - (rel_y + (int)ch));
            insets.left = left;
            insets.top = top;
            insets.right = right;
            insets.bottom = bottom;
        }
    }

    return insets;
}

static void x11_apply_motif_decorations(bool noborder)
{
    if (!x11.dpy || !x11.win || !x11.atom.motif_hints)
        return;

    struct {
        unsigned long flags;
        unsigned long functions;
        unsigned long decorations;
        long input_mode;
        unsigned long status;
    } hints = {
        .flags = 2, /* MWM_HINTS_DECORATIONS */
        .decorations = noborder ? 0 : 1,
    };

    XChangeProperty(x11.dpy, x11.win, x11.atom.motif_hints, x11.atom.motif_hints, 32,
                    PropModeReplace, (unsigned char *)&hints, 5);
}

static void x11_set_bypass_compositor(bool bypass)
{
    if (!x11.dpy || !x11.win || !x11.atom.bypass_compositor)
        return;

    unsigned long val = bypass ? 1UL : 0UL;
    XChangeProperty(x11.dpy, x11.win, x11.atom.bypass_compositor, XA_CARDINAL, 32,
                    PropModeReplace, (unsigned char *)&val, 1);
}

static void set_screensaver_inhibit(bool inhibit)
{
    if (!x11.dpy || Com_IsHeadless() || Com_IsWindowless())
        inhibit = false;

    if (!x11.xss_probed && inhibit) {
        x11.xss_probed = true;
        x11.xss_lib = dlopen("libXss.so.1", RTLD_LAZY | RTLD_LOCAL);
        if (x11.xss_lib) {
            x11.XScreenSaverSuspend = (pfnXScreenSaverSuspend)dlsym(x11.xss_lib, "XScreenSaverSuspend");
        }
    }

    if (inhibit) {
        if (!x11.screensaver_inhibited) {
            if (x11.XScreenSaverSuspend) {
                x11.XScreenSaverSuspend(x11.dpy, True);
            } else {
                XResetScreenSaver(x11.dpy);
                x11.last_screensaver_reset_ms = Sys_Milliseconds();
            }
            XFlush(x11.dpy);
            x11.screensaver_inhibited = true;
        }
    } else if (x11.screensaver_inhibited) {
        if (x11.XScreenSaverSuspend) {
            x11.XScreenSaverSuspend(x11.dpy, False);
            XFlush(x11.dpy);
        }
        x11.screensaver_inhibited = false;
    }
}

static void x11_ensure_window_on_screen(void)
{
    if (!x11.dpy || !x11.win || !x11.mapped || Com_IsWindowless() ||
        (x11.flags & QVF_FULLSCREEN) || x11.maximized || x11.hidden)
        return;

    int cur_x = x11.rc.x, cur_y = x11.rc.y;
    if (!x11_get_client_root_origin(&cur_x, &cur_y))
        return;
    if (x11.rc.width < 4 || x11.rc.height < 4)
        return;

    vid_display_info_t displays[VID_MAX_DISPLAYS];
    int display_count = get_displays(displays, VID_MAX_DISPLAYS);
    if (display_count <= 0)
        return;

    vid_window_insets_t insets = x11_get_frame_insets();
    vid_window_pos_t constrained = VID_ConstrainWindowToDisplays(
        (vid_window_pos_t){ cur_x, cur_y },
        x11.rc.width, x11.rc.height,
        insets, displays, display_count, -1, NULL);

    if (constrained.x != cur_x || constrained.y != cur_y) {
        vid_window_pos_t outer = VID_OuterOriginFromClient(constrained, insets);
        XMoveWindow(x11.dpy, x11.win, outer.x, outer.y);
        XFlush(x11.dpy);
        x11.rc.x = constrained.x;
        x11.rc.y = constrained.y;
        VID_SetGeometry(&x11.rc);
    }

    x11.placement_pending = false;
}

static void minimize(void)
{
    if (!x11.dpy || !x11.win || Com_IsWindowless() || Com_IsHeadless())
        return;

    XIconifyWindow(x11.dpy, x11.win, x11.screen);
    XFlush(x11.dpy);
}

static void update_icon(void)
{
    if (!x11.dpy || !x11.win)
        return;

    int mode = cl_gameIcon ? cl_gameIcon->integer : FNTECH2_ICON_MODE_BUILTIN;
    const fntech2_game_profile_t *profile = Com_ActiveGameProfile();
    const char *install_dir = (sys_basedir && sys_basedir->string[0]) ? sys_basedir->string : NULL;

    char title[128], app_id[96];
    Com_GameIcon_FormatWindowTitle(profile, mode, false, title, sizeof(title));
    Com_GameIcon_FormatAppId(profile, mode, app_id, sizeof(app_id));

    XStoreName(x11.dpy, x11.win, title);
    XSetIconName(x11.dpy, x11.win, title);

    XClassHint *ch = XAllocClassHint();
    if (ch) {
        ch->res_name  = app_id;
        ch->res_class = (char *)PRODUCT;
        XSetClassHint(x11.dpy, x11.win, ch);
        XFree(ch);
    }

    // Encode 32x32 + 64x64 ARGB frames for EWMH _NET_WM_ICON.
    static const int sizes[2] = { 32, 64 };
    size_t total_longs = (2u + 32u * 32u) + (2u + 64u * 64u);
    unsigned long *prop = Z_Malloc(total_longs * sizeof(*prop));
    size_t pos = 0;
    for (int s = 0; s < 2; s++) {
        int sz = sizes[s];
        uint8_t *rgba = Z_Malloc((size_t)sz * (size_t)sz * 4u);
        if (Com_GameIcon_RenderRGBA(profile, mode, install_dir, sz, rgba)) {
            prop[pos++] = (unsigned long)sz;
            prop[pos++] = (unsigned long)sz;
            size_t pixels = (size_t)sz * (size_t)sz;
            for (size_t i = 0; i < pixels; i++) {
                prop[pos++] = ((unsigned long)rgba[i * 4 + 3] << 24) |
                              ((unsigned long)rgba[i * 4 + 0] << 16) |
                              ((unsigned long)rgba[i * 4 + 1] << 8)  |
                              ((unsigned long)rgba[i * 4 + 2]);
            }
        }
        Z_Free(rgba);
    }

    if (pos > 0) {
        XChangeProperty(x11.dpy, x11.win, XA(_NET_WM_ICON), XA_CARDINAL, 32,
                        PropModeReplace, (unsigned char *)prop, (int)pos);
    }
    Z_Free(prop);
    XFlush(x11.dpy);
}

static bool is_headless(void)
{
    // X11 is never driver-inherently headless (unlike SDL dummy/offscreen);
    // com_headless/com_runtime_headless are checked in Com_HeadlessMode()
    // before consulting vid->is_headless(), so calling Com_IsWindowless()
    // here would infinitely recurse.
    return false;
}

static void set_mode(void)
{
    vid_display_info_t displays[VID_MAX_DISPLAYS];
    int display_count = get_displays(displays, VID_MAX_DISPLAYS);
    int target_idx = VID_GetDisplayIndex();
    if (target_idx < 0 || target_idx >= display_count)
        target_idx = 0;

    bool want_fs = (VID_GetDisplayMode() != VID_MODE_WINDOWED) && !Com_IsHeadless();
    bool noborder = (r_noborder && r_noborder->integer != 0);
    int pref = (VID_IsDisplayMovePending() || (vid_display && vid_display->integer > 0))
        ? target_idx : -1;

    x11.configured = false;

    if (Com_IsWindowless()) {
        // Focus-free windowless probe mode: keep window unmapped so it never
        // steals X11 desktop focus while still keeping GLX/Vulkan drawable valid.
        VID_GetGeometry(&x11.rc);
        XResizeWindow(x11.dpy, x11.win, x11.rc.width, x11.rc.height);
        VID_CancelWindowResize();
        R_ModeChanged(x11.rc.width, x11.rc.height, x11.flags);
        SCR_ModeChanged();
        return;
    }

    x11_apply_motif_decorations(!want_fs && noborder);
    x11_set_bypass_compositor(want_fs);

    int wm_mon_idx = -1;
    if (want_fs) {
        x11_rr_mon_entry_t target_mon;
        if (x11_rr_find_target_monitor(target_idx, &target_mon))
            wm_mon_idx = target_mon.wm_mon_idx;
        x11_rr_apply_exclusive_mode(target_idx);
        // Refresh display bounds in case an exclusive RandR switch updated dimensions.
        display_count = get_displays(displays, VID_MAX_DISPLAYS);
        if (target_idx < 0 || target_idx >= display_count)
            target_idx = 0;
    } else {
        x11_rr_restore_mode();
        x11.rr.exclusive_suspended = false;
    }

    if (!x11.mapped) {
        if (want_fs && display_count > 0) {
            XMoveWindow(x11.dpy, x11.win, displays[target_idx].x, displays[target_idx].y);
            x11_set_fullscreen_monitors(wm_mon_idx);
        } else if (display_count > 0) {
            VID_GetGeometry(&x11.rc);
            VID_ClampWindowRectToWorkAreas(&x11.rc, displays, display_count, pref);
            vid_window_insets_t insets = x11_get_frame_insets();
            vid_window_pos_t placed;
            if (r_centerWindow && r_centerWindow->integer != 0) {
                placed = VID_CenterWindowOnDisplay(
                    x11.rc.width, x11.rc.height, insets, displays, display_count, target_idx, NULL);
            } else {
                placed = VID_ConstrainWindowToDisplays(
                    (vid_window_pos_t){ x11.rc.x, x11.rc.y },
                    x11.rc.width, x11.rc.height, insets, displays, display_count, pref, NULL);
            }
            vid_window_pos_t outer = VID_OuterOriginFromClient(placed, insets);
            XMoveResizeWindow(x11.dpy, x11.win, outer.x, outer.y, x11.rc.width, x11.rc.height);
            x11.placement_pending = true;
        }
        if (want_fs && x11.atom.fs) {
            XChangeProperty(x11.dpy, x11.win, x11.atom.wm_state, XA_ATOM, 32,
                            PropModeAppend, (unsigned char *)&x11.atom.fs, 1);
        }
        XMapWindow(x11.dpy, x11.win);
        x11.mapped = true;
    } else if (want_fs) {
        if (display_count > 0) {
            if ((x11.flags & QVF_FULLSCREEN) && VID_IsDisplayMovePending()) {
                set_fullscreen(false);
                XSync(x11.dpy, False);
                XMoveWindow(x11.dpy, x11.win, displays[target_idx].x, displays[target_idx].y);
                XSync(x11.dpy, False);
            } else if (!(x11.flags & QVF_FULLSCREEN)) {
                XMoveWindow(x11.dpy, x11.win, displays[target_idx].x, displays[target_idx].y);
            }
            x11_set_fullscreen_monitors(wm_mon_idx);
        }
        set_fullscreen(true);
    } else if (x11.flags & QVF_FULLSCREEN) {
        set_fullscreen(false);
        x11.placement_pending = true;
    } else {
        VID_GetGeometry(&x11.rc);
        if (display_count > 0) {
            VID_ClampWindowRectToWorkAreas(&x11.rc, displays, display_count, pref);
            vid_window_insets_t insets = x11_get_frame_insets();
            vid_window_pos_t placed;
            if (r_centerWindow && r_centerWindow->integer != 0) {
                placed = VID_CenterWindowOnDisplay(
                    x11.rc.width, x11.rc.height, insets, displays, display_count, target_idx, NULL);
            } else {
                placed = VID_ConstrainWindowToDisplays(
                    (vid_window_pos_t){ x11.rc.x, x11.rc.y },
                    x11.rc.width, x11.rc.height, insets, displays, display_count, pref, NULL);
            }
            vid_window_pos_t outer = VID_OuterOriginFromClient(placed, insets);
            XMoveResizeWindow(x11.dpy, x11.win, outer.x, outer.y, x11.rc.width, x11.rc.height);
            x11.placement_pending = true;
        } else {
            XMoveResizeWindow(x11.dpy, x11.win, x11.rc.x, x11.rc.y, x11.rc.width, x11.rc.height);
        }
    }
    XFlush(x11.dpy);
}

typedef struct {
    int w;
    int h;
    int hz;
} x11_mode_desc_t;

static int x11_mode_cmp(const void *pa, const void *pb)
{
    const x11_mode_desc_t *a = (const x11_mode_desc_t *)pa;
    const x11_mode_desc_t *b = (const x11_mode_desc_t *)pb;
    int64_t area_a = (int64_t)a->w * a->h;
    int64_t area_b = (int64_t)b->w * b->h;
    if (area_a != area_b)
        return (area_a > area_b) ? -1 : 1;
    if (a->w != b->w)
        return (a->w > b->w) ? -1 : 1;
    if (a->hz != b->hz)
        return (a->hz > b->hz) ? -1 : 1;
    return 0;
}

static char *get_mode_list(void)
{
    x11_rr_mon_entry_t mon;
    if (!x11_rr_find_target_monitor(VID_GetDisplayIndex(), &mon) || !mon.output ||
        !x11.rr.GetOutputInfo || !x11.rr.FreeOutputInfo || !x11.rr.FreeScreenResources) {
        return Z_CopyString("desktop");
    }

    x11_rr_screen_resources_t *res = x11_rr_get_resources();
    if (!res)
        return Z_CopyString("desktop");

    x11_rr_output_info_t *oi = x11.rr.GetOutputInfo(x11.dpy, res, mon.output);
    if (!oi || oi->nmode <= 0) {
        if (oi)
            x11.rr.FreeOutputInfo(oi);
        x11.rr.FreeScreenResources(res);
        return Z_CopyString("desktop");
    }

    bool rotated = false;
    if (oi->crtc && x11.rr.GetCrtcInfo && x11.rr.FreeCrtcInfo) {
        x11_rr_crtc_info_t *ci = x11.rr.GetCrtcInfo(x11.dpy, res, oi->crtc);
        if (ci) {
            rotated = (ci->rotation & (X11_RR_ROTATE_90 | X11_RR_ROTATE_270)) != 0;
            x11.rr.FreeCrtcInfo(ci);
        }
    }

    x11_mode_desc_t modes[128];
    int count = 0;
    for (int i = 0; i < oi->nmode && count < (int)q_countof(modes); i++) {
        const x11_rr_mode_info_t *mi = x11_rr_find_mode_by_id(res, oi->modes[i]);
        if (!mi)
            continue;
        int w = rotated ? (int)mi->height : (int)mi->width;
        int h = rotated ? (int)mi->width : (int)mi->height;
        int hz = x11_rr_mode_refresh(mi);
        if (w < 320 || h < 240 || w > 16384 || h > 16384)
            continue;
        bool dup = false;
        for (int j = 0; j < count; j++) {
            if (modes[j].w == w && modes[j].h == h && modes[j].hz == hz) {
                dup = true;
                break;
            }
        }
        if (!dup) {
            modes[count].w = w;
            modes[count].h = h;
            modes[count].hz = hz;
            count++;
        }
    }

    x11.rr.FreeOutputInfo(oi);
    x11.rr.FreeScreenResources(res);

    if (count <= 0)
        return Z_CopyString("desktop");

    qsort(modes, (size_t)count, sizeof(modes[0]), x11_mode_cmp);

    size_t cap = 16u + (size_t)count * 24u;
    char *buf = Z_Malloc(cap);
    size_t len = Q_strlcpy(buf, "desktop", cap);
    for (int i = 0; i < count; i++) {
        char tok[32];
        if (modes[i].hz > 0)
            Q_snprintf(tok, sizeof(tok), " %dx%d@%d", modes[i].w, modes[i].h, modes[i].hz);
        else
            Q_snprintf(tok, sizeof(tok), " %dx%d", modes[i].w, modes[i].h);
        len = Q_strlcat(buf, tok, cap);
        if (len >= cap - 1)
            break;
    }
    return buf;
}

static int get_dpi_scale(void)
{
    return x11.dpi_scale > 0 ? x11.dpi_scale : 1;
}

static float get_dpi_scale_float(void)
{
    return VID_NormalizeDpiScale(x11.dpi_scale_f > 0.0f ? x11.dpi_scale_f : (float)get_dpi_scale());
}

static void mode_changed(void)
{
    if (x11.rc.width < 4 || x11.rc.height < 4)
        return;

    VID_CancelWindowResize();
    R_ModeChanged(x11.rc.width, x11.rc.height, x11.flags);
    SCR_ModeChanged();
}

static void configure_event(XConfigureEvent *event)
{
    if (event->width < 4 || event->height < 4)
        return;

    int root_x = event->x;
    int root_y = event->y;
    x11_get_client_root_origin(&root_x, &root_y);

    bool size_changed = (x11.rc.width != event->width || x11.rc.height != event->height);
    x11.rc.x = root_x;
    x11.rc.y = root_y;
    x11.rc.width = event->width;
    x11.rc.height = event->height;

    // The fullscreen state property may lag behind the initial ConfigureNotify;
    // never overwrite saved geometry while fullscreen, maximized, or hidden.
    if (!(x11.flags & QVF_FULLSCREEN) && !vid_fullscreen->integer &&
        !x11.maximized && !x11.hidden) {
        VID_SetGeometry(&x11.rc);
        vid_display_info_t displays[VID_MAX_DISPLAYS];
        int display_count = get_displays(displays, VID_MAX_DISPLAYS);
        if (display_count > 1) {
            int rx = x11.rc.x, ry = x11.rc.y;
            x11_get_client_root_origin(&rx, &ry);
            vid_window_bounds_t rect = { rx, ry, max(x11.rc.width, 1), max(x11.rc.height, 1) };
            int idx = VID_SelectDisplayForRect(rect, displays, display_count, -1);
            if (idx >= 0)
                VID_SyncDisplayIndexFromWindow(idx);
        }
    }

    if (!x11.configured) {
        mode_changed();
    } else if (size_changed) {
        VID_NotifyWindowResize(x11.rc.width, x11.rc.height, x11.flags, true);
    }

    x11.configured = true;
    if (x11.mouse.warp_pending) {
        XWarpPointer(x11.dpy, None, x11.win, 0, 0, 0, 0, x11.mouse.warp_x, x11.mouse.warp_y);
        x11.mouse.warp_pending = false;
    }
}

static void key_event(XKeyEvent *event)
{
    const keytable_t *tab = x11.evdev ? &keytable_evdev : &keytable_at;
    int code = event->keycode - 8;
    int key = 0;

    if (code > 0 && code < tab->count)
        key = tab->keys[code];

    if (!key) {
        Com_DPrintf("Unknown keycode %d\n", code);
        return;
    }

    Key_Event2(key, event->type == KeyPress, com_eventTime);
}

static void button_event(XButtonEvent *event)
{
    static const uint8_t buttontab[] = {
        K_MOUSE1, K_MOUSE3, K_MOUSE2, K_MWHEELUP, K_MWHEELDOWN,
        K_MWHEELLEFT, K_MWHEELRIGHT, K_MOUSE4, K_MOUSE5,
        K_MOUSE6, K_MOUSE7, K_MOUSE8
    };

    if (event->button < 1 || event->button > q_countof(buttontab)) {
        Com_DPrintf("Unknown button %d\n", event->button);
        return;
    }

    // Alt + Left-click starts a native EWMH window move on borderless windows
    if (event->type == ButtonPress && event->button == Button1 &&
        (event->state & Mod1Mask) && !(x11.flags & QVF_FULLSCREEN) &&
        r_noborder && r_noborder->integer != 0 && !x11.mouse.mode.relative_motion &&
        !Com_IsHeadless() && x11.atom.moveresize) {
        XUngrabPointer(x11.dpy, CurrentTime);
        XEvent ev = {
            .xclient = {
                .type = ClientMessage,
                .window = x11.win,
                .message_type = x11.atom.moveresize,
                .format = 32,
                .data.l = {
                    event->x_root,
                    event->y_root,
                    8, /* _NET_WM_MOVERESIZE_MOVE */
                    Button1,
                    1, /* normal application */
                }
            }
        };
        XSendEvent(x11.dpy, x11.root, False,
                   SubstructureRedirectMask | SubstructureNotifyMask, &ev);
        XFlush(x11.dpy);
        return;
    }

    int key = buttontab[event->button - 1];
    if (IN_GetPointerMode().report_absolute) {
        in_pointer_pos_t pos = IN_ProjectPointerToDrawable(
            event->x, event->y,
            x11.rc.width, x11.rc.height,
            r_config.width, r_config.height);
        UI_MouseEvent(pos.x, pos.y);
    }
    Key_Event(key, event->type == ButtonPress, com_eventTime);
}

static void message_event(XClientMessageEvent *event)
{
    if (event->format == 32 && event->data.l[0] == x11.atom.delete)
        Com_Quit(NULL, ERR_DISCONNECT);
}

static void property_event(XPropertyEvent *event)
{
    Atom *state;
    int nitems;

    Com_DDPrintf("%s\n", XAs(event->atom));
    if (event->window == x11.root) {
        if (event->atom == x11.atom.workarea || event->atom == x11.atom.current_desktop) {
            VID_NotifyDisplayTopologyChanged();
            x11_ensure_window_on_screen();
        }
        return;
    }

    if (event->window != x11.win)
        return;

    if (event->atom == x11.atom.frame_extents) {
        if (x11.placement_pending)
            x11_ensure_window_on_screen();
        return;
    }

    if (event->atom != x11.atom.wm_state)
        return;
    if (!(state = get_prop_list(x11.win, event->atom, XA_ATOM, 32, &nitems)))
        return;

    bool fs = false;
    bool hidden = false;
    bool maximized = false;
    for (int i = 0; i < nitems; i++) {
        if (state[i] == None)
            continue;
        if (state[i] == x11.atom.fs)
            fs = true;
        else if (state[i] == x11.atom.hidden)
            hidden = true;
        else if ((x11.atom.max_horz && state[i] == x11.atom.max_horz) ||
                 (x11.atom.max_vert && state[i] == x11.atom.max_vert))
            maximized = true;
        Com_DDPrintf("  %s\n", XAs(state[i]));
    }
    XFree(state);

    x11.maximized = maximized;
    x11.hidden = hidden;
    if (!fs)
        VID_SyncMaximizedState(maximized);

    bool was_fs = x11.flags & QVF_FULLSCREEN;
    if (fs)
        x11.flags |= QVF_FULLSCREEN;
    else
        x11.flags &= ~QVF_FULLSCREEN;

    if (was_fs != fs) {
        x11_set_bypass_compositor(fs);
        if (!fs) {
            x11_rr_restore_mode();
            x11.rr.exclusive_suspended = false;
            x11.placement_pending = true;
        }
        mode_changed();
    }

    if ((bool)vid_fullscreen->integer != fs)
        Cvar_SetInteger(vid_fullscreen, fs, FROM_CODE);

    if (hidden)
        CL_Activate(ACT_MINIMIZED);
}

static void raw_motion_event(XIRawEvent *event)
{
    if (!x11.mouse.mode.relative_motion)
        return;

    double *v = event->raw_values;
    if (XIMaskIsSet(event->valuators.mask, 0))
        x11.mouse.x = IN_FiniteOrDouble(x11.mouse.x + IN_FiniteOrDouble(*v++, 0.0), 0.0);
    if (XIMaskIsSet(event->valuators.mask, 1))
        x11.mouse.y = IN_FiniteOrDouble(x11.mouse.y + IN_FiniteOrDouble(*v++, 0.0), 0.0);
}

static void generic_event(XGenericEventCookie *event)
{
    if (event->extension != x11.mouse.xi_opcode)
        return;
    if (!XGetEventData(x11.dpy, event))
        return;
    switch (event->evtype) {
    case XI_RawMotion:
        raw_motion_event(event->data);
        break;
    }
    XFreeEventData(x11.dpy, event);
}

static int grab_pointer(bool hide_cursor)
{
    Cursor cursor = hide_cursor ? x11.empty_cursor : None;
    return XGrabPointer(x11.dpy, x11.win, True, 0, GrabModeAsync, GrabModeAsync,
                        x11.win, cursor, CurrentTime);
}

static void focus_event(XFocusChangeEvent *event)
{
    if (event->type == FocusOut) {
        if (event->mode == NotifyGrab || event->mode == NotifyUngrab)
            return;
        if (x11.rr.active_mode_switch) {
            vid_display_info_t displays[VID_MAX_DISPLAYS];
            int count = get_displays(displays, VID_MAX_DISPLAYS);
            int policy = r_minimizeOnFocusLoss ? r_minimizeOnFocusLoss->integer : -1;
            if (VID_ShouldMinimizeOnFocusLoss(policy, count, true)) {
                x11_rr_restore_mode();
                x11.rr.exclusive_suspended = true;
                XIconifyWindow(x11.dpy, x11.win, x11.screen);
                XFlush(x11.dpy);
            }
        }
        CL_Activate(ACT_RESTORED);
        return;
    }

    if (x11.rr.exclusive_suspended && (x11.flags & QVF_FULLSCREEN) &&
        VID_GetDisplayMode() == VID_MODE_EXCLUSIVE) {
        x11_rr_apply_exclusive_mode(VID_GetDisplayIndex());
    }

    CL_Activate(ACT_ACTIVATED);

    if (event->mode != NotifyUngrab)
        return;
    if (!x11.mouse.grab_pending)
        return;

    int ret = grab_pointer(!x11.mouse.mode.show_system_cursor);
    if (ret != GrabSuccess) {
        Com_EPrintf("Mouse grab failed with error %d\n", ret);
        return;
    }

    x11.mouse.x = 0;
    x11.mouse.y = 0;
    x11.mouse.grabbed = true;
    x11.mouse.grab_pending = false;
}

static void selection_request(XSelectionRequestEvent *event)
{
    Com_DDPrintf("%#lx %s %s\n", event->requestor, XAs(event->selection), XAs(event->target));

    XEvent reply = {
        .xselection = {
            .type = SelectionNotify,
            .requestor = event->requestor,
            .selection = event->selection,
            .target = event->target,
            .time = event->time,
        }
    };

    if (x11.clipboard_data && event->selection == XA(CLIPBOARD) && event->property) {
        if (event->target == XA(TARGETS)) {
            Atom target = XA_STRING;
            XChangeProperty(x11.dpy, event->requestor, event->property, XA_ATOM, 32,
                            PropModeReplace, (unsigned char *)&target, 1);
            reply.xselection.property = event->property;
        } else if (event->target == XA_STRING) {
            XChangeProperty(x11.dpy, event->requestor, event->property, XA_STRING, 8,
                            PropModeReplace, (unsigned char *)x11.clipboard_data, strlen(x11.clipboard_data));
            reply.xselection.property = event->property;
        }
    }

    XSendEvent(x11.dpy, event->requestor, False, 0, &reply);
}

#if USE_DEBUG
static const char *const eventtab[LASTEvent] = {
    "<error>", "<reply>", "KeyPress", "KeyRelease", "ButtonPress",
    "ButtonRelease", "MotionNotify", "EnterNotify", "LeaveNotify", "FocusIn",
    "FocusOut", "KeymapNotify", "Expose", "GraphicsExpose", "NoExpose",
    "VisibilityNotify", "CreateNotify", "DestroyNotify", "UnmapNotify",
    "MapNotify", "MapRequest", "ReparentNotify", "ConfigureNotify",
    "ConfigureRequest", "GravityNotify", "ResizeRequest", "CirculateNotify",
    "CirculateRequest", "PropertyNotify", "SelectionClear", "SelectionRequest",
    "SelectionNotify", "ColormapNotify", "ClientMessage", "MappingNotify",
    "GenericEvent"
};
#endif

static void pump_events(void)
{
    XEvent event;

    while (XPending(x11.dpy)) {
        XNextEvent(x11.dpy, &event);
        Com_DDDPrintf("%s\n", event.type < q_countof(eventtab) ? eventtab[event.type] : "<unknown>");
        if (x11.rr.available &&
            (event.type == x11.rr.event_base + X11_RR_SCREEN_CHANGE_NOTIFY ||
             event.type == x11.rr.event_base + X11_RR_NOTIFY)) {
            if (x11.rr.UpdateConfiguration)
                x11.rr.UpdateConfiguration(&event);
            if (!x11.rr.internal_mode_change) {
                VID_NotifyDisplayTopologyChanged();
                x11_ensure_window_on_screen();
            }
            continue;
        }
        switch (event.type) {
        case GenericEvent:
            generic_event(&event.xcookie);
            break;
        case ConfigureNotify:
            configure_event(&event.xconfigure);
            break;
        case KeyPress:
        case KeyRelease:
            key_event(&event.xkey);
            break;
        case ButtonPress:
        case ButtonRelease:
            button_event(&event.xbutton);
            break;
        case EnterNotify:
            if (event.xcrossing.mode == NotifyNormal) {
                x11.mouse.in_window = true;
                IN_NotifyPointerWindowState(true);
                UI_MouseEnter();
                if (x11.win && !x11.mouse.grabbed) {
                    XDefineCursor(x11.dpy, x11.win,
                                  !x11.mouse.mode.show_system_cursor ? x11.empty_cursor : None);
                }
                if (!Com_IsHeadless() && IN_GetPointerMode().report_absolute) {
                    in_pointer_pos_t pos = IN_ProjectPointerToDrawable(
                        event.xcrossing.x, event.xcrossing.y,
                        x11.rc.width, x11.rc.height,
                        r_config.width, r_config.height);
                    UI_MouseEvent(pos.x, pos.y);
                }
            }
            break;
        case LeaveNotify:
            if (event.xcrossing.mode == NotifyNormal) {
                x11.mouse.in_window = false;
                IN_NotifyPointerWindowState(false);
                UI_MouseLeave();
                if (x11.win && !x11.mouse.grabbed) {
                    XDefineCursor(x11.dpy, x11.win, None);
                }
            }
            break;
        case MotionNotify:
            if (!Com_IsHeadless() && IN_GetPointerMode().report_absolute) {
                bool in_bounds = IN_PointerInBounds(
                    event.xmotion.x, event.xmotion.y,
                    x11.rc.width, x11.rc.height);
                x11.mouse.in_window = in_bounds;
                IN_NotifyPointerWindowState(in_bounds);
                in_pointer_pos_t pos = IN_ProjectPointerToDrawable(
                    event.xmotion.x, event.xmotion.y,
                    x11.rc.width, x11.rc.height,
                    r_config.width, r_config.height);
                UI_MouseEvent(pos.x, pos.y);
            }
            break;
        case UnmapNotify:
            if (x11.rr.active_mode_switch) {
                x11_rr_restore_mode();
                x11.rr.exclusive_suspended = true;
            }
            CL_Activate(ACT_MINIMIZED);
            break;
        case MapNotify:
            CL_Activate(ACT_RESTORED);
            if (x11.placement_pending)
                x11_ensure_window_on_screen();
            break;
        case Expose:
            VID_NotifyWindowOccluded(false);
            if (event.xexpose.count == 0 && x11.placement_pending)
                x11_ensure_window_on_screen();
            break;
        case VisibilityNotify:
            VID_NotifyWindowOccluded(event.xvisibility.state == VisibilityFullyObscured);
            break;
        case FocusIn:
        case FocusOut:
            focus_event(&event.xfocus);
            break;
        case PropertyNotify:
            property_event(&event.xproperty);
            break;
        case ClientMessage:
            message_event(&event.xclient);
            break;
        case DestroyNotify:
            Com_Quit(NULL, ERR_DISCONNECT);
            break;
        case SelectionRequest:
            selection_request(&event.xselectionrequest);
            break;
        case SelectionClear:
            if (event.xselectionclear.selection == XA(CLIPBOARD))
                Z_Freep(&x11.clipboard_data);
            break;
        }
    }

    if (x11.screensaver_inhibited && !x11.XScreenSaverSuspend) {
        unsigned now = Sys_Milliseconds();
        if (now - x11.last_screensaver_reset_ms >= 30000u) {
            XResetScreenSaver(x11.dpy);
            XFlush(x11.dpy);
            x11.last_screensaver_reset_ms = now;
        }
    }
}

static bool init_mouse(void)
{
    if (Com_IsHeadless())
        return false;

    int event, error;
    if (!XQueryExtension(x11.dpy, "XInputExtension", &x11.mouse.xi_opcode, &event, &error)) {
        Com_EPrintf("XInputExtension not available\n");
        return false;
    }

    int major = 2;
    int minor = 0;
    if (XIQueryVersion(x11.dpy, &major, &minor) != Success) {
        Com_EPrintf("XInput2 not available\n");
        return false;
    }

    uint8_t mask[4] = { 0 };
    XIEventMask eventmask = {
        .deviceid = XIAllMasterDevices,
        .mask_len = sizeof(mask),
        .mask = mask
    };
    XISetMask(mask, XI_RawMotion);
    XISelectEvents(x11.dpy, x11.root, &eventmask, 1);

    Com_Printf("XInput2 mouse initialized\n");
    x11.mouse.initialized = true;
    return true;
}

static void shutdown_mouse(void)
{
    if (x11.mouse.grabbed)
        XUngrabPointer(x11.dpy, CurrentTime);

    memset(&x11.mouse, 0, sizeof(x11.mouse));
}

static void apply_pointer_mode(const in_pointer_mode_t *mode)
{
    if (!x11.mouse.initialized || !mode)
        return;

    if (Com_IsHeadless()) {
        if (x11.mouse.grabbed) {
            XUngrabPointer(x11.dpy, CurrentTime);
            x11.mouse.grabbed = false;
        }
        x11.mouse.grab_pending = false;
        x11.mouse.x = 0;
        x11.mouse.y = 0;
        memset(&x11.mouse.mode, 0, sizeof(x11.mouse.mode));
        x11.mouse.mode.show_system_cursor = true;
        return;
    }

    // Only grab/confine pointer in active relative mouselook; never clamp free menu/console cursors.
    bool want_grab = mode->relative_motion;
    bool cursor_changed = (x11.mouse.mode.show_system_cursor != mode->show_system_cursor);

    x11.mouse.x = 0;
    x11.mouse.y = 0;
    x11.mouse.grab_pending = false;
    x11.mouse.mode = *mode;
    x11.mouse.mode.confine_to_window = want_grab;

    if (want_grab) {
        if (!x11.mouse.grabbed || cursor_changed) {
            if (grab_pointer(!mode->show_system_cursor) != GrabSuccess) {
                x11.mouse.grab_pending = true;  // wait for other client grab to be released
                x11.mouse.grabbed = false;
                return;
            }
            x11.mouse.grabbed = true;
        }
    } else {
        if (x11.mouse.grabbed) {
            XUngrabPointer(x11.dpy, CurrentTime);
            x11.mouse.grabbed = false;
        }
        if (x11.win) {
            XDefineCursor(x11.dpy, x11.win,
                          (!mode->show_system_cursor && x11.mouse.in_window) ? x11.empty_cursor : None);
        }
    }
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
    if (!x11.mouse.initialized)
        return "disabled";
    if (x11.mouse.mode.relative_motion)
        return "x11-xi2-relative";
    if (x11.mouse.mode.report_absolute)
        return "x11-absolute";
    return "x11-idle";
}

static void warp_mouse(int x, int y)
{
    if (Com_IsHeadless())
        return;

    if (!x11.configured) {
        x11.mouse.warp_pending = true;
        x11.mouse.warp_x = x;
        x11.mouse.warp_y = y;
        return;
    }
    XWarpPointer(x11.dpy, None, x11.win, 0, 0, 0, 0, x, y);
}

static bool get_mouse_motion(int *dx, int *dy)
{
    if (!x11.mouse.initialized || !x11.mouse.mode.relative_motion || !x11.mouse.grabbed) {
        x11.mouse.x = 0;
        x11.mouse.y = 0;
        return false;
    }

    *dx = IN_TruncateFiniteFloatToInt((float)x11.mouse.x);
    *dy = IN_TruncateFiniteFloatToInt((float)x11.mouse.y);
    x11.mouse.x -= (double)*dx;
    x11.mouse.y -= (double)*dy;
    return true;
}

static char *get_selection(Atom sel)
{
    Atom type;
    int format;
    unsigned long nitems;
    unsigned long bytes_left;
    unsigned char *data;

    Window sowner = XGetSelectionOwner(x11.dpy, sel);
    if (sowner == None)
        return NULL;
    if (sowner == x11.win)
        return sel == XA(CLIPBOARD) ? Z_CopyString(x11.clipboard_data) : NULL;

    Atom property = XA(GETCLIPBOARDDATA_PROP);

    XConvertSelection(x11.dpy, sel, XA_STRING, property, x11.win, CurrentTime);

    unsigned now = Sys_Milliseconds();
    unsigned deadline = now + 50;
    while (1) {
        XEvent event;
        if (XCheckTypedWindowEvent(x11.dpy, x11.win, SelectionNotify, &event))
            break;

        if (now > deadline)
            return NULL;

        struct pollfd fd = {
            .fd = ConnectionNumber(x11.dpy),
            .events = POLLIN,
        };
        if (poll(&fd, 1, deadline - now) <= 0)
            return NULL;

        now = Sys_Milliseconds();
    }

    if (XGetWindowProperty(x11.dpy, x11.win, property, 0, 1024, True,
                           AnyPropertyType, &type, &format, &nitems, &bytes_left, &data))
        return NULL;

    if (format != 8) {
        XFree(data);
        return NULL;
    }

    char *copy = UTF8_TranslitString((char *)data);
    XFree(data);
    return copy;
}

static char *get_selection_data(void)
{
    return get_selection(XA_PRIMARY);
}

static char *get_clipboard_data(void)
{
    return get_selection(XA(CLIPBOARD));
}

static void set_clipboard_data(const char *data)
{
    if (!data || !*data)
        return;

    Z_Freep(&x11.clipboard_data);

    XSetSelectionOwner(x11.dpy, XA(CLIPBOARD), x11.win, CurrentTime);

    if (XGetSelectionOwner(x11.dpy, XA(CLIPBOARD)) == x11.win)
        x11.clipboard_data = Z_CopyString(data);
}

static void flash_window(bool urgent)
{
    (void)urgent;
    if (!x11.dpy || !x11.win || !x11.atom.wm_state || !x11.atom.demands_attention || Com_IsHeadless())
        return;

    XEvent ev = {
        .xclient = {
            .type = ClientMessage,
            .window = x11.win,
            .message_type = x11.atom.wm_state,
            .format = 32,
            .data.l = {
                1, /* _NET_WM_STATE_ADD */
                (long)x11.atom.demands_attention,
                0,
                1,
                0,
            }
        }
    };
    XSendEvent(x11.dpy, x11.root, False,
               SubstructureRedirectMask | SubstructureNotifyMask, &ev);
    XFlush(x11.dpy);
}

static void center_window(void)
{
    if (!x11.dpy || !x11.win || (x11.flags & QVF_FULLSCREEN) || Com_IsHeadless())
        return;

    vid_display_info_t displays[VID_MAX_DISPLAYS];
    int count = get_displays(displays, VID_MAX_DISPLAYS);
    if (count <= 0)
        return;

    int target_idx = VID_GetDisplayIndex();
    if (target_idx < 0 || target_idx >= count)
        target_idx = 0;

    vid_window_insets_t insets = x11_get_frame_insets();
    vid_window_pos_t placed = VID_CenterWindowOnDisplay(
        x11.rc.width, x11.rc.height, insets, displays, count, target_idx, NULL);
    vid_window_pos_t outer = VID_OuterOriginFromClient(placed, insets);
    XMoveWindow(x11.dpy, x11.win, outer.x, outer.y);
    XFlush(x11.dpy);
}

static void set_maximized(bool maximized)
{
    if (!x11.dpy || !x11.win || (x11.flags & QVF_FULLSCREEN) || Com_IsHeadless())
        return;
    if (!x11.atom.wm_state || !x11.atom.max_horz || !x11.atom.max_vert)
        return;

    XEvent ev = {
        .xclient = {
            .type = ClientMessage,
            .window = x11.win,
            .message_type = x11.atom.wm_state,
            .format = 32,
            .data.l = {
                maximized ? 1 : 0,
                (long)x11.atom.max_horz,
                (long)x11.atom.max_vert,
                1,
                0,
            }
        }
    };
    XSendEvent(x11.dpy, x11.root, False,
               SubstructureRedirectMask | SubstructureNotifyMask, &ev);
    XFlush(x11.dpy);
    VID_SyncMaximizedState(maximized);
}

static bool is_maximized(void)
{
    return x11.maximized && !(x11.flags & QVF_FULLSCREEN);
}

static bool probe(void)
{
    Display *dpy = XOpenDisplay(NULL);

    if (dpy) {
        XCloseDisplay(dpy);
        return true;
    }

    return false;
}

const vid_driver_t vid_x11 = {
    .name = "x11",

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
    .center_window = center_window,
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
