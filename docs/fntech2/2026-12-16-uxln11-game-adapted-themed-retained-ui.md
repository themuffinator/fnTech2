# UXLN-11: Game-Adapted, Tokenized Per-Profile Themed, and Modular Retained RmlUi Architecture

**Date:** 16 December 2026  
**Task:** `UXLN-11` ([`roadmap/ux-audio-input.md`](roadmap/ux-audio-input.md))  
**Status:** Closed  
**Base commit:** `ccb15203`  
**Machine-readable companion:** [`2026-12-16-uxln11-game-adapted-themed-retained-ui.json`](2026-12-16-uxln11-game-adapted-themed-retained-ui.json)

## 1. Summary

Completed **`UXLN-11`**, refactoring and extending fnTech2's retained RmlUi 6.3 UI subsystem (`src/client/ui_rmlui/`, `src/common/game_icon.cpp`) so every one of the twenty-two registered id Tech 2 profiles receives authentic game-adapted navigation, screens, settings, player setup, demo filters, menu audio, and multi-slot HUD presentation — plus distinct tokenized visual theming across five visual family archetypes — from a single streamlined, zero-duplication, modular codebase while preserving `ui_backend classic` zero-cost isolation and every `UXLN-06` Section 6.2 performance budget.

## 2. Implemented changes

### 2.1 Single-source 22-profile palette & tokenized RCSS theming
- Added [`inc/common/game_theme_palette.h`](../../inc/common/game_theme_palette.h) and [`src/common/game_theme_palette.c`](../../src/common/game_theme_palette.c) with a compile-checked 23-entry table (`FNTECH2_PROFILE_INVALID` `"engine"` + all 22 registered profiles) mapping each profile to its curated palette and visual family (`industrial`, `gothic`, `noir_cyber`, `tactical`, `arcade_indie`, or `engine`).
- Refactored [`src/common/game_icon.cpp`](../../src/common/game_icon.cpp) to consume `Com_GameTheme_PaletteById()`, eliminating the duplicated 157-line palette switch so window icons, console emblems, launcher accents, and retained RmlUi menus always share one palette source of truth.
- Added [`src/client/ui_rmlui/rml_theme.hpp`](../../src/client/ui_rmlui/rml_theme.hpp) and [`src/client/ui_rmlui/rml_theme.cpp`](../../src/client/ui_rmlui/rml_theme.cpp) implementing:
  - WCAG 2.1 relative-luminance contrast derivation guaranteeing `>= 4.5:1` AA contrast for `--ui-accent-fg` (button text on accent fills) and `--ui-accent-text` (accent text on dark surfaces) across all 22 profiles, all 5 family archetypes, and `engine`.
  - Five distinct visual family geometry/glow/tracking archetypes (`Industrial`, `Gothic`, `Noir / Cyber`, `Tactical`, `Arcade / Indie`) plus neutral `Engine`.
  - Virtual `ui/theme.rcss` synthesis merging active `--ui-*` tokens, optional sandboxed user/mod `ui/theme_override.rcss`, and native RmlUi 6.3 `@media (theme: opaque-backing)`, `@media (theme: high-contrast)`, and `@media (theme: reduced-motion)` rules activated via `Context::ActivateTheme()`.
- Added archived `ui_theme` cvar (`auto` | `engine` | `industrial` | `gothic` | `noir_cyber` | `tactical` | `arcade_indie` | `<profile_key>`) in [`src/client/ui_rmlui/rml_host.c`](../../src/client/ui_rmlui/rml_host.c) with instant live stylesheet reload across menus, HUD, console, and OSK (`Rml::Factory::ClearStyleSheetCache()` / `ClearTemplateCache()` + `ReloadStyleSheet()`), exposed in Settings Tab 6 (Accessibility & UI).
- Extended `DecoratorSdfPanel` in [`src/client/ui_rmlui/rml_interfaces.cpp`](../../src/client/ui_rmlui/rml_interfaces.cpp) with an optional 5th `glow-color` argument wired directly to OpenGL (`src/refresh/draw.c`) and Vulkan (`src/rend_vk/vk_ui.c`) `glow_rgba` SDF shaders.
- Added procedural `emblem://profile` texture loading in [`src/client/ui_rmlui/rml_host.c`](../../src/client/ui_rmlui/rml_host.c) rendering a crisp 96×96 profile crest via `Com_GameIcon_RenderRGBA()` with zero bundled retail assets.
- Tokenized 100% of theme-sensitive colors, radii, border widths, glow, and tracking in [`src/client/ui_rmlui/assets/base.rcss`](../../src/client/ui_rmlui/assets/base.rcss) onto `var(--ui-*)` and deleted the three obsolete duplicated stylesheets (`theme_q1.rcss`, `theme_q2.rcss`, `theme_tactical.rcss`).

### 2.2 Declarative 22-profile capability spec & game-specific adaptations
- Added [`inc/common/game_ui_spec.h`](../../inc/common/game_ui_spec.h) and [`src/common/game_ui_spec.c`](../../src/common/game_ui_spec.c) with a compile-checked 23-entry `fntech2_game_ui_spec_t` table declaring per-profile capability bitmasks (`FNTECH2_UICAP_*`), branding subtitles, play CTA labels, Title Case campaign titles, quick-start commands, default MP maps/ports, smart-Continue save preference, skill counts/labels (including authentic Hexen II class-dependent difficulty titles across Paladin, Crusader, Necromancer, Assassin, and Demoness), gametype definitions, demo extensions, profile menu sound paths, contextual empty hints, and declarative 1–5 slot HUD schemas.
- Wired capability gating across all 8 menu RML screens and `SettingDef` rows (`required_caps` / `excluded_caps` in [`src/client/ui_rmlui/rml_settings_catalog.cpp`](../../src/client/ui_rmlui/rml_settings_catalog.cpp)) so unsupported tabs, buttons, settings, and widgets hide cleanly without per-game RML forks.
- Added game-adapted Player Setup panels in [`src/client/ui_rmlui/assets/player.rml`](../../src/client/ui_rmlui/assets/player.rml) and [`src/client/ui_rmlui/rml_screens.cpp`](../../src/client/ui_rmlui/rml_screens.cpp):
  - Quake / QuakeWorld 14-color shirt & pants swatch picker (`topcolor`, `bottomcolor`, `_cl_color`, `color <top> <bottom>`) without bogus Q2 3D MD2 preview.
  - Hexen II (5 classes) & HexenWorld (6 classes including Dwarf) class picker (`cl_playerclass`) with VFS-probed `gfx/menu/netp*.lmp` portraits and class-dependent difficulty names.
- Extended [`src/client/ui_rmlui/assets/hud.rml`](../../src/client/ui_rmlui/assets/hud.rml) and `UI_Modern_DrawHud()` in [`src/client/ui_rmlui/rml_host.c`](../../src/client/ui_rmlui/rml_host.c) to render declarative 1–5 stat slots tailored per profile (FPS Standard 3-slot, Hexen II 5-slot with Blue/Green Mana & Artifacts, Heretic II 3-slot Health/Off. Mana/Def. Mana, Kingpin 4-slot with Cash, Anachronox 4-slot HP/NRG/Party/Money, and Minimal SP 1-slot).
- Fixed `preset_autodetect` to invoke the live `Presets_RunAutoDetect()` / `engine_observe_hw()` renderer probe through `HostCallbacks::run_preset_autodetect` (failing honestly without synthesizing fake GPU capabilities when headless), upgraded `continue` to load the latest occupied save on SP campaigns when available, made menu audio profile-aware via `FS_FileExists`, and generalized demo enumeration across semicolon-delimited `spec->demo_exts`.

### 2.3 Streamlining, DRY deduplication, and modularization
- Introduced shared RmlUi 6.3 `<template name="menu_shell" content="screen-content">` ([`src/client/ui_rmlui/assets/shell.rml`](../../src/client/ui_rmlui/assets/shell.rml)) used by all 8 menu screens, eliminating duplicated `<head>`, backdrop, and prompt-bar boilerplate, backed by per-document cached `ShellDomSlots` to avoid cross-document data-model invalidation on screen switches.
- Replaced hardcoded preset chips (`title.rml`) and 14 preset cards (`settings.rml`) with single-source DOM population driven directly by `Presets_GetDesc()`, plus lazy + idle-prewarmed settings tab slot groups (`EnsureSettingSlotGroup()`).
- Extracted unified zero-reflow `VirtualListController` / `VirtualListSlot` ([`src/client/ui_rmlui/rml_virtual_list.hpp`](../../src/client/ui_rmlui/rml_virtual_list.hpp)).
- Split monolithic 5,506-line `rml_runtime.cpp` into focused modules behind the unchanged `inc/client/ui_modern.h` C facade: `rml_theme.{hpp,cpp}` (489 lines), `rml_interfaces.{hpp,cpp}` (1,148 lines), `rml_settings_catalog.{hpp,cpp}` (612 lines), `rml_screens.cpp` (1,877 lines), `rml_runtime.cpp` (1,977 lines), and `rml_runtime_internal.hpp` (551 lines).
- Hardened `FnFileInterface::QueueAsyncPrefetch()` so virtual `ui/theme.rcss` and `ui/theme_override.rcss` are never cached or bypassed.

## 3. Verification evidence

### 3.1 Clean builds & unit/contract tests
- **Windows x64 (`meson/build/win64-dev`, MSVC 19.50):** All 149 targets (`fntech2.exe`, `fntech2.ded.exe`, `fntech2-launcher.exe`, tests, bench) built with 0 errors. `meson test`: `presets_tests OK`, `core_features_tests OK`, `launcher_core_tests OK`, `game_profile_tests OK`, `rmlui_core_tests OK` (expanded with `TestUxln11PaletteAndUiSpecCoverage`, `TestUxln11LiveThemeSwitchAndOverride`, and `TestUxln11ProfileAdaptationsAndGating`).
- **Windows x86 (`meson/build/win32-dev`, MSVC 19.44, `-Dwerror=true`):** All 149 targets built with 0 errors and 0 warnings; all 5 unit test executables passed (`rmlui_core_tests`, `core_features_tests`, `launcher_core_tests`, `presets_tests`, `game_profile_tests`).
- **Linux x64 (WSL2 Ubuntu, GCC 13.3.0, `/root/fntech2-linux-uxln11`, `-Drmlui=enabled`):** `fntech2.ded`, `libfntech2_rmlui.a`, `rmlui_core_tests`, `rmlui_bench`, `core_features_tests`, `presets_tests`, and `game_profile_tests` built and passed cleanly.
- **Python contract & docs tests:** `python -m pytest tests/roadmap_contract_tests.py tests/docs_links_tests.py tests/retained_ui_default_source_tests.py tests/generate_docs_tests.py -v` — **10 / 10 passed**.
- **Classic zero-cost invariant:** Live probe `fntech2.exe +set com_gameProfile q2re +set ui_backend classic +ui_profile +quit` reported `FNTECH2_UI_PERF_JSON {"backend":"classic","initialized":false}` (`exit 0`).

### 3.2 `rmlui_bench` Section 6.2 budgets (32 menu screens + 4 HUD resolutions, 720p–4K)

| Platform / build | Max Cold (<= 16 ms) | Max Warm (<= 8 ms) | Max Rest P50 (<= 0.25 ms) | Max Rest P95 (<= 1.0 ms) | Max Act P50 (<= 1.0 ms) | Max Act P95 (<= 2.0 ms) | RestLP (== 0) | Max CoalD (<= 64) | Max Verts (<= 8192) | Result |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | --- |
| Windows x64 (`win64-dev`) | 7.937 ms | 0.321 ms | 0.0630 ms | 0.0671 ms | 0.3306 ms | 0.6569 ms | 0 | 19 | 6,872 | **PASS** |
| Windows x86 (`win32-dev`, `-Dwerror=true`) | 9.814 ms | 0.318 ms | 0.0669 ms | 0.4100 ms | 0.3348 ms | 0.7111 ms | 0 | 19 | 6,872 | **PASS** |
| Linux x64 (WSL2 GCC 13.3) | 3.536 ms | 0.199 ms | 0.0419 ms | 0.0489 ms | 0.1989 ms | 0.3096 ms | 0 | 19 | 6,872 | **PASS** |

*(Note: on Windows hybrid P/E-core CPUs, background subshells can be scheduled onto E-cores; Windows runs above were pinned to P-core 0 to match interactive foreground game execution.)*

### 3.3 Live windowed OpenGL & Vulkan captures (1280×720, `+set vid_fullscreen 0`)
All captures were generated via fnTech2's built-in `screenshotpng` command against read-only local retail installations with isolated `+set homedir` and `+set fs_screenshotPath` under `.tmp/uxln11/shots_final/` and visually inspected:
- `q2re_title_vk.png` (Win64, Vulkan, `q2re` Industrial): amber/steel Industrial palette, procedural Q2RE emblem, SDF hero glow, `Multiplayer & Bots`, 14 data-driven preset chips.
- `q2re_settings_vk.png` (Win64, Vulkan, `q2re` Industrial): 14 data-driven Experience Preset cards with clean concise summaries, `Auto-Detect GPU` wired to real renderer observation.
- `theme_noir_cyber_vk.png` (Win64, Vulkan, `ui_theme noir_cyber`): live Noir/Cyber neon cyan-and-navy palette + crisp dark button contrast.
- `theme_tactical_gl.png` (Win64, OpenGL, `ui_theme tactical`): sharp 0dp military HUD corners and olive/emerald Tactical palette.
- `theme_high_contrast_gl.png` (Win64, OpenGL, `ui_high_contrast 1`): native RmlUi 6.3 `@media (theme: high-contrast)` pure-black backdrop, 2dp white borders, and `#FFD400` high-visibility buttons.
- `q1_title_vk.png` & `q1_player_vk.png` (Win64, Vulkan, `q1` Gothic): brass/bronze Gothic theme, procedural Quake emblem, `Enter the Slipgate` CTA, `Episodes & Maps`, no bots label, and Q1 Shirt/Pants 14-color swatch picker (`4: Crimson` / `13: Royal`) without Q2 3D MD2 preview.
- `heretic2_title_gl.png` (Win32, OpenGL, `heretic2` Gothic/Emerald): Parthoris emerald-jade Gothic theme, golden trident emblem, `Continue / New Quest`, `Realms & Maps`.
- `paintball2_title_gl.png` (Win32, OpenGL, `paintball2` Arcade/Indie): rounded `12dp` Arcade/Indie cyan theme, procedural paint-splatter emblem, MP-first nav with Saves & Campaigns cleanly hidden.

## 4. Unrelated issues noted during verification
- On Linux x64 with `-Dsoftware-sound=disabled` (when SDL3 is absent so `USE_SNDDMA` is 0), `src/client/sound/main.c:1105` references `SS_DMA` outside an `#if USE_SNDDMA` guard. Outside `UXLN-11` scope; recorded for follow-up.
- In local test directory `C:\Program Files (x86)\Steam\steamapps\common\gravitybone`, the folder contains an unrelated `q2pro.exe`/`baseq2` layout rather than a stock Gravity Bone install, so `gravitybone` runtime behavior was verified via `rmlui_core_tests` rather than a live retail capture.
