# 2026-12-19 — Quake II Competitive Multiplayer Suite (`Q2MP-02`–`Q2MP-06`)

- **Date:** 2026-12-19
- **Base commit:** `9ca6e50b`
- **Platform / Architectures:** Windows x64 (`meson/build/win64-dev`, MSVC `19.50.35724`) and Windows x86 (`meson/build/win32-dev`, MSVC `19.44.35222`)
- **Evidence level:** `Build`, `Unit`, `Live`
- **Roadmap impact:** Closed `Q2MP-02` and `Q2MP-05`; advanced `Q2MP-03`, `Q2MP-04`, and `Q2MP-06` to `partial` (`72 / 100` roadmap tasks closed).
- **Machine-readable companion:** [`2026-12-19-q2-competitive-mp-suite.json`](2026-12-19-q2-competitive-mp-suite.json)

## Scope Implemented

1. **`Q2MP-02` (Closed) — Build Defaults, Config Persistence & Server-Enforceable Ruleset Policy:**
   - Enabled `variable-fps=true` (`USE_FPS`) and `client-gtv=true` in `meson_options.txt`, `.github/workflows/build.yml`, and `.github/workflows/release.yml`, fixing three latent upstream `q2repro` defects exposed by enabling those options (`src/client/client.h` duplicate `psFlags`, `src/client/gtv.c` stale `cl.is_rerelease_game`, and `src/server/entities.c` `fix_old_origin()` packing order/type mismatch under `framediv != 1`).
   - Raised default client `rate` from `15000` to `25000`, added `CVAR_ARCHIVE` across competitive cvars, and made `engine_set_cvar` in `src/client/presets.c` archive applied preset values so `fntech2config.cfg` persists them cleanly across restarts.
   - Added clean-room `inc/common/comp_policy.h` / `src/common/comp_policy.c` (`sv_comp_ruleset` `open|standard|strict|custom`, `sv_comp_flags`, `crule` serverinfo token omitted completely under `open` for vanilla wire parity, `comp_policy` inspection command, spectator/SP bypass, and automatic reset to `open` on non-reconnect disconnect).
2. **`Q2MP-03` (Partial — Hardware GLSL OpenGL captures remaining) — Arena Visibility & Vulkan Competitive Parity:**
   - Added `inc/client/comp_mp.h` / `src/client/comp_mp.c`, forced enemy/team models & skins (`cl_enemymodel`, `cl_enemyskin`, `cl_teammodel`, `cl_teamskin`, `cl_force_enemy_color`, `cl_force_team_color`), `r_brightskins 0|1|2` wired to `RF_BRIGHTSKIN`, and classic model-based TDM detection (`DF_MODELTEAMS` / OpenTDM) in `src/client/entities.c`.
   - Implemented dual-GL/VK `r_drawflat 0..3` + `r_wallcolor`/`r_floorcolor` (OpenGL UBO/fragment shader + Vulkan push/shadow UBO `vk_world_shadow.frag`, `123` embedded SPIR-V modules regenerated & verified with `gen_vk_shaders.py --check`), `vk_vertexlight` / `vk_doublelight_entities` / `vk_invert` synced with `gl_*`, opt-in 1-frame-in-flight `r_vk_low_latency`, and `QVF_VIDEOSYNC` / `VK_R_VideoSync()` (adding `vkGetFenceStatus` to `src/rend_vk/qvk.h`).
   - Upgraded `k_preset_competitive` (`src/client/presets.c`).
3. **`Q2MP-04` (Partial — Hardware GLSL OpenGL captures & live Mumble listening check remaining) — Competitive HUD, Strafe/Keypress, Hitsounds, Zoom, Per-Weapon, Audio & Mumble Link:**
   - Upgraded Modern RmlUi `ui_hud_mode competitive` (`hud.rml`, `base.rcss`, `rml_runtime.cpp`, `rml_host.c`) to a compact near-crosshair HP/Armor/Ammo layout with live Clock/Speed/Ping/FPS chips, plus shared Weapon Bar (`scr_weapon_bar`), Killfeed (`scr_killfeed`), CGaz/Snapzone Strafe HUD (`scr_strafe_hud 0..3`), Keypress Overlay (`scr_showkeys`), procedural vector crosshair (`cl_crosshair_vector`), and `cl_fps_preset`.
   - Added damage-scaled hitsounds (`cl_hitsound 0..2`, `cl_killsound`) with procedural PCM fallback, `weapcfg` per-weapon sensitivity/FOV/crosshair/`cl_gun` overrides, native `+zoom`/`-zoom`/`zoomtoggle`, per-category audio volume multipliers (`s_volume_weapons`, `s_volume_footsteps`, `s_volume_items`, `s_volume_chat`, `s_volume_hitsound`, all `1.0` default), and clean-room Mumble Link (`inc/client/mumble_link.h`, `src/client/mumble_link.c`).
4. **`Q2MP-05` (Closed) — Pickup Discovery, RmlUi & Launcher Server Browsers, Buddy Search, Connect Queue & `quake2://` URI Dispatch:**
   - Expanded default `ui_masters`, added global player/buddy search (`servers_find_player` + roster substring filtering in Classic & RmlUi browsers), and implemented full-server `connect_queue` / `cl_connect_queue` with `VID_FlashWindow`.
   - Upgraded Modern RmlUi Server Browser (`multiplayer.rml`, `rml_screens.cpp`, `rml_host.c`): real RTT ping measurement, `MOD` column, `No PW`/`<100ms`/`Compat` chips, auto-selected Selected Server Inspector card (roster, ruleset, serverinfo rules, Join/Queue/Favorite), and fixed a static rotating-buffer overwrite of `Info_ValueForKey()` in `UI_Modern_StatusEvent()`.
   - Added **Multiplayer Servers** modal to `fntech2-launcher` (`src/launcher/launcher_servers.{hpp,cpp}`, `launcher_app.cpp`, `launcher_settings.cpp`, `launcher_main.cpp`) with live UDP `\xff\xff\xff\xffstatus\n` pinger, persistent `favoriteServers`, direct connect, `quake2://` CLI sanitization/dispatch, and user-scoped **Register `quake2://` Protocol** (HKCU on Windows / `.desktop` on Linux).
   - Added `quake2://host[:port]` CLI sanitization and command-injection rejection in `src/common/common.c`.
5. **`Q2MP-06` (Partial — Interactive demo/caster captures remaining) — Demos, Practice Mode & Server Antilag:**
   - Added `cl_autorecord_format` templating (`src/client/demo.c`), intermission `cl_autoscreenshot` (`src/client/parse.c`), `demo_bookmark` / `demo_bookmark_next` / `demo_bookmark_prev` + `scr_demobar` markers, `demo_freecam`, `scr_caster_hud`, `practice_start`, and strictly offline-only `cl_practice_item_timers` (hard-blocked on live remote MP).
   - Added clean-room bounded server-side lag compensation (`inc/server/antilag.h`, `src/server/antilag.c`, `sv_antilag` default `0`, `sv_antilag_maxms` default `200`, `sv_antilag_debug`, `sv_antilag_status`) wired around `ge->ClientThink` in `src/server/user.c`.

## Verification Evidence

### Builds & Automated Tests
- **Win64 (`meson/build/win64-dev`, `-Dwerror=true`, `USE_FPS=1`, `USE_CLIENT_GTV=1`):** `fntech2.exe`, `fntech2.ded.exe`, `fntech2-launcher.exe`, and all test targets built with 0 warnings / 0 errors; `meson test` **45 / 45 PASS** (including `q2mp_comp_tests`, `rmlui_core_tests`, `presets_tests`, `launcher_core_tests`, `renderer_tests`).
- **Win32 (`meson/build/win32-dev`, `-Dwerror=true`, `USE_FPS=1`, `USE_CLIENT_GTV=1`):** All 1108 targets built with 0 warnings / 0 errors; `meson test` **45 / 45 PASS**.
- **Vulkan SPIR-V validation:** `python scripts/gen_vk_shaders.py --check` validated **123 embedded modules across 13 headers** (exit 0).
- **Python contract & source tests:** `python -m pytest tests/ -q` **188 / 188 PASS** (including `tests/roadmap_contract_tests.py`, `tests/generate_docs_tests.py`, and `tests/renderer_source_tests.py`).

### Live Runtime & Screenshot Probes (Isolated `.tmp/q2mp_verify/`, Windowed `1280x720`)
- **Win64 `fntech2.ded.exe` (`q2re`, `q2dm1`, `sv_fps 40`, `sv_antilag 1`, `sv_comp_ruleset standard`):** Live UDP `status` returned `\crule\standard:2fa\...\hostname\fnTech2 Comp Duel Arena\mapname\q2dm1\...\protocol\1038`; parallel `sv_comp_ruleset open` dedicated server confirmed `\crule\` is completely omitted.
- **Win64 `fntech2-launcher.exe --preview servers --screenshot`:** Exit 0; live-pinged `127.0.0.1:27991` showing green online dot, `[standard:2fa] fnTech2 Comp Duel Arena`, `baseq2 · q2dm1 · 0/8 players · 1 ms`, and offline indicator for `127.0.0.1:27999`.
- **Win64 `fntech2.exe` (`q2re`, hardware Vulkan `Intel(R) Iris(R) Xe Graphics`):**
  - Live `quake2://127.0.0.1:27991` URI connect automatically activated `Server competitive ruleset active: standard (mask=0x2fa enforced=1: outline=0 rim=1 xray=0 ... flat=0 latelook=1)` and restored `open (mask=0x3ff enforced=0)` on `disconnect`.
  - Modern RmlUi Server Browser (`ui_modern_open multiplayer 0`) displayed `fnTech2 Comp Duel Arena`, `baseq2`, `q2dm1`, `0/8`, real RTT ping (`19 ms`), and stacked Selected Server Inspector card with `Ruleset: standard:2fa` and `Join Server` / `Favorite`.
  - Verified `fntech2config.cfg` persisted `rate "25000"`, `r_drawflat`, `r_brightskins`, `cl_enemymodel`, `cl_hitsound`, `cl_crosshair_vector`, `scr_strafe_hud`, `ui_hud_mode "competitive"`, and `s_volume_footsteps` via `seta`.
- **Win32 `fntech2.ded.exe` + `fntech2.exe` (classic `q2` retail `gamex86.dll` `Oct 16 1998`, hardware Vulkan `Intel(R) Iris(R) Xe Graphics`):**
  - Live dedicated server advertised `\crule\strict:280\...\protocol\34`; Win32 client connected via `quake2://127.0.0.1:27993`, enforced `strict (mask=0x280 enforced=1: ... bright=0 force=1 flat=0 latelook=1)`, clamped `r_drawflat 1` back to textured live on screen, and restored `open` on `disconnect`.
  - Unobstructed `q2dm1` Vulkan captures verified `r_drawflat 1` vs `0` alongside Modern Competitive HUD (`HEALTH`/`ARMOR`/`AMMO`, Clock/Speed/Ping/FPS chips), Weapon Bar, CGaz Strafe HUD, Procedural Vector Crosshair, and Keypress overlay with zero overlap.
- **Session limitation noted honestly:** OpenGL in this Windows session fell back to `GDI Generic` (OpenGL 1.1 legacy, where `GL_ShowErrors()` also exposed and received a null-pointer guard before `GL_Register()`). Hardware GLSL OpenGL paired screenshots remain open for `Q2MP-03`/`Q2MP-04`/`Q2MP-06`.

## Round 2 Enhancements & Live Verification (2026-12-20, on top of `b6c6d6b0`)

### Scope Added
1. **Per-Weapon Config Persistence, Crosshair Overrides & Early Startup Registration (`inc/client/comp_mp.h`, `src/client/comp_mp.c`, `src/client/screen.c`, `src/client/mod_config.c`, `src/client/main.c`, `src/common/common.c`):**
   - Added `chcolor` (validated via `CompMP_ParseColorRGB`) and `chsize` (`0.25..4.0`) to `weapcfg`, applied live inside `SCR_DrawVectorCrosshair()`.
   - Persisted `weapcfg` overrides via `CL_CompMP_WriteConfig()` in both `ModCfg_WriteConfigAtomic()` and `CL_WriteConfig_f()`, registered `weapcfg` early via `CL_CompMP_InitEarly()` before `FS_AddConfigFiles(true)` so startup `fntech2config.cfg` loads cleanly with zero `Unknown command` warnings, and added tab-completion (`CL_WeapCfg_c`).
2. **Real-Time Combat Telemetry, Floating Damage Counter & Console Macros (`inc/client/comp_mp.h`, `src/client/comp_mp.c`, `src/client/main.c`):**
   - Added pure `comp_match_stats_t` tracking total damage, hits, 550 ms stacked burst damage, 6-slot floating popup ring, frags/deaths/suicides, streak/best streak, 4 s multi-kills, and per-weapon frags.
   - Added `scr_damage_done` (`0` off, `1` stacked burst, `2` floating popups), `scr_match_stats` (`0|1`), `cl_demo_autobookmark` (`0|1`), `comp_stats [reset]`, and `$cl_streak` / `$cl_dmg` / `$cl_ruleset` console macros.
3. **Owned-Weapon & Live Ammo Weapon Bar, Rich Caster Roster HUD & Persistent `.bm` Demo Bookmarks (`src/client/comp_mp.c`, `src/client/demo.c`):**
   - Upgraded `scr_weapon_bar` (`1` owned-dimming + emerald top highlight; `2` + live ammo counts on both `q2re` and classic `q2`).
   - Upgraded `scr_caster_hud` to a full `CASTER ROSTER` (`WPN`/`F/D`/`PWR` badges, team stripe, `>` POV highlight, live powerup/flag badges, and watched POV `HP/AR/AM` strip).
   - Added persistent `.bm` bookmark sidecar serialization (`CompMP_BookmarksSerialize` / `CompMP_BookmarksDeserialize`), auto-load on `demo` start (`CL_CompMP_OnDemoStart`), `demo_bookmark_list` / `demo_bookmark_clear`, exact `cls.demo.file_progress * 100.0f` timeline placement with `[label]` gold tooltip on `scr_demobar`, unobstructed `[DEMO FREECAM]` positioning (`hud_y + 38`), and immediate `Cbuf_InsertText` sequencing in `practice_start`.
4. **Live Connection Quality Pill & Classic Q2 `say_team` Macros (`inc/client/comp_mp.h`, `src/client/comp_mp.c`, `src/client/main.c`):**
   - Added pure `comp_net_telemetry_t` + `scr_net_telemetry 0|1` rendering a color-coded `Ping +/-Jitter Loss% TickHz` HUD pill.
   - Added pure `CompMP_ExpandTeamMacros()` (`%h`, `%a`, `%w`, `%l`, `%t`, `%p`, `%%`, stripping `;`/`\r`/`\n`) gated behind opt-in `cl_team_macros` (default `0`).
5. **Server Antilag Refinements & Cross-UI `[AL]` Badges (`inc/server/antilag.h`, `src/server/antilag.c`, `src/client/ui/servers.c`, `src/client/ui_rmlui/rml_host.c`, `src/launcher/launcher_servers.{hpp,cpp}`, `src/launcher/launcher_app.cpp`):**
   - Added `SV_Antilag_ComputeRewindMs()`, `sv_antilag_nudge` (`-50..+50 ms`), per-client `cl_antilag` userinfo opt-out (`CVAR_USERINFO | CVAR_ARCHIVE`, default `1`), `\antilag\1` serverinfo token (omitted when `sv_antilag 0` for vanilla parity), `sv_comp_status`, and `[AL]` badges in Classic Browser (also fixing a rotating `Info_ValueForKey` buffer overwrite on `crule`), RmlUi Server Inspector, and Desktop Launcher Servers modal.
6. **Modern RmlUi Settings, Audio Mix Sliders, Keybinds & Create Server Ruleset/Antilag UI (`src/client/ui_rmlui/`, `docs/CVARS.md`):**
   - Exposed `r_vk_low_latency`, 5 audio category sliders (`s_volume_weapons`, `s_volume_footsteps`, `s_volume_items`, `s_volume_chat`, `s_volume_hitsound`), new competitive HUD/MP cvars, keybinds (`+zoom`, `zoomtoggle`, `demo_bookmark`, `demo_bookmark_next`, `demo_bookmark_prev`), and **Create Server & Bots** **Competitive Ruleset** (`Open`/`Standard`/`Strict`) + **Server Antilag** (`Off`/`On (200ms max)`) rows, with matching `docs/CVARS.md` documentation.

### Round 2 Verification Evidence
- **Automated Builds & Tests:** Clean `-Dwerror=true` Win64 & Win32 builds; sequential `meson test` **45 / 45 PASS** on Win64 and **45 / 45 PASS** on Win32 (including expanded `q2mp_comp_tests::test_extended_telemetry_bookmarks_macros`); `python -m pytest tests/ -q` **188 / 188 PASS**.
- **Live Round 2 Probes (`.tmp/q2mp_round2/`, Windowed `1280x720`, hardware Vulkan `Intel(R) Iris(R) Xe Graphics`):**
  - Win64 `fntech2.ded.exe` (`sv_comp_ruleset standard`, `sv_antilag 1`) emitted `\crule\standard:2fa` and `\antilag\1`; parallel vanilla `open` + `sv_antilag 0` server omitted both.
  - Win64 `fntech2-launcher.exe --preview servers --screenshot` rendered `[standard:2fa] [AL] fnTech2 Antilag Arena`.
  - Win64 `fntech2.exe` (`q2re`, Vulkan) verified **Create Server & Bots** (`vk_rmlui_host_comp.png`) and **Selected Server Inspector** (`Ruleset: standard:2fa [AL]`, `vk_rmlui_servers_al.png`).
  - Win32 `fntech2.exe` (classic `q2` retail `gamex86.dll`, Vulkan) verified `practice_start q2dm1` + `fntech2config.cfg` `weapcfg` reload with zero `Unknown command` errors, cyan `1.35x` crosshair override, Net Quality pill (`16ms +/-2 0% 10Hz`), Match Combat Stats strip (`DMG 0 K/D 0/0 STRK 0`), plus `comp_match.dm2` (`7,659 B`) recording/playback with auto-loaded `demos/comp_match.bm` (`41.02% Opening Fight`, `77.84% Mid Arena`), gold `scr_demobar` ticks + `[Mid Arena]` tooltip, unobstructed `[DEMO FREECAM]`, and `CASTER ROSTER` (`vk_demo_caster_bookmarks.png`).

## Quake Live-Style Icon Weapon Bar Unification (2026-12-20, on top of `2f82cd89`)

- **Removed temporary ASCII text strip (`scr_weapon_bar`):** Deleted `cm_draw_weapon_bar()` from `src/client/comp_mp.c`, switched `k_preset_competitive` (`src/client/presets.c`) to `cl_weapon_bar 1`, and unified all weapon bar controls around fnTech2's real icon-based `cl_weapon_bar` (`cl_weaponBar` alias) in `src/client/wheel.c`.
- **Quake Live Selection & Classic Q2 Support (`src/client/wheel.c`, `src/client/input.c`, `src/client/ui/q2pro.menu`, `src/client/ui_rmlui/rml_settings_catalog.cpp`):**
  - Extended `cl_weapon_bar` (`0` Disabled, `1` Left Vertical, `2` Right Vertical, `3` Bottom Horizontal, `4` Classic Timed Q3, `5` Timed Q2R Carousel) across classic `q2`, `q2-demo`, `q2-test`, `kmq2`, `aqtion`, `dday`, and `paintball2` using real retail weapon icons (`pics/w_*.pcx` with `pics/wheel/w_*.png` preference), live `cl.cgame_data.inventory[]` + viewmodel/pickup/ammo tracking, and automatic timed switch popups via `CL_WeaponBar_NotifyClassicSwitch()`.
  - Added Quake Live companion options `cl_weapon_bar_full` (`0` owned only, `1` full dimmed roster) and `cl_weapon_bar_low_ammo` (`0` off, `1` empty red, `2` empty red + low amber), stacked-ammo compact bottom horizontal tiles cleanly docked below Modern Competitive HUD cards (or above Classic HUD), top-chip vertical clearance, and automatic `scr_showkeys` left-offset when `cl_weapon_bar == 2`.
- **Verification:** Win64 `45 / 45` & Win32 `45 / 45` Meson tests, `188 / 188` Python tests (`tests/wheel_dof_source_tests.py` expanded), and live hardware Vulkan captures across all modes (`1` Left Owned + Full Spawn, `2` Right, `3` Bottom Center, `4` Timed Q3) on both Win32 classic `q2` (11 retail weapons) and Win64 `q2re` (20 weapons) with zero overlap or clipping.
