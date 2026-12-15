# CORE-07: Display Polish, Power/Focus Hygiene, Linux Presentation Hints, Vulkan `maint1` & Classic/Launcher Parity

- **Date:** 2026-12-15
- **Roadmap task closed:** `CORE-07`
- **Verdict:** `PASS`
- **Branch / Worktree:** `feat/core06-display-ergonomics` (extension building on `CORE-06` commit `2c4f63d3`)

## Scope

Implemented and verified six follow-up display, windowing, Vulkan presentation, Linux compositor, Classic UI, and Launcher ergonomics improvements across Windows x64, Windows x86, and WSL2 Linux x64:

1. **Screensaver & Display-Sleep Inhibition (`r_inhibitScreenSaver`):**
   - Added pure policy helper `VID_ShouldInhibitScreenSaver()` in `src/client/vid_policy.c` and shared `VID_UpdatePowerAndFocusPolicies()` in `src/client/refresh.c` / `src/client/main.c`.
   - Wired across Win32 (`SetThreadExecutionState(ES_CONTINUOUS | ES_DISPLAY_REQUIRED | ES_SYSTEM_REQUIRED)` + `WM_SYSCOMMAND` gating + guaranteed teardown on blur/minimize/shutdown/fatal shutdown), SDL3 (`SDL_DisableScreenSaver` / `SDL_EnableScreenSaver`), native Wayland (`zwp_idle_inhibit_manager_v1` via `USE_WAYLAND_IDLE_INHIBIT`), and native X11 (dynamic `libXss.so.1` `XScreenSaverSuspend` with 30-second `XResetScreenSaver` fallback and safe `dlclose` after `XCloseDisplay`).
2. **Linux Compositor Bypass, Wayland Async Tearing & Game Hints:**
   - Native X11 (`src/unix/video/x11.c`): sets `_NET_WM_BYPASS_COMPOSITOR` (`1` fullscreen / `0` windowed) so X11 compositors unredirect fullscreen windows cleanly.
   - Native Wayland (`src/unix/video/wayland.c`, `src/unix/video/meson.build`): conditionally generates and binds `wp_tearing_control_manager_v1` (`USE_WAYLAND_TEARING_CONTROL`, selecting `WP_TEARING_CONTROL_V1_PRESENTATION_HINT_ASYNC` when `swap_interval == 0` and `VSYNC` otherwise) and `wp_content_type_manager_v1` (`USE_WAYLAND_CONTENT_TYPE`, tagging surfaces `WP_CONTENT_TYPE_V1_TYPE_GAME`).
3. **Multi-Monitor Focus-Loss Policy & Window Position Persistence:**
   - Added `r_minimizeOnFocusLoss` (`-1` auto: minimize exclusive fullscreen on single-monitor setups only and keep visible on multi-monitor setups; `0` never; `1` always) via `VID_ShouldMinimizeOnFocusLoss()` across Win32 (`Win_Activate`), SDL3 (`SDL_HINT_VIDEO_MINIMIZE_ON_FOCUS_LOSS`), and X11 (`FocusOut` + `XIconifyWindow`).
   - Added `VID_FormatWindowGeometry()` preserving exact `+X+Y` coordinates in `vid_geometry` when `r_centerWindow 0` and omitting them when `r_centerWindow 1`.
   - Added live `VID_SyncDisplayIndexFromWindow()` across Win32, SDL3, and X11 when windows move across monitors, `vid_nextDisplay` cycling command (`VID_NextDisplayIndex()`), and enriched `vid_displays` diagnostic output (`dpi=%.2fx, sleep_inhibit=%d, focus_minimize=%s`).
4. **Vulkan Low-Latency Presentation & Cross-Monitor HDR Re-Evaluation:**
   - Added guarded `VK_KHR_get_surface_capabilities2` + `VK_EXT_surface_maintenance1` + `VK_EXT_swapchain_maintenance1` support in `src/rend_vk/vk_main.c` (`VkSwapchainPresentModesCreateInfoEXT` compatible present-mode list + zero-recreate present-mode switching in `VK_VSyncChanged` and `vkQueuePresentKHR` via `VkSwapchainPresentModeInfoEXT`).
   - Added opt-in `VK_KHR_present_id` + `VK_KHR_present_wait` low-latency frame pacing (`r_vk_present_wait 0` default, bounded by a 250 ms safety timeout).
   - Wired `R_OnDisplayTopologyChanged()` (`src/renderer/renderer.c`) -> `VK_R_OnDisplayTopologyChanged()` for cross-monitor HDR↔SDR re-evaluation, and expanded `gfxinfo` reporting (`maint1`, `compat_modes`, `present_wait`).
5. **Classic UI Display Parity & 15-Second Keep-or-Revert Safety:**
   - Updated `SpinControl_Draw` and added `Menu_UpdateDisplayDependencies()` in `src/client/ui/menu.c` so `r_noborder` and `r_centerWindow` dim cleanly outside windowed mode and `r_displayRefresh` dims outside exclusive fullscreen.
   - Added `ClassicDisplay_CaptureSnapshot()` / `ClassicDisplay_CheckSnapshotOnPop()` + `UI_DrawClassicDisplayConfirm()` in `src/client/ui/ui.c` arming the shared 15-second `Presets_GetDisplayTx()` Keep-or-Revert confirmation overlay (`[Y / ENTER] Keep`, `[N / ESC] Revert`) whenever display settings change in the Classic Video menu (keeping `KEY_MENU` active even if the last menu layer was popped).
   - Added `r_inhibitScreenSaver` and `r_minimizeOnFocusLoss` rows in Classic `q2pro.menu` and Modern RmlUi `rml_runtime.cpp` (plus `r_vk_present_wait` in Modern Display Settings) and documented all new cvars in `docs/CVARS.md`.
6. **Launcher Live Monitor Hotplug & Expanded Per-Game Display Overrides:**
   - Enriched `EnumerateLauncherDisplays()` in `src/launcher/launcher_app.cpp` with per-monitor DPI scale (`@150%`) and HDR (`[HDR]`) badges, and wired live `SDL_EVENT_DISPLAY_*` hotplug/mode/scale refresh while the Edit dialog is open.
   - Added validated per-game and per-mod-preset `renderer` (`opengl`/`vulkan` -> `+set r_renderer`), `resolution` (`WxH` -> `+set vid_geometry` when windowed/default), and `centerWindow` (`0`/`1` -> `+set r_centerWindow` when windowed/default) overrides across `launcher_settings.{hpp,cpp}`, `launcher_launch.{hpp,cpp}`, and `DrawEditDialog()`.

## Automated Build & Test Evidence

- **Windows x64 (`meson/build/win64-dev`, MSVC 19.50, `-Dwerror=true`):**
  - `fntech2.exe`, `fntech2-launcher.exe`, `presets_tests`, `window_management_tests`, `core_features_tests`, `launcher_core_tests`, `rmlui_core_tests`: **5 / 5 PASS**.
- **Windows x86 (`meson/build/win32-dev`, MSVC 19.44, `-Dwerror=true`):**
  - `fntech2.exe`, `presets_tests`, `window_management_tests`, `rmlui_core_tests`: **3 / 3 PASS**.
- **WSL2 Linux x64 (`/tmp/core07-linux64`, Ubuntu 24.04 GCC 13.3.0, `wayland-protocols 1.45`):**
  - Confirmed `USE_X11=1`, `USE_WAYLAND=1`, `USE_WAYLAND_FRACTIONAL_SCALE=1`, `USE_WAYLAND_IDLE_INHIBIT=1`, `USE_WAYLAND_TEARING_CONTROL=1`, `USE_WAYLAND_CONTENT_TYPE=1`, `USE_VULKAN=1`.
  - Built all **695 / 695** targets cleanly (`fntech2`, `presets_tests`, `window_management_tests`), passed **2 / 2** Linux unit suites, and verified every modified C file (`x11.c`, `wayland.c`, `vk_main.c`, `vid_policy.c`, `refresh.c`, `main.c`, `renderer.c`, `menu.c`) cleanly under explicit GCC 13 `-Werror`.
- **Python Contract & Doc Suites:**
  - `tests/window_management_source_tests.py` (7 / 7), `tests/roadmap_contract_tests.py`, `tests/docs_links_tests.py`, `tests/generate_docs_tests.py`: **ALL PASS**.

## Live Windowed Runtime & Hardware Verification

All engine probes ran strictly windowed (`+set vid_fullscreen 0`) with isolated `.tmp/core07-verify/` homedirs and engine `screenshotpng` captures:

- **Win64 OpenGL Classic Video Menu (`q2re`, `exit=0`):**
  - `vid_displays` reported `Detected 1 display(s) (active vid_display=0, dpi=1.50x, sleep_inhibit=1, focus_minimize=auto): [0] \\.\DISPLAY1 (primary): bounds=2560x1440@240Hz+0+0 work=2560x1368+0+0`.
  - `core07_classic_video.png` (`22,822` bytes) verified dimmed `fullscreen refresh` in windowed mode alongside active `borderless window`, `center window`, `keep screen awake`, and `focus minimize`.
- **Win64 OpenGL Classic Keep-or-Revert Overlay (`q2re`, `exit=0`):**
  - Popping `video` after changing `r_displayRefresh` (`90` -> `60`) armed the live 15-second confirmation overlay (`core07_classic_confirm.png`, `15,172` bytes), and `settings_revert` printed `Display settings reverted.` and restored `"r_displayRefresh" is "90"`.
- **Win64 Vulkan Dynamic Present-Mode Switch & `VK_KHR_present_wait` (`q2re`, NVIDIA GeForce RTX 4060 Laptop GPU, `exit=0`):**
  - Warm cache probe verified `maint1=1 compat_modes=3`:
    - `gl_swapinterval 1`, `r_vk_present_wait 0` -> `present_mode=2 (FIFO) ... present_wait=1/0`
    - `gl_swapinterval 0`, `r_vk_present_wait 0` -> `present_mode=0 (IMMEDIATE) ... present_wait=1/0` (zero swapchain recreation)
    - `gl_swapinterval 1`, `r_vk_present_wait 1` -> `present_mode=2 (FIFO) ... present_wait=1/1`
  - Modern Display Settings under Vulkan captured cleanly (`core07_modern_display_vk.png`, `91,981` bytes).
- **Win64 SDL3 Live Policy Toggles (`q2re`, SDL `3.4.22`, `exit=0`):**
  - Verified exact window position persistence (`"vid_geometry" is "1280x720+11+45"` with `r_centerWindow 0`) and live `vid_displays` transitions (`sleep_inhibit=1, focus_minimize=auto` -> `sleep_inhibit=0, focus_minimize=never` -> `sleep_inhibit=1, focus_minimize=always`).
- **Win32 x86 Classic Quake II (`q2`, `exit=0`):**
  - Verified `vid_displays` and `vid_nextDisplay` cleanly on 32-bit x86 retail `gamex86.dll`.
- **Launcher Edit Dialog (`fntech2-launcher.exe`, `exit=0`):**
  - Seeded preview (`core07_launcher_edit.png`, `140,200` bytes) verified both 3-column display rows (`Windowed` / monitor / `Borderless window` and `Vulkan` / `1920x1080` / `Center on screen`) and live Launch Command preview emitting `+set vid_display 0 +set vid_fullscreen 0 +set r_noborder 1 +set r_renderer vulkan +set vid_geometry 1920x1080 +set r_centerWindow 1`.
