# UXLN-08: Ultrawide HUD Anchoring, 4-Digit/HD Scaling, Procedural Vector Crosshairs, SP Telemetry & Launcher Mod/Companion Ergonomics

> **Date:** 15 December 2026  
> **Gate:** `UXLN-08` ([Audio, input, UI, and launcher roadmap](roadmap/ux-audio-input.md))  
> **Baseline commit:** `667369b0` (`0.1.0` development)  
> **Scope:** Clean-room implementation and cross-platform qualification of ultrawide/surround HUD anchoring (`scr_hud_aspect`), 4-digit HUD auto-squeeze (`cl_hud_squeezedigits`) & 128×128 HD HUD icon logical scaling, viewmodel UI exposure + synced `r_gunfov` alias, zero-asset GPU SDF procedural vector crosshairs across OpenGL & Vulkan (Q2, Q2RE, Q1), `r_crt` ↔ `r_crtmode` parity verification, cross-profile SP telemetry (`FPS`/`Frame Time`/`Speed`/`Timer`/`Kills/Secrets`), `^0`–`^9` colored HUD/console text, timestamped auto-named screenshots (`r_screenshot_timestamp`), and `fntech2-launcher` drag-and-drop mod install, per-mod launch presets, and guided engine-only Companion GPL Game-Module Manager.

## Summary of Implementation

1. **Ultrawide / Surround HUD Anchoring & 4-Digit / HD Icon Scaling (`inc/common/aspect.h`, `src/common/aspect.c`, `src/client/screen.c`, `src/client/cgame_classic.c`, `src/q1/q1_sbar.c`, `src/client/ui_rmlui/rml_runtime.cpp`):**
   - Added `Aspect_CalcHudViewportRect(width, height, mode)` backing `scr_hud_aspect` (`auto` | `4:3` | `16:9` | `21:9` | `full`, default `auto` which keeps `<= 16:9` full-width and centers a `16:9` safe HUD frame on `21:9` / `32:9` / triple-monitor setups while keeping 3D rendering 100% full-width).
   - Applied `scr_hud_aspect` uniformly across Classic Q2 & Retail Q2RE `cgame->DrawHUD`, SP telemetry, subtitles, now-playing, Chat HUD, Quake 1 widescreen status bar & speedrun overlays (`q1_sbar.c`), and Modern RmlUi HUD (`#hud-root` horizontal safe insets).
   - Added `cl_hud_squeezedigits` (`1` default) backed by `Aspect_CalcHudDigitLayout()` in `cgame_classic.c` so 4+ digit HUD counters auto-squeeze proportionally into classic 3-digit slots without clipping/overlapping icons, plus `Aspect_CalcHdHudIconSize()` automatically scaling square/near-square `64–512 px` HD HUD replacement icons (e.g. `128×128`) cleanly to logical `24×24`.
2. **Viewmodel UI Exposure, Procedural Vector Crosshairs & `r_crt` Parity (`src/client/main.c`, `src/client/screen.c`, `src/q1/q1_cl_main.c`, `src/client/ui/q2pro.menu`, `src/client/ui_rmlui/rml_runtime.cpp`, `src/rend_vk/vk_ui.c`):**
   - Archived `cl_gun`, `cl_gunalpha`, `cl_gunfov`, `cl_gun_x`, `cl_gun_y`, `cl_gun_z` and registered a bidirectional Yamagi `r_gunfov` alias (`CVAR_NOARCHIVE`). Exposed all viewmodel controls + `hand` + `bobskip` in both Classic `q2pro.menu` and Modern Settings Tab 5 (`Gameplay & HUD`).
   - Built zero-asset GPU SDF **procedural vector crosshairs** (`cl_crosshair_vector 0..5`: off, cross, dot, circle, T-shape, bracket; `cl_crosshair_size`, `cl_crosshair_thickness`, `cl_crosshair_gap`, `cl_crosshair_outline`, `cl_crosshair_color`, `cl_crosshair_alpha`, `cl_crosshair_health_tint`, `cl_crosshair_hit_pulse`) rendered identically across OpenGL & Vulkan via `R_UI_DrawRoundedRectSDF` across Q2, Q2RE, and Q1 profiles (also fixing uninitialized `sdf_cmd_plus1`/`layer_id` and pipeline-layout descriptor invalidation in `vk_ui.c` when mixing SDF and classic 2D quads).
   - Verified `r_crt` canonical parity across `presets.c`, `rml_runtime.cpp`, and Classic `q2pro.menu` (while GL & VK keep legacy `r_crtmode` bidirectionally synced) with automated unit coverage in `rmlui_core_tests`.
3. **Cross-Profile SP Telemetry, `^0`–`^9` Colored Text & Auto-Named Screenshots (`src/client/screen.c`, `src/client/console.c`, `src/q1/q1_sbar.c`, `inc/common/storage.h`, `src/common/storage.c`, `src/renderer/renderer.c`, `src/refresh/images.c`, `src/rend_vk/vk_main.c`):**
   - Added UI-toggleable `scr_showfps`, `scr_showframetime`, `scr_showspeed`, `scr_showtimer`, and `scr_showkills` anchored inside `scr_hud_aspect` across Q2/Q2RE/KMQ2 and Q1 profiles.
   - Added KMQuake2/Q3 `^0`–`^9` (and `^^` literal) color-code rendering and accurate visible-width centering/right-alignment (`Aspect_ColorCodePalette`, `Aspect_VisibleStringLength`) across `SCR_DrawStringStretch`, `CG_DrawString`, and `Con_DrawLine` cleanly alongside classic high-bit green characters.
   - Added `r_screenshot_timestamp` (`1` default) formatting automatic screenshots via `FS_Storage_FormatAutoScreenshotBase` as `<profile>_<map>_YYYY-MM-DD_HH-MM-SS.png` (with `_01`..`_99` same-second collision suffixes) across both OpenGL & Vulkan while preserving explicit custom screenshot names.
4. **Launcher Drag-and-Drop Mod Install, Per-Mod Presets & Engine-Only Companion GPL Game-Module Manager (`src/launcher/`, `meson.build`):**
   - Implemented `InstallDroppedMod()` (`launcher_catalog.{hpp,cpp}`) handling `.zip` (validated Central/Local header + `zlib` inflate), `.pk3`, `.pkz`, and dropped mod folders via `SDL_EVENT_DROP_FILE`, rejecting path traversal (`..`, absolute paths, drive letters, symlinks) before writing strictly into isolated user `homedir` (never modifying read-only retail directories).
   - Added per-mod saved launch presets (`ModLaunchPreset` persisted in `launcher.json` via `SwitchModPreset` / `SaveCurrentModPreset`).
   - Added the guided **engine-only Companion GPL Game-Module Manager** (`DiscoverCompanionGplModules`, `IsolatedCompanionHomeDir`, `ResolveEngineFor`, `+set sys_gamelibpath` + isolated `+set homedir`) strictly preserving `AGENTS.md` invariant 8 (zero bundled modules), scanning user/env/Yamagi/OS directories via `Com_ProbeBinaryArchitecture`, and isolating companion save slots from retail saves.

## Verification Evidence

| Check / Target | Platform / Arch | Result | Key Evidence |
| --- | --- | --- | --- |
| `aspect_tests` | Win64, Win32 (`-Dwerror=true`), WSL2 Linux x64 | **PASS** | `scr_hud_aspect` (`auto`/`4:3`/`16:9`/`21:9`/`full` across 16:9/21:9/32:9), 4-digit auto-squeeze layout, 128×128 HD HUD icon scaling, `^0`–`^9` palette & visible string length. |
| `core_features_tests` | Win64, Win32 (`-Dwerror=true`), WSL2 Linux x64 | **PASS** | `FS_Storage_FormatAutoScreenshotBase` sanitization, empty-map `menu` fallback, active map tracker. |
| `rmlui_core_tests` | Win64, Win32 (`-Dwerror=true`), WSL2 Linux x64 | **PASS** | `PRESET_RETRO_CRT` canonical `r_crt` parity (zero `r_crtmode` writes), 21:9 `scr_hud_aspect` Modern HUD layout & `0` resting layouts. |
| `launcher_core_tests` | Win64, Win32 (`-Dwerror=true`), WSL2 Linux x64 | **PASS** | Drag-drop `.pk3`/`.zip`/mod folder -> isolated `userHome`, `../escape.txt` ZIP rejection, per-mod preset JSON round-trip, Companion GPL Module PE/ELF discovery & `+set sys_gamelibpath` / `+set homedir` isolation. |
| Live `q2re` `21:9` (`1680x720`, OpenGL) | Windows x64 | **PASS** | `uxln08_q2re_21_9_gl.png` (`1,598,816 B`) + auto `q2re_base1_2026-12-15_01-58-42.png`: 16:9 anchored HUD, SDF green circle crosshair, `231 FPS / 4.3 ms / 0 ups / 00:00.6`, true-RGB `^1..^8` chat. |
| Live `q2re` `32:9` (`1920x540`, Vulkan) | Windows x64 | **PASS** | `uxln08_q2re_32_9_vk.png` (`1,381,673 B`) + auto `q2re_base1_2026-12-15_01-58-49.png`: 32:9 full-width 3D + centered 16:9 HUD + SDF cyan `[ . ]` bracket crosshair + `229 FPS / 4.4 ms` telemetry. |
| Live `q1` `21:9` (`1680x720`, OpenGL) | Windows x64 | **PASS** | `uxln08_q1_21_9_gl.png` (`1,491,995 B`) + auto `q1_start_2026-12-15_01-58-51.png`: 16:9 anchored widescreen Q1 status bar + `250 FPS / 00:01.565 / 0 UPS / K:0/0 S:0/0` + gold SDF cross vector crosshair. |
| Live `fntech2-launcher.exe` | Windows x64 | **PASS** | `uxln08_launcher_companion.png` (`203,058 B`): Edit modal displaying Mod/Map/Skill pickers and the engine-only Companion GPL Game-Module Manager selector & guidance. |

## Gate Verdict

**`UXLN-08` — CLOSED** (15 December 2026). All automated unit tests passed across Windows x64, Windows x86 (`-Dwerror=true`), and WSL2 Linux x64, and all live `21:9`, `32:9`, `q1`, OpenGL, Vulkan, auto-named screenshot, and launcher captures were visually verified.
