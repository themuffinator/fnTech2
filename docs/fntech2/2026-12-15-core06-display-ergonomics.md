# CORE-06 Qualification Record: Display Settings UX, Vulkan Swapchain Resize Fast-Path, Desktop/DPI Ergonomics, Native Linux Parity & Launcher Display Options

> **Date:** 15 December 2026
> **Roadmap Task Closed:** `CORE-06` ([`docs/fntech2/roadmap/foundation.md`](roadmap/foundation.md))
> **Verdict:** **PASS** — `PROF` (4 / 4) and `CORE` (6 / 6) are now **100% closed** across Windows x64, Windows x86 (`-Dwerror=true`), and WSL2 Linux x64 (X11 + Wayland + Vulkan).

## Scope Implemented

1. **Display Settings UX ([`inc/client/presets.h`](../../inc/client/presets.h), [`src/client/presets.c`](../../src/client/presets.c), [`src/client/ui/menu.c`](../../src/client/ui/menu.c), [`src/client/ui/ui.c`](../../src/client/ui/ui.c), [`src/client/ui_rmlui/rml_host.c`](../../src/client/ui_rmlui/rml_host.c), [`src/client/ui_rmlui/rml_runtime.cpp`](../../src/client/ui_rmlui/rml_runtime.cpp), [`src/client/ui_rmlui/assets/base.rcss`](../../src/client/ui_rmlui/assets/base.rcss)):**
   - Added a first-class **Resolution** selector (`vid_resolution`) in Modern RmlUi Tab 1 (Display Settings): cycles curated `vid_geometry` presets (preserving custom active geometries) in Windowed mode, enumerated 1-based `vid_modelist` entries (`ParseExclusiveModeList`) in Exclusive Fullscreen, and displays a context-disabled `Native Desktop` value in Borderless Fullscreen.
   - Added per-monitor refresh rate (`@<Hz>`) formatting to both Classic `DisplayDevice_Push` and Modern `Host_EnumDisplays` (stripping the Win32 `\\.\` device prefix and widening `.setting-val` so labels render unclipped).
   - Wired live display hotplug UI updates: `VID_NotifyDisplayTopologyChanged()` (`src/client/refresh.c`) -> `UI_OnDisplaysChanged()` (`src/client/ui/ui.c`) -> Classic `Menu_RefreshDisplays()` and Modern `UI_Modern_OnDisplaysChanged()` -> `RmlBridge_RefreshDisplays()` -> `RmlRuntime::RefreshDisplays()`.
   - Added context-sensitive `SETTINGS_DEP_WINDOWED` (`r_noborder`, `r_centerWindow`), `SETTINGS_DEP_EXCLUSIVE_FULLSCREEN` (`r_displayRefresh`), and `SETTINGS_DEP_RESOLUTION_SELECTABLE` (`vid_resolution`), evaluated against staged transactions (`MakeEffectivePresetsHost`) so switching Display Mode updates dependent row availability immediately before Apply.

2. **Vulkan Swapchain Resize Fast-Path ([`src/rend_vk/vk_main.c`](../../src/rend_vk/vk_main.c)):**
   - Added `VK_NativeWindowsEqual` comparing Win32, X11, Wayland, and SDL native window handles so `VK_R_ModeChanged` retains the live `VkSurfaceKHR` whenever the underlying OS window handle is unchanged.
   - Split `VK_DestroySwapchainDependents` from `VK_DestroySwapchain` so `VK_RecreateSwapchain` hands the previous `VkSwapchainKHR` into `VK_CreateSwapchain(..., old_swapchain)` via `VkSwapchainCreateInfoKHR::oldSwapchain` and retires it cleanly after creation or on any error path.
   - Guarded `< 4` minimized swapchain extents cleanly in both `VK_R_ModeChanged` and `VK_RecreateSwapchain`.

3. **Desktop & DPI Ergonomics ([`inc/client/video.h`](../../inc/client/video.h), [`src/client/vid_policy.c`](../../src/client/vid_policy.c), [`src/client/refresh.c`](../../src/client/refresh.c), [`src/client/main.c`](../../src/client/main.c), [`src/windows/client.c`](../../src/windows/client.c), [`src/unix/video/sdl.c`](../../src/unix/video/sdl.c), [`docs/CVARS.md`](../CVARS.md)):**
   - Added `r_centerWindow` (`VID_CenterClientOrigin`, `VID_CenterWindowOnDisplay`) for decoration-aware client centering inside the target monitor's usable work area across Win32, SDL3, and X11.
   - Applied Win32 immersive dark title bar (`DWMWA_USE_IMMERSIVE_DARK_MODE = 20`, with Windows 10 `19` fallback) via dynamic `dwmapi.dll` lookup for windowed client windows.
   - Added fractional float DPI scaling (`get_dpi_scale_float`, `VID_GetDpiScaleFloat`, `VID_NormalizeDpiScale`, `VID_RoundDpiScale`) across Win32, SDL3, X11, and Wayland, wired into RmlUi `Host_DpiScale()` for crisp `dp_ratio` scaling on 125%/150% displays.
   - Added configurable unfocused frame cap (`cl_maxfps_unfocused`, `VID_ComputeUnfocusedFpsCap`) preserving `10` fps minimized defaults and full-rate streaming (`0`), exposed in both Classic (`q2pro.menu`) and Modern Display Settings.

4. **Native Linux X11 & Wayland Parity ([`src/unix/video/x11.c`](../../src/unix/video/x11.c), [`src/unix/video/wayland.c`](../../src/unix/video/wayland.c), [`src/unix/video/meson.build`](../../src/unix/video/meson.build)):**
   - **Native X11:** Extended the dynamic `libXrandr.so.2` loader with RandR 1.2/1.3/1.5 mode enumeration (`get_mode_list`), exclusive CRTC mode switching with desktop-refresh preservation and clean restore on exit/minimize/single-monitor `FocusOut`/shutdown, `RRScreenChangeNotify`/`RROutputChangeNotify` hotplug subscription into `VID_NotifyDisplayTopologyChanged()`, `_NET_WM_FULLSCREEN_MONITORS`, `r_centerWindow`, and fractional `get_dpi_scale_float`.
   - **Native Wayland:** Added conditional `fractional-scale-v1.xml` + `viewporter.xml` codegen in `src/unix/video/meson.build` (`USE_WAYLAND_FRACTIONAL_SCALE`), binding `wp_fractional_scale_manager_v1` and `wp_viewporter` in `src/unix/video/wayland.c` with `wl_get_buffer_size` and fractional `get_dpi_scale_float`.

5. **Launcher Per-Game Display Options ([`src/launcher/launcher_settings.hpp`](../../src/launcher/launcher_settings.hpp), [`src/launcher/launcher_settings.cpp`](../../src/launcher/launcher_settings.cpp), [`src/launcher/launcher_launch.hpp`](../../src/launcher/launcher_launch.hpp), [`src/launcher/launcher_launch.cpp`](../../src/launcher/launcher_launch.cpp), [`src/launcher/launcher_app.hpp`](../../src/launcher/launcher_app.hpp), [`src/launcher/launcher_app.cpp`](../../src/launcher/launcher_app.cpp)):**
   - Added per-installation and per-mod-preset `displayMode` (`vid_fullscreen`), `displayIndex` (`vid_display`), and `noborder` (`r_noborder`) overrides with live SDL3 monitor enumeration (`EnumerateLauncherDisplays`), 3-column Edit dialog controls, live launch-command preview, and bounds-validated JSON round-trip persistence.

## Verification Evidence

### Automated Builds & Unit Tests

| Target | Toolchain / Flags | Result |
| --- | --- | --- |
| Windows x64 (`meson/build/win64-dev`) | MSVC 19.50 (`-Dwerror=true`) | `fntech2.exe`, `fntech2-launcher.exe`, `presets_tests` (PASS), `window_management_tests` (PASS), `core_features_tests` (PASS), `launcher_core_tests` (PASS), `rmlui_core_tests` (PASS) |
| Windows x86 (`meson/build/win32-dev`) | MSVC 19.44 (`-Dwerror=true`) | `fntech2.exe`, `presets_tests` (PASS), `window_management_tests` (PASS), `rmlui_core_tests` (PASS) |
| WSL2 Linux x64 (`meson/build/linux64-dev` + `/tmp/core06-linux64`) | GCC 13.3.0 (`USE_X11=1`, `USE_WAYLAND=1`, `USE_WAYLAND_FRACTIONAL_SCALE=1`, `USE_VULKAN=1`) | Zero warnings under `-Werror` on all modified C units (`x11.c`, `wayland.c`, `vk_main.c`, `vid_policy.c`, `refresh.c`, `main.c`, `presets.c`); `presets_tests` (PASS), `window_management_tests` (PASS), full `fntech2` client linked cleanly |
| Python Source & Docs Contract Suites | `pytest` | `window_management_source_tests.py` (6/6 PASS), `roadmap_contract_tests.py` (PASS), `docs_links_tests.py` (PASS), `generate_docs_tests.py` (PASS) |

### Live Runtime Probes & Visual Verification (`Win64` & `Win32`)

All live probes ran windowed (`+set vid_fullscreen 0`) with isolated `+set homedir`, zero errors, and `rc=0`:

- **`win64_modern_display_gl` (`fntech2.exe`, `q2re`, `win32wgl` OpenGL, `1280x720`, `r_centerWindow 1`, `cl_maxfps_unfocused 30`):** Confirmed unclipped `1: DISPLAY1 (2560x1440@240Hz)`, `Resolution: 1280x720`, `Center Window: On (Centered)`, context-disabled `Fullscreen Refresh`, and `Unfocused Frame Cap: 30 FPS` (`core06_modern_display_gl.png`, `93,156 B`).
- **`win64_classic_video_gl` (`fntech2.exe`, `q2re`, `win32wgl` OpenGL, Classic UI):** Confirmed Classic Video Setup displays `monitor 1: 2560x1440@240Hz*`, `center window yes`, `fullscreen refresh Auto`, and `unfocused fps cap 30 FPS` (`core06_classic_video.png`, `22,242 B`).
- **`win64_modern_display_sdl` (`fntech2.exe`, `q2re`, SDL 3.4.22 OpenGL, `vid_restart fast` `1280x720 -> 1152x648`):** Confirmed seamless window reuse (`vid_restart fast: reused existing window`) and live Resolution update to `1152x648` (`core06_modern_display_sdl.png`, `80,454 B`).
- **`win64_modern_display_vk` (`fntech2.exe`, `q2re`, `win32wgl` Vulkan on NVIDIA RTX 4060):** Cold pass (`1280x720 -> 1152x648`, `core06_modern_display_vk.png`, `80,524 B`) and warm pass (`1152x648 -> 1280x720` in `3,913 ms`, `core06_modern_display_vk_warm.png`, `92,949 B`) both exercised `vid_restart fast` with surface-retained `oldSwapchain` swapchain recreation cleanly and rendered pixel-identical Display Settings parity with OpenGL.
- **`win32_q2_modern_gl` (`fntech2.exe` x86, classic `q2`, `win32wgl` OpenGL, `vid_restart fast` `1280x720 -> 1152x648`):** Confirmed 32-bit retail `q2` parity (`core06_win32_q2_gl.png`, `80,602 B`).
- **`launcher_edit_dialog` (`fntech2-launcher.exe --preview edit --screenshot`, `1280x980`):** Confirmed per-game Display Mode (`Windowed`), enumerated Monitor (`1: Generic PnP Monitor`), Window Frame (`Borderless window`), and live launch-command preview (`core06_launcher_edit.png`, `152,163 B`).
