from __future__ import annotations

from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]


def _read(rel: str) -> str:
    return (ROOT / rel).read_text(encoding="utf-8")


def _read_rmlui_cpp() -> str:
    return "\n".join(
        _read(f"src/client/ui_rmlui/{name}")
        for name in ("rml_runtime.cpp", "rml_screens.cpp", "rml_settings_catalog.cpp")
    )


def test_shared_window_policy_and_refresh_contracts() -> None:
    video_h = _read("inc/client/video.h")
    vid_policy_c = _read("src/client/vid_policy.c")
    refresh_c = _read("src/client/refresh.c")

    for token in (
        "VID_RESIZE_DEBOUNCE_MS",
        "VID_OuterOriginFromClient(",
        "VID_OuterBoundsFromClient(",
        "VID_ConstrainClientOrigin(",
        "VID_SelectDisplayForRect(",
        "VID_ConstrainWindowToDisplays(",
        "VID_SortDisplaysPrimaryFirst(",
        "VID_ShouldUseExclusiveFullscreen(",
        "VID_ResizeScheduler_Notify(",
        "VID_ResizeScheduler_Complete(",
        "VID_ResizeScheduler_ConsumeIfReady(",
        "VID_NotifyWindowResize(",
        "VID_CompleteWindowResize(",
        "VID_CancelWindowResize(",
        "VID_NotifyDisplayTopologyChanged(",
        "VID_IsDisplayMovePending(",
        "void (*minimize)(void);",
        "extern cvar_t       *r_noborder;",
        "extern cvar_t       *r_displayRefresh;",
    ):
        assert token in video_h, f"Missing {token} in inc/client/video.h"

    assert "0x80000000u" in vid_policy_c, "Resize deadline comparison must remain wrap-safe"
    assert "width < 4 || height < 4" in vid_policy_c

    for token in (
        'Cvar_Get("r_noborder", "0", CVAR_ARCHIVE)',
        'Cvar_Get("r_displayRefresh", "0", CVAR_ARCHIVE)',
        'Cmd_AddCommand("minimize", VID_Minimize_f)',
        "VID_IsDisplayMovePending(",
        "VID_NotifyDisplayTopologyChanged(",
        "VID_ResizeScheduler_ConsumeIfReady(",
        "Cbuf_AddInputText(",
        "Com_IsHeadless()",
    ):
        assert token in refresh_c, f"Missing {token} in src/client/refresh.c"


def test_sdl3_and_macos_window_management_contracts() -> None:
    sdl_c = _read("src/unix/video/sdl.c")
    mac_h = _read("src/unix/video/sdl_macos_window.h")
    mac_m = _read("src/unix/video/sdl_macos_window.m")
    meson = _read("meson.build")

    for token in (
        "SDL_HINT_APP_ID",
        "SDL_PROP_WINDOW_CREATE_HIDDEN_BOOLEAN",
        "SDL_SetWindowMinimumSize(sdl.window, 320, 240)",
        "SDL_GetWindowBordersSize(",
        "FNTECH2_MacGetWindowBordersSize(",
        "sdl_can_position_top_level_windows(",
        "sdl_ensure_window_on_screen(",
        "SDL_SetWindowHitTest(",
        "SDL_HITTEST_DRAGGABLE",
        "VID_SortDisplaysPrimaryFirst(",
        "VID_ShouldUseExclusiveFullscreen(",
        "VID_IsDisplayMovePending(",
        "SDL_EVENT_DISPLAY_ADDED",
        "SDL_EVENT_DISPLAY_REMOVED",
        "SDL_EVENT_DISPLAY_MOVED",
        "SDL_EVENT_WINDOW_DISPLAY_CHANGED",
        "SDL_EVENT_WINDOW_DISPLAY_SCALE_CHANGED",
        "SDL_EVENT_WINDOW_MAXIMIZED",
        "SDL_WINDOW_MAXIMIZED | SDL_WINDOW_MINIMIZED",
        "VID_NotifyDisplayTopologyChanged(",
        "VID_NotifyWindowResize(",
        ".minimize = minimize,",
    ):
        assert token in sdl_c, f"Missing {token} in src/unix/video/sdl.c"

    assert "FNTECH2_MacGetWindowBordersSize" in mac_h
    assert "SDL_PROP_WINDOW_COCOA_WINDOW_POINTER" in mac_m
    assert "contentRectForFrameRect" in mac_m
    assert "src/unix/video/sdl_macos_window.m" in meson
    assert "AppKit" in meson


def test_win32_dpi_multiscreen_and_manifest_contracts() -> None:
    win_h = _read("src/windows/client.h")
    win_c = _read("src/windows/client.c")
    wgl_c = _read("src/windows/wgl.c")
    egl_c = _read("src/windows/egl.c")
    manifest = _read("src/windows/res/q2pro.exe.manifest")
    win_meson = _read("src/windows/meson.build")

    assert "PerMonitorV2, PerMonitor" in manifest
    assert "../../version/fntech2_version.h" in win_meson

    for token in (
        "WIN_TIMER_TOPMOST",
        "WIN_TIMER_GAMMA",
        "AdjustWindowRectExForDpi",
        "GetDpiForMonitor",
        "Win_Minimize",
    ):
        assert token in win_h, f"Missing {token} in src/windows/client.h"

    for token in (
        "Win_AdjustWindowRectForDpi(",
        "GetDpiForMonitor",
        "AdjustWindowRectExForDpi",
        "Win_RecoverWindowPlacement(",
        "WM_DPICHANGED",
        "WM_SETTINGCHANGE",
        "SPI_SETWORKAREA",
        "WM_DISPLAYCHANGE",
        "WM_GETMINMAXINFO",
        "WM_ENTERSIZEMOVE",
        "WM_EXITSIZEMOVE",
        "WM_NCHITTEST",
        "HTCAPTION",
        "WIN_TIMER_TOPMOST",
        "WIN_TIMER_GAMMA",
        "SM_CMONITORS",
        "IsIconic(",
        "IsZoomed(",
        "VID_IsDisplayMovePending(",
        "VID_NotifyDisplayTopologyChanged(",
        "VID_NotifyWindowResize(",
        "VID_CompleteWindowResize(",
        "VID_GetEffectiveRefreshRate(",
        "Win_Minimize",
    ):
        assert token in win_c, f"Missing {token} in src/windows/client.c"

    assert ".minimize = Win_Minimize," in wgl_c
    assert ".minimize = Win_Minimize," in egl_c


def test_win32_render_window_creation_can_fail_cleanly() -> None:
    win = _read("src/windows/client.c")
    egl = _read("src/windows/egl.c")
    wgl = _read("src/windows/wgl.c")

    # Failed window creation must return control to CL_TryInitVideoDrivers.
    init = win[win.index("static bool Win_InitFailed"):win.index("void Win_FatalShutdown")]
    assert "Com_Error(ERR_FATAL" not in init
    assert "Win_Shutdown();" in init
    for operation in ("RegisterClassExA", "CreateWindowExA", "GetDC"):
        assert f'return Win_InitFailed("{operation}")' in init
    assert "if (!Win_Init())" in egl and "if (!Win_Init())" in wgl
    assert "if (VID_IsVulkanRenderer())\n        return Win_Init();" in wgl

    # The window owns the rendering DC until the context has been deleted.
    assert "wc.style = CS_OWNDC" in init and ".style = CS_OWNDC" in wgl
    assert "ReleaseDC(win.wnd, win.dc)" not in win
    assert "if (win.window_class)" in win


def test_wgl_probe_lifetime_and_failsafe_retry() -> None:
    wgl = _read("src/windows/wgl.c")
    # WGL extension queries and QGL symbol loads share the sentinel check.
    assert wgl.count("wglGetProcAddress(") == 1
    assert "addr > 3 && addr != (uintptr_t)-1" in wgl

    init = wgl[wgl.index("static bool wgl_init("):wgl.index("static void *wgl_get_proc_addr")]
    assert (init.index("wgl_bootstrap(&probe)") < init.index("wgl_setup_gl(cfg, &probe)")
            < init.index("wgl_finish_bootstrap(&probe)") < init.index("wgl_setup_gl(failsafe, &probe)"))
    # Deleting the helper context must leave a successfully bound main context current.
    assert "if (wglGetCurrentContext() == context)" in wgl
    assert wgl.index("wgl_destroy_context(probe->context)") < wgl.index("DestroyWindow(probe->wnd)")
    setup = wgl[wgl.index("static bool wgl_setup_gl("):wgl.index("static const char *wgl_extensions(")]
    assert (setup.index("wglMakeCurrent(win.dc, wgl.context)") < setup.index("fail:")
            < setup.index("wgl_destroy_context(wgl.context)") < setup.index("Win_Shutdown()"))


def test_x11_and_wayland_window_management_contracts() -> None:
    x11_c = _read("src/unix/video/x11.c")
    wl_c = _read("src/unix/video/wayland.c")

    for token in (
        "x11.xrandr_lib",
        "dlclose(x11.xrandr_lib)",
        "_NET_WORKAREA",
        "_NET_CURRENT_DESKTOP",
        "_NET_FRAME_EXTENTS",
        "_NET_WM_STATE_MAXIMIZED_HORZ",
        "_NET_WM_STATE_MAXIMIZED_VERT",
        "_MOTIF_WM_HINTS",
        "XQueryTree(",
        "XTranslateCoordinates(",
        "VID_OuterOriginFromClient(",
        "VID_ConstrainWindowToDisplays(",
        "VID_SortDisplaysPrimaryFirst(",
        "VID_IsDisplayMovePending(",
        "VID_NotifyWindowResize(",
        "VID_NotifyDisplayTopologyChanged(",
        "NotifyGrab",
        "XIconifyWindow(",
        ".minimize = minimize,",
    ):
        assert token in x11_c, f"Missing {token} in src/unix/video/x11.c"

    # Ensure libXrandr is closed AFTER XCloseDisplay, never before.
    close_dpy = x11_c.index("XCloseDisplay(x11.dpy);")
    close_rr = x11_c.index("dlclose(x11.xrandr_lib);")
    assert close_rr > close_dpy, "libXrandr must remain loaded until after XCloseDisplay()"

    for token in (
        "wl_list_insert(wl.outputs.prev",
        "libdecor_frame_set_visibility(",
        "libdecor_frame_set_minimized(",
        "LIBDECOR_WINDOW_STATE_MAXIMIZED",
        "VID_NotifyDisplayTopologyChanged(",
        "VID_NotifyWindowResize(",
        ".minimize = minimize,",
    ):
        assert token in wl_c, f"Missing {token} in src/unix/video/wayland.c"


def test_menus_docs_and_credits_expose_window_controls() -> None:
    q2pro_menu = _read("src/client/ui/q2pro.menu")
    rml_cpp = _read_rmlui_cpp()
    cvars_md = _read("docs/CVARS.md")
    getting_started = _read("docs/GETTING_STARTED.md")
    credits_md = _read("CREDITS.md")

    assert 'toggle "borderless window" r_noborder' in q2pro_menu
    assert 'toggle "center window" r_centerWindow' in q2pro_menu
    assert 'pairs "fullscreen refresh" r_displayRefresh' in q2pro_menu
    assert 'pairs "unfocused fps cap" cl_maxfps_unfocused' in q2pro_menu
    assert '"r_noborder"' in rml_cpp
    assert '"r_centerWindow"' in rml_cpp
    assert '"r_displayRefresh"' in rml_cpp
    assert '"vid_resolution"' in rml_cpp
    assert '"cl_maxfps_unfocused"' in rml_cpp

    assert "`r_noborder`" in cvars_md
    assert "`r_centerWindow`" in cvars_md
    assert "`r_displayRefresh`" in cvars_md
    assert "`cl_maxfps_unfocused`" in cvars_md
    assert "`vid_display`" in cvars_md
    assert "`vid_fullscreen 0` (windowed), `1` (borderless" in getting_started
    assert "decoration-aware window placement" in credits_md


def test_core06_display_ux_vulkan_dpi_linux_and_launcher_contracts() -> None:
    # 1. Display Settings UX: presets gating, Classic & Modern @Hz labels, live hotplug refresh
    presets_h = _read("inc/client/presets.h")
    presets_c = _read("src/client/presets.c")
    ui_h = _read("inc/client/ui.h")
    ui_c = _read("src/client/ui/ui.c")
    menu_c = _read("src/client/ui/menu.c")
    refresh_c = _read("src/client/refresh.c")
    rml_host_c = _read("src/client/ui_rmlui/rml_host.c")
    rml_cpp = _read_rmlui_cpp()

    for tok in (
        "SETTINGS_DEP_WINDOWED",
        "SETTINGS_DEP_EXCLUSIVE_FULLSCREEN",
        "SETTINGS_DEP_RESOLUTION_SELECTABLE",
    ):
        assert tok in presets_h and tok in presets_c and tok in rml_cpp

    assert "UI_OnDisplaysChanged(" in ui_h
    assert "UI_OnDisplaysChanged(" in ui_c
    assert "UI_OnDisplaysChanged(" in refresh_c
    assert "Menu_RefreshDisplays(" in menu_c
    assert "@%dHz" in menu_c
    assert "@%dHz" in rml_host_c
    assert "UI_Modern_OnDisplaysChanged(" in rml_host_c
    assert "MakeEffectivePresetsHost(" in rml_cpp
    assert "ParseExclusiveModeList(" in rml_cpp

    # 2. Vulkan Swapchain Resize Fast-Path
    vk_main = _read("src/rend_vk/vk_main.c")
    for tok in (
        "VK_NativeWindowsEqual(",
        "VK_DestroySwapchainDependents(",
        "VkSwapchainKHR old_swapchain",
        ".oldSwapchain = old_swapchain",
        "vkDestroySwapchainKHR(ctx->device, old_swapchain, NULL)",
        "width < 4 || height < 4",
    ):
        assert tok in vk_main, f"Missing {tok} in src/rend_vk/vk_main.c"

    # 3. Desktop & DPI Ergonomics
    video_h = _read("inc/client/video.h")
    client_main = _read("src/client/main.c")
    win_c = _read("src/windows/client.c")
    wgl_c = _read("src/windows/wgl.c")
    egl_c = _read("src/windows/egl.c")
    sdl_c = _read("src/unix/video/sdl.c")

    for tok in (
        "get_dpi_scale_float",
        "VID_GetDpiScaleFloat(",
        "VID_NormalizeDpiScale(",
        "VID_RoundDpiScale(",
        "VID_ComputeUnfocusedFpsCap(",
        "VID_CenterClientOrigin(",
        "VID_CenterWindowOnDisplay(",
        "r_centerWindow",
    ):
        assert tok in video_h, f"Missing {tok} in inc/client/video.h"

    assert 'Cvar_Get("cl_maxfps_unfocused"' in client_main
    assert "VID_ComputeUnfocusedFpsCap(" in client_main
    assert "DWMWA_USE_IMMERSIVE_DARK_MODE" in win_c
    assert "Win_GetDpiScaleFloat" in win_c
    assert ".get_dpi_scale_float = Win_GetDpiScaleFloat" in wgl_c
    assert ".get_dpi_scale_float = Win_GetDpiScaleFloat" in egl_c
    assert "VID_CenterWindowOnDisplay(" in win_c
    assert "VID_CenterWindowOnDisplay(" in sdl_c
    assert ".get_dpi_scale_float = get_dpi_scale_float" in sdl_c
    assert "VID_GetDpiScaleFloat()" in rml_host_c

    # 4. Native Linux X11 RandR & Wayland Fractional Scaling
    x11_c = _read("src/unix/video/x11.c")
    wl_c = _read("src/unix/video/wayland.c")
    unix_vid_meson = _read("src/unix/video/meson.build")

    for tok in (
        "XRRQueryExtension",
        "XRRSelectInput",
        "XRRUpdateConfiguration",
        "XRRSetCrtcConfig",
        "_NET_WM_FULLSCREEN_MONITORS",
        "x11_rr_restore_mode(",
        "x11_rr_apply_exclusive_mode(",
        "VID_CenterWindowOnDisplay(",
        ".get_dpi_scale_float = get_dpi_scale_float",
    ):
        assert tok in x11_c, f"Missing {tok} in src/unix/video/x11.c"

    assert "fractional-scale-v1.xml" in unix_vid_meson
    assert "viewporter.xml" in unix_vid_meson
    assert "USE_WAYLAND_FRACTIONAL_SCALE" in unix_vid_meson
    for tok in (
        "USE_WAYLAND_FRACTIONAL_SCALE",
        "wp_fractional_scale_manager_v1",
        "wp_viewporter",
        "wp_viewport_set_destination",
        "fractional_scale_120",
        ".get_dpi_scale_float = get_dpi_scale_float",
    ):
        assert tok in wl_c, f"Missing {tok} in src/unix/video/wayland.c"

    # 5. Launcher Per-Game Display Options
    l_settings_h = _read("src/launcher/launcher_settings.hpp")
    l_settings_cpp = _read("src/launcher/launcher_settings.cpp")
    l_launch_cpp = _read("src/launcher/launcher_launch.cpp")
    l_app_cpp = _read("src/launcher/launcher_app.cpp")

    for tok in ("displayMode", "displayIndex", "noborder"):
        assert tok in l_settings_h and tok in l_settings_cpp and tok in l_launch_cpp and tok in l_app_cpp
    assert '"vid_display"' in l_launch_cpp
    assert '"vid_fullscreen"' in l_launch_cpp
    assert '"r_noborder"' in l_launch_cpp
    assert "EnumerateLauncherDisplays(" in l_app_cpp


def test_core07_sleep_inhibit_linux_hints_vulkan_maint1_classic_parity_and_launcher_contracts() -> None:
    # 1. Shared policy & screensaver / focus-loss / display cycling / geometry persistence
    video_h = _read("inc/client/video.h")
    vid_policy_c = _read("src/client/vid_policy.c")
    refresh_c = _read("src/client/refresh.c")
    client_main = _read("src/client/main.c")

    for tok in (
        "set_screensaver_inhibit",
        "set_minimize_on_focus_loss",
        "r_inhibitScreenSaver",
        "r_minimizeOnFocusLoss",
        "VID_ShouldInhibitScreenSaver(",
        "VID_ShouldMinimizeOnFocusLoss(",
        "VID_NextDisplayIndex(",
        "VID_FormatWindowGeometry(",
        "VID_UpdatePowerAndFocusPolicies(",
        "VID_SyncDisplayIndexFromWindow(",
    ):
        assert tok in video_h, f"Missing {tok} in inc/client/video.h"

    for tok in (
        "VID_ShouldInhibitScreenSaver(",
        "VID_ShouldMinimizeOnFocusLoss(",
        "VID_NextDisplayIndex(",
        "VID_FormatWindowGeometry(",
    ):
        assert tok in vid_policy_c, f"Missing {tok} in src/client/vid_policy.c"

    for tok in (
        'Cvar_Get("r_inhibitScreenSaver"',
        'Cvar_Get("r_minimizeOnFocusLoss"',
        'Cmd_AddCommand("vid_nextDisplay"',
        "VID_UpdatePowerAndFocusPolicies(",
        "VID_SyncDisplayIndexFromWindow(",
        "R_OnDisplayTopologyChanged(",
    ):
        assert tok in refresh_c, f"Missing {tok} in src/client/refresh.c"
    assert "VID_UpdatePowerAndFocusPolicies(" in client_main

    # 2. Win32 & SDL3 power/focus/sync integration
    win_c = _read("src/windows/client.c")
    wgl_c = _read("src/windows/wgl.c")
    egl_c = _read("src/windows/egl.c")
    sdl_c = _read("src/unix/video/sdl.c")

    for tok in (
        "SetThreadExecutionState(",
        "ES_DISPLAY_REQUIRED",
        "Win_SetScreenSaverInhibit(",
        "VID_ShouldInhibitScreenSaver(",
        "VID_ShouldMinimizeOnFocusLoss(",
        "VID_SyncDisplayIndexFromWindow(",
    ):
        assert tok in win_c, f"Missing {tok} in src/windows/client.c"
    assert ".set_screensaver_inhibit = Win_SetScreenSaverInhibit" in wgl_c
    assert ".set_screensaver_inhibit = Win_SetScreenSaverInhibit" in egl_c

    for tok in (
        "SDL_DisableScreenSaver(",
        "SDL_EnableScreenSaver(",
        "SDL_HINT_VIDEO_MINIMIZE_ON_FOCUS_LOSS",
        "VID_SyncDisplayIndexFromWindow(",
        ".set_screensaver_inhibit = set_screensaver_inhibit",
        ".set_minimize_on_focus_loss = set_minimize_on_focus_loss",
    ):
        assert tok in sdl_c, f"Missing {tok} in src/unix/video/sdl.c"

    # 3. Linux native Wayland & X11 hints and idle inhibition
    unix_vid_meson = _read("src/unix/video/meson.build")
    wl_c = _read("src/unix/video/wayland.c")
    x11_c = _read("src/unix/video/x11.c")

    for tok in (
        "USE_WAYLAND_IDLE_INHIBIT",
        "USE_WAYLAND_TEARING_CONTROL",
        "USE_WAYLAND_CONTENT_TYPE",
    ):
        assert tok in unix_vid_meson and tok in wl_c, f"Missing {tok} in Wayland build/source"
    for tok in (
        "zwp_idle_inhibit_manager_v1",
        "wp_tearing_control_manager_v1",
        "WP_TEARING_CONTROL_V1_PRESENTATION_HINT_ASYNC",
        "wp_content_type_manager_v1",
        "WP_CONTENT_TYPE_V1_TYPE_GAME",
        ".set_screensaver_inhibit = set_screensaver_inhibit",
    ):
        assert tok in wl_c, f"Missing {tok} in src/unix/video/wayland.c"

    for tok in (
        "_NET_WM_BYPASS_COMPOSITOR",
        "libXss.so.1",
        "XScreenSaverSuspend",
        "XResetScreenSaver(",
        "VID_ShouldMinimizeOnFocusLoss(",
        "VID_SyncDisplayIndexFromWindow(",
        ".set_screensaver_inhibit = set_screensaver_inhibit",
    ):
        assert tok in x11_c, f"Missing {tok} in src/unix/video/x11.c"

    # 4. Vulkan swapchain_maintenance1, present_wait, and cross-monitor HDR re-evaluation
    vk_h = _read("src/rend_vk/vk_local.h")
    vk_main = _read("src/rend_vk/vk_main.c")
    rend_h = _read("inc/renderer/renderer_backend.h")
    rend_c = _read("src/renderer/renderer.c")

    assert "OnDisplayTopologyChanged" in rend_h and "R_OnDisplayTopologyChanged(" in rend_c
    for tok in (
        "VK_EXT_SWAPCHAIN_MAINTENANCE_1_EXTENSION_NAME",
        "VK_EXT_SURFACE_MAINTENANCE_1_EXTENSION_NAME",
        "VK_KHR_PRESENT_WAIT_EXTENSION_NAME",
        "VK_KHR_PRESENT_ID_EXTENSION_NAME",
        "r_vk_present_wait",
        "VkSwapchainPresentModeInfoEXT",
        "VK_R_OnDisplayTopologyChanged",
    ):
        assert tok in vk_main, f"Missing {tok} in src/rend_vk/vk_main.c"
    assert "swapchain_maintenance1_supported" in vk_h and "present_wait_supported" in vk_h

    # 5. Classic UI parity (grayed dependencies + 15s Keep-or-Revert overlay) & Modern rows
    q2pro_menu = _read("src/client/ui/q2pro.menu")
    menu_c = _read("src/client/ui/menu.c")
    ui_c = _read("src/client/ui/ui.c")
    rml_cpp = _read_rmlui_cpp()
    cvars_md = _read("docs/CVARS.md")

    assert 'toggle "keep screen awake" r_inhibitScreenSaver' in q2pro_menu
    assert 'pairs "focus minimize" r_minimizeOnFocusLoss' in q2pro_menu
    assert "Menu_UpdateDisplayDependencies(" in menu_c
    assert "ClassicDisplay_CaptureSnapshot(" in menu_c
    assert "UI_DrawClassicDisplayConfirm(" in ui_c
    assert '"r_inhibitScreenSaver"' in rml_cpp
    assert '"r_minimizeOnFocusLoss"' in rml_cpp
    assert '"r_vk_present_wait"' in rml_cpp
    for tok in ("`r_inhibitScreenSaver`", "`r_minimizeOnFocusLoss`", "`r_vk_present_wait`"):
        assert tok in cvars_md, f"Missing {tok} in docs/CVARS.md"

    # 6. Launcher hotplug, DPI/HDR labels, and renderer/resolution/centerWindow overrides
    l_settings_h = _read("src/launcher/launcher_settings.hpp")
    l_settings_cpp = _read("src/launcher/launcher_settings.cpp")
    l_launch_cpp = _read("src/launcher/launcher_launch.cpp")
    l_app_cpp = _read("src/launcher/launcher_app.cpp")

    for tok in ("renderer", "resolution", "centerWindow"):
        assert tok in l_settings_h and tok in l_settings_cpp and tok in l_launch_cpp and tok in l_app_cpp
    for tok in ('"r_renderer"', '"vid_geometry"', '"r_centerWindow"'):
        assert tok in l_launch_cpp, f"Missing {tok} in src/launcher/launcher_launch.cpp"
    for tok in (
        "SDL_EVENT_DISPLAY_ADDED",
        "SDL_EVENT_DISPLAY_REMOVED",
        "SDL_GetDisplayContentScale(",
        "SDL_PROP_DISPLAY_HDR_ENABLED_BOOLEAN",
    ):
        assert tok in l_app_cpp, f"Missing {tok} in src/launcher/launcher_app.cpp"


def test_core08_hdr_power_occlusion_flash_fse_and_launcher_contracts() -> None:
    # 1. Shared video contracts: HDR/paper-white auto-sync, occlusion, flash, prevDisplay, center, maximized, F11, safe recovery
    video_h = _read("inc/client/video.h")
    refresh_c = _read("src/client/refresh.c")
    keys_c = _read("src/client/keys.c")
    client_main = _read("src/client/main.c")
    screen_c = _read("src/client/screen.c")

    for tok in (
        "hdr_supported",
        "hdr_enabled",
        "sdr_white_nits",
        "hdr_headroom",
        "flash_window",
        "center_window",
        "set_maximized",
        "is_maximized",
        "get_window_hdr_state",
        "VID_PrevDisplayIndex(",
        "VID_ShouldEnableHdrOutput(",
        "VID_ResolvePaperWhiteNits(",
        "VID_ShouldThrottleOccluded(",
        "VID_FlashWindow(",
        "VID_GetActiveDisplayHdrState(",
        "VID_GetEffectivePaperWhiteNits(",
    ):
        assert tok in video_h, f"Missing {tok} in inc/client/video.h"

    for tok in (
        'Cvar_Get("cl_flashWindow"',
        'Cvar_Get("vid_maximized"',
        'Cmd_AddCommand("vid_prevDisplay"',
        'Cmd_AddCommand("vid_center"',
        "VID_SyncMaximizedState(",
        "VID_NotifyWindowOccluded(",
        "VID_FlashWindow(",
        "VID_GetActiveDisplayHdrState(",
        "VID_GetEffectivePaperWhiteNits(",
        "retrying with safe primary windowed defaults",
    ):
        assert tok in refresh_c, f"Missing {tok} in src/client/refresh.c"

    assert "K_F11" in keys_c and "VID_ToggleFullscreen" in keys_c
    assert "VID_ShouldThrottleOccluded(" in client_main
    assert "VID_FlashWindow(false)" in screen_c

    # 2. Win32 DISPLAYCONFIG HDR, WM_POWERBROADCAST, FlashWindowEx, center/maximize hooks
    win_c = _read("src/windows/client.c")
    wgl_c = _read("src/windows/wgl.c")
    egl_c = _read("src/windows/egl.c")
    for tok in (
        "DISPLAYCONFIG_DEVICE_INFO_GET_ADVANCED_COLOR_INFO",
        "DISPLAYCONFIG_DEVICE_INFO_GET_SDR_WHITE_LEVEL",
        "WM_POWERBROADCAST",
        "PBT_APMSUSPEND",
        "PBT_APMRESUMEAUTOMATIC",
        "FlashWindowEx(",
        "Win_FlashWindow(",
        "Win_CenterWindow(",
        "Win_SetMaximized(",
        "Win_IsMaximized(",
        "Win_GetWindowHdrState(",
    ):
        assert tok in win_c, f"Missing {tok} in src/windows/client.c"
    for drv_name, drv_src in (("wgl.c", wgl_c), ("egl.c", egl_c)):
        for tok in (
            ".flash_window = Win_FlashWindow",
            ".center_window = Win_CenterWindow",
            ".set_maximized = Win_SetMaximized",
            ".is_maximized = Win_IsMaximized",
            ".get_window_hdr_state = Win_GetWindowHdrState",
        ):
            assert tok in drv_src, f"Missing {tok} in src/windows/{drv_name}"

    # 3. SDL3 HDR state, occlusion, flash, center/maximize hooks
    sdl_c = _read("src/unix/video/sdl.c")
    for tok in (
        "SDL_PROP_DISPLAY_HDR_ENABLED_BOOLEAN",
        "SDL_PROP_WINDOW_HDR_ENABLED_BOOLEAN",
        "SDL_PROP_WINDOW_SDR_WHITE_LEVEL_FLOAT",
        "SDL_PROP_WINDOW_HDR_HEADROOM_FLOAT",
        "SDL_EVENT_WINDOW_HDR_STATE_CHANGED",
        "SDL_FlashWindow(",
        "VID_NotifyWindowOccluded(",
        "VID_SyncMaximizedState(",
        ".flash_window = flash_window",
        ".center_window = center_window",
        ".set_maximized = set_maximized",
        ".is_maximized = is_maximized",
        ".get_window_hdr_state = get_window_hdr_state",
    ):
        assert tok in sdl_c, f"Missing {tok} in src/unix/video/sdl.c"

    # 4. Native Linux X11 (_NET_WM_MOVERESIZE, VisibilityNotify, DEMANDS_ATTENTION) & Wayland (xdg_activation_v1, v6 preferred_buffer_scale)
    x11_c = _read("src/unix/video/x11.c")
    wl_c = _read("src/unix/video/wayland.c")
    unix_vid_meson = _read("src/unix/video/meson.build")
    for tok in (
        "_NET_WM_STATE_DEMANDS_ATTENTION",
        "_NET_WM_MOVERESIZE",
        "VisibilityChangeMask",
        "VisibilityNotify",
        "VID_NotifyWindowOccluded(",
        "VID_SyncMaximizedState(",
        ".flash_window = flash_window",
        ".center_window = center_window",
        ".set_maximized = set_maximized",
        ".is_maximized = is_maximized",
    ):
        assert tok in x11_c, f"Missing {tok} in src/unix/video/x11.c"

    assert "USE_WAYLAND_XDG_ACTIVATION" in unix_vid_meson and "USE_WAYLAND_XDG_ACTIVATION" in wl_c
    for tok in (
        "xdg_activation_v1",
        "WL_SURFACE_PREFERRED_BUFFER_SCALE_SINCE_VERSION",
        "preferred_buffer_scale",
        "VID_SyncMaximizedState(",
        ".flash_window = flash_window",
        ".set_maximized = set_maximized",
        ".is_maximized = is_maximized",
    ):
        assert tok in wl_c, f"Missing {tok} in src/unix/video/wayland.c"

    # 5. Vulkan VK_EXT_full_screen_exclusive + HDR Auto-Sync in GL & Vulkan
    vk_h = _read("src/rend_vk/vk_local.h")
    vk_main = _read("src/rend_vk/vk_main.c")
    vk_pp = _read("src/rend_vk/vk_postprocess.c")
    gl_main = _read("src/refresh/main.c")
    for tok in (
        "VK_EXT_FULL_SCREEN_EXCLUSIVE_EXTENSION_NAME",
        "VkSurfaceFullScreenExclusiveWin32InfoEXT",
        "VkSurfaceFullScreenExclusiveInfoEXT",
        "VK_ERROR_FULL_SCREEN_EXCLUSIVE_MODE_LOST_EXT",
        "r_vk_exclusive_fullscreen",
        "VID_GetActiveDisplayHdrState(",
        "VID_ShouldEnableHdrOutput(",
        "VID_GetEffectivePaperWhiteNits(",
    ):
        assert tok in vk_main, f"Missing {tok} in src/rend_vk/vk_main.c"
    assert "full_screen_exclusive_supported" in vk_h and "full_screen_exclusive_active" in vk_h
    assert "VID_GetEffectivePaperWhiteNits(" in vk_pp
    assert "VID_GetEffectivePaperWhiteNits(" in gl_main

    # 6. Classic UI, Modern UI, Launcher & CVARS.md
    menu_c = _read("src/client/ui/menu.c")
    q2pro_menu = _read("src/client/ui/q2pro.menu")
    rml_host_c = _read("src/client/ui_rmlui/rml_host.c")
    rml_cpp = _read_rmlui_cpp()
    l_settings_h = _read("src/launcher/launcher_settings.hpp")
    l_launch_cpp = _read("src/launcher/launcher_launch.cpp")
    l_app_cpp = _read("src/launcher/launcher_app.cpp")
    cvars_md = _read("docs/CVARS.md")

    assert " [HDR]" in menu_c and " [HDR]" in rml_host_c
    assert 'toggle "flash taskbar" cl_flashWindow' in q2pro_menu
    assert '"cl_flashWindow"' in rml_cpp
    assert '"r_vk_exclusive_fullscreen"' in rml_cpp
    assert '"HDR (Auto OS)"' in rml_cpp
    assert '"r_hdrOutputPaperWhite"' in rml_cpp
    assert "int hdr = -1;" in l_settings_h
    assert '"r_hdrDisplay"' in l_launch_cpp and "DisplayHdrName(" in l_launch_cpp
    assert "Reset display overrides" in l_app_cpp and '"HDR Auto"' in l_app_cpp
    for tok in ("`cl_flashWindow`", "`vid_maximized`", "`r_vk_exclusive_fullscreen`", "`r_hdrOutputPaperWhite`"):
        assert tok in cvars_md, f"Missing {tok} in docs/CVARS.md"
