from __future__ import annotations

from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]


def _read(rel: str) -> str:
    return (ROOT / rel).read_text(encoding="utf-8")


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
    rml_cpp = _read("src/client/ui_rmlui/rml_runtime.cpp")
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
    rml_cpp = _read("src/client/ui_rmlui/rml_runtime.cpp")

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
    rml_cpp = _read("src/client/ui_rmlui/rml_runtime.cpp")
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
