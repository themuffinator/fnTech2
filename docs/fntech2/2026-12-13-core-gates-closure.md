# CORE-01 through CORE-04 Closure Verification Record (2026-12-13)

> **Scope:** Implementation and multi-platform runtime qualification closing all four `CORE-*` roadmap gates (`CORE-01`, `CORE-02`, `CORE-03`, `CORE-04`) across Windows x64, Windows x86 (`-Dwerror=true`), and WSL2 Linux x64 (SDL3, native X11, and native Wayland).

## Environment & Build Matrix

| Target | Toolchain & Flags | Unit Test Suite | Binaries Verified |
| --- | --- | --- | --- |
| Windows x64 (`meson/build/win64-dev`) | MSVC `19.50.35724` x64 (`cl`), OpenGL (Intel Iris Xe) & Vulkan (NVIDIA GeForce RTX 4060 Laptop GPU) | **20 / 20 PASS** (`core_features_tests`, `rmlui_core_tests`, `presets_tests`, `launcher_core_tests`, etc.) | `fntech2.exe`, `fntech2.ded.exe`, `fntech2-launcher.exe` |
| Windows x86 (`meson/build/win32-dev`) | MSVC `19.44.35222` x86 (`cl`, `-Dwerror=true`, `/LARGEADDRESSAWARE`) | **20 / 20 PASS** | `fntech2.exe` (`0x014c`, LAA=`True`), `fntech2.ded.exe` (`0x014c`, LAA=`True`) |
| WSL2 Linux x64 (`/var/tmp/fntech2-linux-build`) | GCC `13.3.0` (`Ubuntu 24.04`, kernel `6.6.87.2`, WSLg X11 `:0` & Wayland `wayland-0`, Mesa `llvmpipe`, SDL3 `3.4.22`, `-Dbuild-game=true`) | **19 / 19 PASS** (`sdl3_tests`, `core_features_tests`, `rmlui_core_tests`, etc.) | `fntech2`, `fntech2.ded`, `baseq2/gamex86_64.so` |
| Python contract & doc tests | `pytest` (`tests/core_pacing_isolation_source_tests.py`, `tests/roadmap_contract_tests.py`, `tests/generate_docs_tests.py`, etc.) | **PASS** | Source contracts & roadmap invariants |

All runtime probes ran strictly isolated under `.tmp/core_verify/` (Windows) and `/var/tmp/fntech2-core-verify/` (Linux) using `+set homedir <isolated>` and `+set vid_fullscreen 0`, without writing to any read-only retail game installation (`C:\Program Files (x86)\Steam\steamapps\common\Quake 2\rerelease`, `E:\Games\q2Clean`, `E:\Games\Quake`). Visual verification used the engine's built-in `screenshotpng` command.

---

## Implemented Changes

### CORE-03 — Everyday Singleplayer, Windowing, Savegame, Map-Fix, and Mod-Config QoL
1. **Borderless Windowed Fullscreen, Multi-Monitor Picker (`vid_display`), & `cl_pause_on_unfocus`:**
   - Extended `vid_fullscreen` across Win32 (`src/windows/client.c`), SDL3 (`src/unix/video/sdl.c`), X11 (`src/unix/video/x11.c` via dynamic `libXrandr.so.2` `XRRGetMonitors`), and Wayland (`src/unix/video/wayland.c` output tracking) to support `0` Windowed, `1` Borderless Windowed Fullscreen (`WS_POPUP` over target `rcMonitor` with zero display mode switch), and `2` Exclusive Fullscreen (`ChangeDisplaySettingsExA` on selected display).
   - Added `vid_display`, `vid_displays` console command, `VID_GetDisplays()`, and `cl_pause_on_unfocus` (`"1"`, `CVAR_ARCHIVE`), exposed in both Classic (`q2pro.menu` / `MTYPE_DISPLAY_DEVICE`) and Modern RmlUi (`rml_runtime.cpp` Tab 1 Display Settings).
2. **First-Class Rotating Quicksaves/Autosaves, Atomic Writes, & Unified Classic/Modern Save UI:**
   - Added `FS_RenameFile()` (`MoveFileExA(..., MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)` on Win32), `FS_RemoveFile()`, and `FS_WriteFileAtomic()` (`src/common/files.c`).
   - Hardened `src/server/save.c` with staged sibling-directory atomic commits (`commit_save_dir_atomic`) preventing half-written corrupt saves, rotating rings (`sv_quicksave_slots` and `sv_autosave_slots`, default `3`), `quicksave`, `quickload [index]`, `deletesave <slot>`, and automatic ring rotation for retail `save quick` (`F6`).
   - Added matching atomic `.sav.tmp` → `.sav` writes, rotating `Q1_SV_Quicksave`, `Q1_SV_Quickload`, and `Q1_SV_DeleteSave` in `src/q1/q1_save.c` and `src/q1/q1_sv_main.c`, plus default `F6`/`F9` utility bindings (`Key_ApplyDefaultUtilityBinds`) when unbound.
   - Added non-blocking `Com_QueueAsyncWork` save scanner (`src/client/save_ui.c`) exposing unified `quick`/`quick1..`/`auto`/`auto1..`/`save0`/`save1..15` (and Q1 `quick`/`quick1..`/`s0..11` with real save comments) across Classic (`src/client/ui/menu.c` with DEL delete & ENTER overwrite confirmation) and Modern RmlUi (`src/client/ui_rmlui/assets/saves.rml` + `rml_runtime.cpp` confirmation modal).
3. **Pause on Save Load (`cl_loadpaused`):**
   - Implemented `cl_loadpaused` (`0` retail, `1` pause during load until first active frame renders, `2` remain paused after load until any non-modifier keypress) in `src/client/main.c`, `src/client/keys.c`, `src/client/screen.c`, and `src/q1/q1_cl_main.c`, preserving armed state across `CL_Disconnect(ERR_RECONNECT)` while keeping `sv_paused 0` during loopback reconnect so the initial snapshot delivers cleanly, and drawing a subtle translucent `"LOAD PAUSED - PRESS ANY KEY TO CONTINUE"` prompt across Q2, Q2RE, Q1, and standalone profiles.
4. **Opt-In CRC-Verified Classic Map Entity Fix Layer (`sv_map_fixes`):**
   - Added `sv_map_fixes` (`"0"` default purist/interop rollback), `CM_EntityStringCRC()`, `CM_FormatMapFixEntPath()` (strict `maps/<map>@<crc4>.ent` with path-traversal rejection), `CM_ValidateEntityString()` (brace/quote syntax & `*N < nummodels` bounds validation), `CM_ApplyBuiltinMapFixes()` (clean-room declarative delta patcher including retail `hangar1@09a0` `trigger_once *1` `targetname "t82"` unreachable-secret repair), and `mapfix_crc` in `src/common/cmodel.c`.
5. **Per-Mod Config Isolation (`fs_mod_config_isolation`):**
   - Added `src/client/mod_config.c` capturing an authoritative base-game keybind/cvar snapshot on startup, restoring it across runtime mod switches, and atomically writing minimal mod-scoped delta overlays (`bind`/`unbind`/`set`) when a mod is active so `baseq2/fntech2config.cfg` is never clobbered.

### CORE-04 — Desktop Polish, Gamma Safety, Per-Game Icons, Headless 2, & 32-bit VA/VRAM OOM Hardening
1. **Seamless Window Reuse (`vid_restart fast` / `Alt+Enter`) & Work-Area Clamping:**
   - Added `VID_TryFastRestart()`, `r_noFastRestart` (`"0"` rollback), and `vid_restart fast` wiring in `src/client/refresh.c`, `src/client/main.c`, and `src/client/presets.c`, reusing the OS window across size/borderless/fullscreen/position transitions whenever no `CVAR_REFRESH` pixel-format/backend change occurred.
   - Added `VID_ClampWindowRectToWorkAreas()` (`src/client/vid_policy.c`) ensuring restored/repositioned windows always land within reachable monitor work areas across Win32, SDL3, and X11.
2. **Safe Alt+Tab Gamma Guard (`r_ignorehwgamma` default `1`):**
   - Defaulted `r_ignorehwgamma` to `"1"` (shader/FBO gamma pipeline by default) with `VID_ShouldUseHardwareGamma()` (`src/client/vid_policy.c`). When hardware gamma is explicitly opted in (`vid_hwgamma 1` + `r_ignorehwgamma 0`), `src/windows/client.c` skips RDP sessions (`SM_REMOTESESSION`), validates LUT readback against baseline, restores on focus loss, monitor move, renderer restart, exit, `atexit`, and `Win_FatalShutdown`.
3. **High-DPI Per-Game Window Icons (`cl_gameIcon`) & Themed System Console:**
   - Created shared `src/common/game_icon.cpp` (used by both the engine and `fntech2-launcher`) implementing `cl_gameIcon` (`0` fnTech2 emblem, `1` built-in remade per-profile emblem across all profiles including `q1re`, `2` installed game `.exe`/`.ico` icon extraction with automatic remake fallback), window title & Wayland/X11 `app_id` formatting, and `Sys_ApplyConsoleTheme()` (Win32 DWM dark caption/icon styling and Unix TTY OSC title/ANSI theme).
4. **Focus-Free Windowless Mode (`com_headless 2`) & Win32 32-bit VA / VRAM OOM Hardening:**
   - Added `Com_HeadlessMode()` (`0`/`1`/`2`), `Com_IsWindowless()`, and `FNTECH2_HEADLESS=2` support across Win32 (`WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW`, unshown), X11 (unmapped), Wayland, and SDL3.
   - Enabled `/LARGEADDRESSAWARE` (MSVC x86) and `-Wl,--large-address-aware` (MinGW x86) in `meson.build`.
   - Added `src/common/mem_budget.c` (`Com_MemBudget_Evaluate()`, `r_max_texture_size`, `r_mem_budget_test_mb`, `mem_budget`), graceful Win32 `hunk.c` VA step-down & commit-OOM rollback, right-sized 32-bit `MOD_HunkBeginSized()` (`src/refresh/models.c`), `VK_EXT_memory_budget` VRAM telemetry (`src/rend_vk/vk_main.c`), 32-bit-scaled Vulkan slabs with `VK_Alloc_Trim()` and a 4-stage OOM fallback ladder (`src/rend_vk/vk_alloc.c`), and GL (`GL_OUT_OF_MEMORY`) / VK OOM half-size texture downscale retry down to `64×64`.

---

## Live Verification Results

### 1. Windows x64 (`meson/build/win64-dev`)
- **Unit tests:** `20 / 20 PASS` including `core_features_tests` (work-area clamping, gamma guard policy, all-profile icon/theme rasterization & fallback, 32-bit/64-bit VA & VRAM pressure ladder, `hangar1@09a0` CRC map-fix admission/validation/delta patching, per-mod config delta formatting, and rotating save ring + atomic replace rollback) and `rmlui_core_tests` (`0` errors, `0` leaks).
- **Probe W1 (`q2re`, OpenGL, `com_headless 2`, `1280×720`):** Exit `0`. `vid_displays` enumerated `\\.\DISPLAY1 (primary): bounds=2560x1440+0+0 work=2560x1368+0+0`; `r_ignorehwgamma` confirmed `"1"`; `vid_restart fast: reused existing window (mode=windowed, display=0)`; `quicksave` × 4 rotated `quick`/`quick1`/`quick2` cleanly with zero `.tmp` leftovers; `deletesave quick2` removed `quick2`; `quickload` with `cl_loadpaused 2` rendered `"LOAD PAUSED - PRESS ANY KEY TO CONTINUE"` (`w1_q2re_loadpaused2.png`); Modern RmlUi Saves (`w1_q2re_saves_modern.png`) and Display Settings (`w1_q2re_display_modern.png`) rendered cleanly.
- **Probe W2 (`q1`, OpenGL, `com_headless 2`, `1280×720`):** Exit `0`. Default `F6`/`F9` quicksave/quickload bindings confirmed; `quicksave` × 3 rotated `quick.sav`/`quick1.sav`/`quick2.sav`; `quickload` with `cl_loadpaused 2` rendered `"PAUSED"` + `"LOAD PAUSED - PRESS ANY KEY TO CONTINUE"` (`w2_q1_loadpaused2.png`); Modern RmlUi Saves displayed real Quake 1 save comments (`w2_q1_saves_modern.png`); `deletesave quick2` deleted `quick2.sav`.
- **Probe W3 (`q2re`, Per-Mod Config Isolation):** Exit `0`. Switching to `+set game xatrix` wrote a clean 4-line delta overlay (`xatrix/fntech2config.cfg`: `bind k`, `bind p`, `set sensitivity "7.25"`) while leaving `baseq2/fntech2config.cfg` completely intact (`bind k "echo base_bind_ok"`, `seta sensitivity "4.5"`, no `bind p`).
- **Probe W4 (`q2re`, Vulkan RTX 4060, `com_headless 2`):** Exit `0`. `VK_EXT_memory_budget` reported `GPU VRAM: 355 MiB used / 7188 MiB budget`, `vid_restart fast` reused the window, and `w4_q2re_vk_fast.png` rendered cleanly.
- **Probe W5 (`q2re`, Classic UI, `com_headless 2`):** Exit `0`. Captured `classic_display_menu.png` (`monitor`, `video mode`, `gamma mode`, `window icon`, `pause on unfocus`, `pause on load`, `classic map fixes`) and `classic_loadgame_menu.png` (showing rotated quicksaves unified with Modern RmlUi).

### 2. Windows x86 (`meson/build/win32-dev`, `-Dwerror=true`)
- **Unit tests:** `20 / 20 PASS` with zero compiler warnings.
- **PE Header Audit:** Both `fntech2.exe` and `fntech2.ded.exe` confirmed `machine=0x014c`, `characteristics=0x0122`, `IMAGE_FILE_LARGE_ADDRESS_AWARE=True`.
- **Probe X1 (`q2` retail `E:\Games\q2Clean`, `hangar1`):**
  - `X1a` (`sv_map_fixes 0`): Exit `0`, `mapfix_crc` reported `maps/hangar1@09a0.ent`, confirmed zero patches applied.
  - `X1b` (`sv_map_fixes 1`): Exit `0`, confirmed `Applied 1 built-in sv_map_fixes patch(es) to hangar1 (crc=09a0)`.
  - `X1c` (malformed `maps/hangar1@09a0.ent` with out-of-bounds `*999`): Exit `0`, confirmed `Rejected malformed map fix maps/hangar1@09a0.ent` with clean fallback.
- **Probe X2 (`q2` retail `base1`, synthetic 32-bit OOM stress `r_mem_budget_test_mb 256`):**
  - Both OpenGL and Vulkan (RTX 4060) exited `0`, reporting `Memory budget (32-bit, pressure=critical): Process VA: 256 MiB free / 4095 MiB total, GPU VRAM: 217 MiB used / 256 MiB budget, Policy: auto_picmip_bias=+2, max_texture_dim=512, oom_fallbacks=0`, rendering clean PNG screenshots with zero crashes.

### 3. WSL2 Linux x64 (`/var/tmp/fntech2-linux-build`, non-root `uid=1000`)
- **Unit tests:** `19 / 19 PASS` (`sdl3_tests`, `core_features_tests`, `rmlui_core_tests`, etc.).
- **CORE-01 (SDL3 runtime qualification):**
  - `l1_sdl_x11_q2` (`vid_driver sdl`, `SDL_VIDEO_DRIVER=x11`, `q2` `base1` + `gamex86_64.so`): Exit `0`, `GL_RENDERER: llvmpipe`, `Detected 1 display(s) [0] XWAYLAND0 (2560x1440)`, `Memory budget (64-bit, pressure=normal)`, `vid_restart fast: reused existing window`, rotating quicksaves (`quick`/`quick1`/`quick2`), `quickload` + `cl_loadpaused 2` (`linux_sdl_x11_loadpaused2.png`), Modern RmlUi Saves (`linux_sdl_x11_saves.png`), `deletesave quick2`, and clean `userinfo` (zero renderer cvar leakage).
  - `l1b_linux_mapfix` (`q2`, `sv_map_fixes 1`, `hangar1`): Exit `0`, confirmed `Applied 1 built-in sv_map_fixes patch(es) to hangar1 (crc=09a0)`.
  - `l2_sdl_wayland_q1` (`vid_driver sdl`, `SDL_VIDEO_DRIVER=wayland`, `q1` `start`): Exit `0`, `vid_restart fast: reused existing window`, `quicksave`/`quickload` + `cl_loadpaused 2` (`linux_sdl_wayland_q1.png`).
- **CORE-02 (X11 & Wayland swap-interval and hybrid frame pacing):**
  - `l3_x11_pacing` (`vid_driver x11`) & `l4_wayland_pacing` (`vid_driver wayland`): Exit `0`, verified `gl_swapinterval 0/1/-1` (graceful fallback when `GLX_EXT_swap_control` is absent under `llvmpipe`), `vid_displays`, `vid_restart fast: reused existing window`.
  - `l6_pace` (`120f@60fps` & `180f@120fps` on `x11`, `wayland`, `sdl`):
    - `x11`: `120f@60fps` wall `2.628 s` (`cpu_ratio=0.43`), `180f@120fps` wall `3.632 s` (`cpu_ratio=0.44`).
    - `wayland`: `120f@60fps` wall `2.846 s` (`cpu_ratio=0.34`), `180f@120fps` wall `3.664 s` (`cpu_ratio=0.35`).
    - `sdl`: `120f@60fps` wall `2.631 s` (`cpu_ratio=0.40`), `180f@120fps` wall `3.605 s` (`cpu_ratio=0.43`).
    - Confirmed smooth microsecond frame cap and non-busy-spin sleep pacing across all three Linux video backends even under software `llvmpipe`.
- **CORE-03 Linux Mod Config Isolation (`l5_mod_cfg`):** Exit `0`, confirmed `xatrix/fntech2config.cfg` written as clean delta overlay without clobbering `baseq2/fntech2config.cfg`.

### Environment Caveats Noted Honestly
- The test workstation has a single physical display (`2560×1440`); multi-monitor work-area clamping, unplugged-display fallback, and preferred secondary-display placement were validated in `core_features_tests` (`VID_ClampWindowRectToWorkAreas`) alongside live single-monitor enumeration (`vid_displays`) on Win32, SDL3, X11, and Wayland.
- WSL2/WSLg Linux OpenGL tests executed on Mesa `llvmpipe` (where `GLX_EXT_swap_control` is unavailable and gracefully bypassed); physical Linux hardware GPU vendor breadth continues to be tracked under `REND-05` / `PLAT-01`.
