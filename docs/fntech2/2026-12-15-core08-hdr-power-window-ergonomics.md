# CORE-08: OS-Accurate HDR Auto-Sync, Power/Occlusion Hygiene, Window Ergonomics, Vulkan FSE & Launcher Card Badges

- **Date:** 2026-12-15
- **Roadmap task closed:** `CORE-08`
- **Verdict:** `PASS`
- **Branch / Worktree:** `feat/core06-display-ergonomics` (extension building on `CORE-07` commit `80ad55ac`)

## Scope

Implemented and verified six follow-up HDR, power-management, occlusion, window-interaction, Vulkan/Wayland presentation, and launcher ergonomics improvements across Windows x64, Windows x86, and WSL2 Linux x64:

1. **OS-Accurate HDR Capability & Paper-White Auto-Sync (`DISPLAYCONFIG` + SDL3 HDR State):**
   - Extended `vid_display_info_t` (`hdr_supported`, `hdr_enabled`, `sdr_white_nits`, `hdr_headroom`) and `vid_driver_t` (`.get_window_hdr_state`) in `inc/client/video.h`, with pure policy helpers `VID_ShouldEnableHdrOutput()` and `VID_ResolvePaperWhiteNits()` in `src/client/vid_policy.c`.
   - Win32 (`src/windows/client.c`, `wgl.c`, `egl.c`): dynamically loads `QueryDisplayConfig` / `DisplayConfigGetDeviceInfo` to query per-monitor `DISPLAYCONFIG_DEVICE_INFO_GET_ADVANCED_COLOR_INFO` and `DISPLAYCONFIG_DEVICE_INFO_GET_SDR_WHITE_LEVEL` (preserving legacy Windows compatibility without hard link imports).
   - SDL3 (`src/unix/video/sdl.c`): reads `SDL_PROP_DISPLAY_HDR_ENABLED_BOOLEAN`, `SDL_PROP_WINDOW_HDR_ENABLED_BOOLEAN`, `SDL_PROP_WINDOW_SDR_WHITE_LEVEL_FLOAT`, and `SDL_PROP_WINDOW_HDR_HEADROOM_FLOAT`, and triggers `VID_NotifyDisplayTopologyChanged()` on `SDL_EVENT_WINDOW_HDR_STATE_CHANGED`.
   - Added `r_hdrDisplay 2` (`Auto` — follows the active monitor's OS HDR state across drags) and `r_hdrOutputPaperWhite 0` (`Auto` — syncs with the OS SDR brightness slider, clamped to `[80, 500]` nits with `200` nit fallback) across both Vulkan (`src/rend_vk/vk_main.c`, `vk_postprocess.c`) and OpenGL (`src/refresh/main.c`), plus `[HDR]` badges in `vid_displays`, Classic `DisplayDevice_Push`, and Modern `Host_EnumDisplays`.
2. **Win32 Suspend/Resume Power Hygiene & Display-Safe Startup Recovery:**
   - Handled `WM_POWERBROADCAST` (`PBT_APMSUSPEND`, `PBT_APMRESUMEAUTOMATIC`, `PBT_APMRESUMESUSPEND`) in `src/windows/client.c` to release display-sleep inhibition / focus state on suspend and refresh display topology cleanly on resume.
   - Added one-shot display-safe startup recovery in `CL_InitRefresh()` (`src/client/refresh.c`): if initial video driver/mode initialization fails with non-default fullscreen/monitor/refresh/geometry settings, retries once in safe primary windowed mode (`vid_fullscreen 0`, `vid_display 0`, `r_displayRefresh 0`, `vid_geometry VID_GEOMETRY`, `vid_maximized 0`) before failing fatally.
3. **Window-Interaction Parity (`_NET_WM_MOVERESIZE`, `vid_prevDisplay`, `vid_center`, `F11`, `vid_maximized`):**
   - Native X11 (`src/unix/video/x11.c`): added `_NET_WM_MOVERESIZE` (direction `8`) for native Alt+Left-drag borderless window movement matching Win32/SDL3/Wayland.
   - Added `vid_prevDisplay` (`VID_PrevDisplayIndex()`), `vid_center` (`vid->center_window`), unbound `F11` fullscreen toggle in `src/client/keys.c` alongside `Alt+Enter`, and `vid_maximized` persistence across startup and `vid_restart fast` (`VID_SyncMaximizedState`, `set_maximized`, `is_maximized`) across Win32, SDL3, X11, and Wayland.
4. **Taskbar Attention Flashing (`VID_FlashWindow`) & Windowed Occlusion Throttling:**
   - Added `VID_FlashWindow(bool urgent)` gated by `cl_flashWindow` (`"1"`, archive) across Win32 (`FlashWindowEx`), SDL3 (`SDL_FlashWindow`), X11 (`_NET_WM_STATE_DEMANDS_ATTENTION`), and Wayland (`USE_WAYLAND_XDG_ACTIVATION` / `xdg_activation_v1`), firing in `SCR_EndLoadingPlaque()` when map loading finishes while unfocused.
   - Added windowed occlusion tracking (`VID_NotifyWindowOccluded` + `VID_ShouldThrottleOccluded` -> 10 FPS when fully occluded while unfocused) via SDL3 `SDL_EVENT_WINDOW_OCCLUDED` / `EXPOSED` and X11 `VisibilityChangeMask` / `VisibilityNotify`.
5. **Vulkan Win32 `VK_EXT_full_screen_exclusive` & Wayland v6 `preferred_buffer_scale`:**
   - Enabled opt-in Win32 `VK_EXT_full_screen_exclusive` (`r_vk_exclusive_fullscreen` default `"0"` keeping modern DXGI flip-model safe; `"1"` chains `VkSurfaceFullScreenExclusiveWin32InfoEXT` + `VkSurfaceFullScreenExclusiveInfoEXT` in `VID_MODE_EXCLUSIVE`, acquires/releases cleanly, recovers from `VK_ERROR_FULL_SCREEN_EXCLUSIVE_MODE_LOST_EXT`, and reports `fse=<supported>/<active>` in `gfxinfo`).
   - Bound Wayland `wl_compositor` up to v6 with `#ifdef WL_SURFACE_PREFERRED_BUFFER_SCALE_SINCE_VERSION` (`preferred_buffer_scale` integer HiDPI fallback whenever `wp_fractional_scale_v1` is absent).
6. **Launcher Quick-Card Override Badges, Reset Button & HDR Override:**
   - Added validated per-install / per-mod-preset `hdr` override (`-1` engine default, `0` Off (SDR), `1` Force HDR, `2` Auto (OS HDR) -> `+set r_hdrDisplay <0|1|2>`) across `launcher_settings.{hpp,cpp}`, `launcher_launch.{hpp,cpp}`, and `launcher_app.{hpp,cpp}`.
   - Added compact override pills on Launcher game cards (`DrawRow()`: renderer, display mode, target monitor, and HDR status), a one-click **Reset display overrides** button in `DrawEditDialog()`, and a clean 4-column `Renderer, window size, centering, and HDR` row with live Launch Command preview.

## Automated Build & Test Evidence

- **Windows x64 (`meson/build/win64-dev`, MSVC 19.50, `-Dwerror=true`):**
  - `fntech2.exe`, `fntech2-launcher.exe`, `presets_tests`, `window_management_tests`, `core_features_tests`, `renderer_tests`, `launcher_core_tests`, `rmlui_core_tests`: **6 / 6 PASS**.
- **Windows x86 (`meson/build/win32-dev`, MSVC 19.44, `-Dwerror=true`):**
  - `fntech2.exe`, `presets_tests`, `window_management_tests`, `rmlui_core_tests`: **3 / 3 PASS**.
- **WSL2 Linux x64 (`/tmp/core08-linux64`, Ubuntu 24.04 GCC 13.3.0, `wayland-protocols 1.45`):**
  - Confirmed `USE_X11=1`, `USE_WAYLAND=1`, `USE_WAYLAND_FRACTIONAL_SCALE=1`, `USE_WAYLAND_IDLE_INHIBIT=1`, `USE_WAYLAND_TEARING_CONTROL=1`, `USE_WAYLAND_CONTENT_TYPE=1`, `USE_WAYLAND_XDG_ACTIVATION=1`, `USE_VULKAN=1`.
  - Built all **1012 / 1012** targets cleanly (`fntech2`, `presets_tests`, `window_management_tests`), passed **2 / 2** Linux unit suites, and verified all **13 / 13** modified C files cleanly under explicit GCC 13 `-Werror`.
- **Python Contract & Doc Suites:**
  - `tests/window_management_source_tests.py` (8 / 8), `tests/roadmap_contract_tests.py`, `tests/docs_links_tests.py`, `tests/generate_docs_tests.py`: **ALL PASS**.

## Live Windowed Runtime & Hardware Verification

All engine probes ran strictly windowed (`+set vid_fullscreen 0`) with isolated `.tmp/core08-verify/` homedirs and engine `screenshotpng` captures:

- **Win64 Vulkan (`q2re`, NVIDIA GeForce RTX 4060 Laptop GPU, `exit=0`):**
  - `gfxinfo` confirmed `Swapchain: 1280x720 format=44 color_space=0 present_mode=2 ... (maint1=1 compat_modes=3 present_wait=1/0 fse=1/0)` (`VK_EXT_full_screen_exclusive` detected and safely off by default).
  - `vid_displays` reported `Detected 1 display(s) (active vid_display=0, dpi=1.50x, sleep_inhibit=1, focus_minimize=auto, hdr=off): [0] \\.\DISPLAY1 (primary): bounds=2560x1440@240Hz+0+0 work=2560x1368+0+0`.
  - Live `+r_hdrDisplay 2` + `+r_hdrOutputPaperWhite 0` confirmed `OutputHDR: requested=2 effective=sdr (... paper_white=200 ...)` — Auto HDR accurately respected the SDR monitor's OS state and paper-white auto-resolved cleanly.
  - `vid_prevDisplay`, `vid_center`, and Modern Display Settings capture (`core08_modern_display_vk.png`, `91,981` bytes) succeeded cleanly.
- **Win64 OpenGL Classic Video Menu (`q2re`, `exit=0`):**
  - `vid_displays` reported `hdr=off`, `vid_center` ran cleanly, and `core08_classic_video.png` (`22,936` bytes) verified the new `flash taskbar` row alongside dimmed `fullscreen refresh`.
- **Win64 SDL3 (`q2re`, SDL `3.4.22`, `exit=0`):**
  - `vid_displays` reported `Detected 1 display(s) (active vid_display=0, dpi=1.50x, sleep_inhibit=1, focus_minimize=auto, hdr=off): [0] Generic PnP Monitor (primary): bounds=2560x1440@240Hz+0+0 work=2560x1368+0+0` and `vid_center` exited cleanly.
- **Win32 x86 Classic Quake II (`q2`, `exit=0`):**
  - Verified `vid_displays` (`hdr=off`), `vid_prevDisplay`, and `vid_center` cleanly on 32-bit x86 retail `gamex86.dll`.
- **Launcher Game Cards & Edit Dialog (`fntech2-launcher.exe`, `exit=0`):**
  - `core08_launcher_cards.png` (`83,176` bytes) verified compact override pills (`Vulkan`, `Windowed`, `Display 1`, `HDR Auto`) on the Quake II Rerelease card.
  - `core08_launcher_edit.png` (`145,465` bytes) verified the **Reset display overrides** button, the 4-column `Renderer, window size, centering, and HDR` row (`Vulkan` | `1920x1080` | `Center on screen` | `Auto (OS HDR)`), and live Launch Command preview emitting `+set r_hdrDisplay 2`.
