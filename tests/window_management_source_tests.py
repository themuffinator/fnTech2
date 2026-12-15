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
    assert 'pairs "fullscreen refresh" r_displayRefresh' in q2pro_menu
    assert '"r_noborder"' in rml_cpp
    assert '"r_displayRefresh"' in rml_cpp

    assert "`r_noborder`" in cvars_md
    assert "`r_displayRefresh`" in cvars_md
    assert "`vid_display`" in cvars_md
    assert "`vid_fullscreen 0` (windowed), `1` (borderless" in getting_started
    assert "decoration-aware window placement" in credits_md
