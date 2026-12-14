# BOT-02: Bot Combat, Gametype Breadth, Classic Profile Support, and Start Server UI

- **Date:** 2026-12-14
- **Roadmap task:** `BOT-02` ([`docs/fntech2/roadmap/bots-and-nav.md`](roadmap/bots-and-nav.md))
- **Base commit:** `916a93d4` (`q2proto` `17cdce41baa1032dee9e79cfe2f110a90f7b13e8`)
- **Host:** Windows 11, NVIDIA GeForce RTX 4060 Laptop GPU, Win64 MSVC `19.50` (VS 18 Insiders) and Win32 MSVC `19.44` (VS 2022 Community), built with `-Dwerror=true`
- **Machine-readable companion:** [`2026-12-14-bot02-gametype-classic-and-menu.json`](2026-12-14-bot02-gametype-classic-and-menu.json)

## Scope and architectural summary

This slice closes `BOT-02` without altering any frozen game DLL ABI (`inc/shared/game.h`, `game3_proxy`, or `q2proto`):

1. **Classic `q2`, `q2-demo`, and official mission pack (`xatrix`, `rogue`, `ctf`) support:**
   - Verified model/item/ammo/projectile paths against retail `baseq2/pak0.pak`, `xatrix/pak0.pak`, `rogue/pak0.pak`, and `ctf/pak0.pak`, fixing `items/adrenal`, `items/armor/screen`, Xatrix Ionripper (`g_boom`) / Phalanx (`v_shotx`/`g_shotx`) / Quadfire / Mag Slugs (`objects/ammo`), Rogue Chainfist (`v_chainf`, matched before `v_chain`) / Prox Launcher (`v_plaunch`, matched before `v_launch`) / Plasma Beam (`v_beamer`) / Disruptor (`v_dist`) / Double Damage / Spheres / Rogue ammo / rotating-pickup vs. live-mine (`EF_ROTATE`) distinction, and Threewave CTF Tech runes (`ctf/resistance`, `ctf/strength`, `ctf/haste`, `ctf/regeneration`) in [`src/server/bot_bridge.c`](../../src/server/bot_bridge.c).
   - Fixed classic Threewave CTF spectator detection (Threewave CTF reuses stat index `17` for `STAT_CTF_TEAM1_PIC`, colliding with `STAT_SPECTATOR`) and classic team inference (`bridge_classic_client_team` reads `CS_PLAYERSKINS` `/ctf_r` / `/ctf_b` rather than `userinfo` `ctf_team`, ensuring `bridge_alloc_bot_slot` always issues `team red` / `team blue` via `ClientCommand` and bots actually leave the join menu and play).
   - Added per-life classic weapon ownership and empty-weapon memory (`UpdateClassicWeaponMemory`, `classic_weapon_mask`, `STAT_PICKUP_STRING` parsing) in [`inc/server/bot_api.h`](../../inc/server/bot_api.h), [`src/bot/bot_manager.cpp`](../../src/bot/bot_manager.cpp), and [`src/bot/bot_weapons.cpp`](../../src/bot/bot_weapons.cpp) so classic bots switch across all picked-up base and mission-pack weapons via `ClientCommand("use ...")` while respecting Rogue's underwater Plasma Beam discharge guard.
   - Exposed healthy status for live classic `SVF_MONSTER` edicts (`health = 100`, `takes_damage = true` when `!is_rerelease` and `!SVF_DEADMONSTER`) so classic Co-op bots target and kill Strogg monsters across `base1`, `xswamp`, and `rmine1`.
2. **Gametype breadth, hazard recovery, item timing, and frame-budget stability:**
   - Fixed `kEfFlag1`/`kEfFlag2` bit shifts (`BIT(18)`/`BIT(19)`, matching [`inc/shared/shared.h`](../../inc/shared/shared.h)) in [`src/bot/bot_objective.cpp`](../../src/bot/bot_objective.cpp) and [`src/bot/bot_manager.cpp`](../../src/bot/bot_manager.cpp), plus extended `q2re`/WORR flag classnames (`item_flag_team_red`, `item_flag_team_blue`, `team_CTF_redflag`, `team_CTF_blueflag`).
   - Added extended `q2re` gametype detection (MMREX `g_factory` / `g_gametype` and WORR `g_gametype`), team-ID normalization (`bridge_uses_worr_team_enum` / `bridge_normalize_team_id`), Freeze Tag frozen-player recognition (`PM_FREEZE`, `EF_COLOR_SHELL` + blue/green shell, and MMREX frozen `PM_SPECTATOR` + `SOLID_BBOX` + `SVFL_NO_TARGET` without `SVFL_IS_SPECTATOR`), Freeze Tag `RescueFrozen` (`role=thaw`) braking and `BOT_BUTTON_USE` pulsing, and Co-op/Horde active monster hunting (`Priority 6b` in [`src/bot/bot_tactics.cpp`](../../src/bot/bot_tactics.cpp)).
   - Hardened lava/void hazard avoidance in [`src/bot/bot_movement.cpp`](../../src/bot/bot_movement.cpp) with a dual near-step (`24u`) + momentum-carry floor probe and active counter-braking against horizontal velocity at hazard rims, and added a per-bot `replanCooldownUntil` throttle in [`src/bot/bot_tactics.cpp`](../../src/bot/bot_tactics.cpp) that reduced `rmine1` Co-op `p95` from `34.50 ms` (`2,302` field searches) down to `1.50 ms` (`234` field searches).
3. **One-click Start Server UI (`fntech2.menu` and RmlUi `multiplayer.rml`):**
   - Added `bot_startCount`, `_ui_start_rules`, `addbots <count> [skill]`, and `bot_startmatch` (using `Cbuf_InsertText` so `map` and `addbots` execute immediately in sequence on dedicated servers and defer cleanly past reconnect on listen servers) in [`src/server/bot_bridge.c`](../../src/server/bot_bridge.c), with `bot_skill` aligned to integer tiers `1..5` across both menus.
   - Exposed `rules`, `bot count`, `bot skill`, `bot auto-fill`, and one-click `begin game!` (`forcemenuoff; bot_startmatch`) in [`src/client/ui/q2pro.menu`](../../src/client/ui/q2pro.menu) (`fntech2.menu`).
   - Synchronized [`src/client/ui_rmlui/assets/multiplayer.rml`](../../src/client/ui_rmlui/assets/multiplayer.rml) and [`src/client/ui_rmlui/rml_runtime.cpp`](../../src/client/ui_rmlui/rml_runtime.cpp) with live cvar refresh on open, `Rules`, `Bot Skill` tier labels, `Bot Auto-Fill`, `ui_modern_open startserver`, and fixed a pre-existing bug where `start_server` emitted `addbot <skill_int>` instead of `bot_startmatch`.
4. **Zero-interference guarantee when bots are disabled (`bot_enable 0`):**
   - Guarded `SV_AddBot_f`, `SV_AddBots_f`, `SV_Bot_PreFrame`, `SV_Bot_PostFrame`, `SV_Bot_OnSound`, `SV_Bot_OnChat`, `SV_Bot_OnMapChanged`, `BotCore::OnMapLoad` (forces lazy nav off), `BotCore::AddBot`, and `BotCore::PreFrame` (skips dynamic nav / manager tick when `activeCount == 0 && min_clients <= 0`).

## Build and automated test verification

| Check | Target / Architecture | Result |
| --- | --- | --- |
| `ninja -C meson/build/win64-dev fntech2.exe fntech2.ded.exe bot_core_tests.exe bot_nav_tests.exe bot_combat_tests.exe rmlui_core_tests.exe` | Windows x64 (MSVC `19.50`, `-Dwerror=true`) | PASS |
| `ninja -C meson/build/win32-dev fntech2.exe fntech2.ded.exe bot_core_tests.exe bot_nav_tests.exe bot_combat_tests.exe rmlui_core_tests.exe` | Windows x86 (MSVC `19.44`, `-Dwerror=true`) | PASS |
| `meson test -C meson/build/win64-dev bot_core_tests bot_nav_tests bot_combat_tests rmlui_core_tests` | Windows x64 | `4 / 4` PASS |
| `meson test -C meson/build/win32-dev bot_core_tests bot_nav_tests bot_combat_tests rmlui_core_tests` | Windows x86 | `4 / 4` PASS |
| `pytest tests/bot_breadth_source_tests.py` | Source & menu contract suite | `3 / 3` PASS |

New C++ unit tests in [`tests/bot_combat_tests.cpp`](../../tests/bot_combat_tests.cpp) cover `TestCtfFlagsAndExtendedModes` (`EF_FLAG1`/`EF_FLAG2` bit shifts, extended flag classnames, Freeze Tag `RescueFrozen` & `IsHostile` skip, Co-op/Horde monster targeting, `ItemRespawnTracker` weapon-stay/respawntime) and `TestClassicWeaponMemoryAndZeroInterference` (classic `classic_weapon_mask` weapon switching, underwater Rogue `PlasmaBeam` guard, and `bot_enable 0` zero-interference).

## Live headless qualification matrix (`fntech2.ded`)

All 19 scenarios ran with isolated `.tmp/bot02-qual/<scenario>/` home directories against legitimate read-only Steam `Quake 2` / `Quake 2/rerelease` installations and `.tmp/rt-q2demo-fixture`, recording `0` crashes, `0` `Z_LeakTest` leaks, and `p95 <= 1.75 ms` across every scenario:

| Scenario | Profile / Game / Arch | Maps | Bots | `p95` Think (ms) | LOS Traces | Paths / Fields | Observed Outcomes |
| --- | --- | --- | ---: | --- | ---: | --- | --- |
| `q2re_dm` | `q2re` / `baseq2` / x64 | `q2dm1`, `q2dm8` | 8 | `1.00`, `1.00` | 16,514 | 93 / 250 | Active FFA combat, rocket/grenade kills, clean `gamemap` transition |
| `q2re_tdm` | `q2re` / `baseq2` / x64 | `q2dm1` | 8 | `1.00` | 10,836 | 34 / 167 | Balanced Red (`1`) + Blue (`2`) teams active, `combat`/`item`/`roam` |
| `q2re_ctf` | `q2re` / `baseq2` / x64 | `q2ctf1`, `q2ctf4` | 8 | `1.00`, `1.25` | 0 | 1,273 / 183 | Balanced Red/Blue teams with `attack`, `defend`, and `free` roles |
| `q2re_freezetag` | `q2re` / `baseq2` / x64 | `q2dm1` | 8 | `1.00` | 15,574 | 124 / 169 | Live combat froze 5 bots (`frz=1`, `hp=1`); surviving Red allies entered `role=thaw` |
| `q2re_horde` (dedicated) | `q2re` / `baseq2` / x64 | `q2dm1` | 4 | `0.50` | 0 | 0 / 0 | Bots spawn solid on team `1`; MMREX Horde immediately ends Wave 1 without a human fighter (see listen-server run below) |
| `q2re_coop_campaigns` | `q2re` / `baseq2` / x64 | `base1`, `xswamp`, `rmine1` | 4 | `1.50`, `1.75`, `1.50` | 16,382 | 16 / 234 | Active Co-op monster acquisition across all 3 campaigns; replan throttle cut `rmine1` `p95` from `34.5 ms` to `1.5 ms` |
| `q2re_mission_dm` | `q2re` / `baseq2` / x64 | `xdm1`, `rdm1` | 6 | `1.00`, `0.75` | 12,653 | 58 / 194 | Mission-pack DM combat (`combat`, `item`, `retreat`, `roam`) across `gamemap` |
| `q2re_startmatch_oneclick` | `q2re` / `baseq2` / x64 | `q2dm1` | 4 → 6 | `1.00` | 3,413 | 18 / 41 | One-click `bot_startmatch` raised `maxclients`, added 4 bots immediately, auto-filled to 6 via `bot_minClients 6` |
| `q2re_disabled_zero_interference` | `q2re` / `baseq2` / x64 | `q2dm1` | 0 | `0.00` | 0 | 0 / 0 | `0` profiler samples, `nav_ready=no`, `addbot`/`addbots` rejected with `"Bots are disabled"` |
| `q2_classic_dm` | `q2` / `baseq2` / x86 | `q2dm1`, `q2dm8` | 8 | `1.00`, `1.25` | 12,908 | 269 / 590 | `+9/-1` frags across SSG, Chaingun, Rocket Launcher, Blaster via `ClientCommand("use ...")` |
| `q2_classic_coop` | `q2` / `baseq2` / x86 | `base1` | 4 | `1.00` | 282 | 14 / 101 | `+1/-0` Strogg monster frag in retail 32-bit `gamex86.dll` Co-op |
| `q2_classic_xatrix_dm` | `q2` / `xatrix` / x86 | `xdm1` | 6 | `0.75` | 4,461 | 70 / 152 | `+5/-0` frags on retail `xatrix/gamex86.dll` |
| `q2_classic_xatrix_coop` | `q2` / `xatrix` / x86 | `xswamp` | 4 | `1.25` | 1,685 | 20 / 96 | `+2/-0` Strogg monster frags on retail `xatrix/gamex86.dll` |
| `q2_classic_rogue_dm` | `q2` / `rogue` / x86 | `rdm1`, `rmine1` | 6 | `0.75`, `1.00` | 1,183 | 22 / 278 | `+2/-0` frags, `0` lava suicides on `rmine1` after trench probe + counter-brake tuning (down from 3) |
| `q2_classic_rogue_coop` | `q2` / `rogue` / x86 | `rmine1` | 4 | `1.50` | 2,978 | 18 / 135 | `+3/-0` Strogg monster frags on retail `rogue/gamex86.dll` |
| `q2_classic_ctf` | `q2` / `ctf` / x86 | `q2ctf1`, `q2ctf4` | 8 | `1.25`, `1.25` | 507 | 727 / 305 | All `8/8` bots joined RED/BLUE teams (`team red`/`team blue`), picked up armor/Megahealth, assigned `attack`/`defend`/`free` |
| `q2_classic_startmatch_oneclick` | `q2` / `baseq2` / x86 | `q2dm1` | 4 → 6 | `0.75` | 1,868 | 29 / 118 | One-click `bot_startmatch` + `bot_minClients 6` auto-fill on Win32 classic `gamex86.dll` (`+3/-0` frags) |
| `q2_demo_profile` | `q2-demo` / `baseq2` / x86 | `base1` (DM + Co-op) | 6 / 4 | `1.00`, `1.25` | 3,506 | 47 / 247 | `+2/-0` frags, `0` lava deaths across DM and Co-op on `q2-demo` profile |
| `q2_classic_disabled_zero_interference` | `q2` / `baseq2` / x86 | `q2dm1` | 0 | `0.00` | 0 | 0 / 0 | `0` profiler samples, `nav_ready=no`, `addbot`/`addbots` rejected with `"Bots are disabled"` |

## Windowed client UI, listen-server, and demo non-regression checks (`fntech2`)

All client runs used `+set vid_fullscreen 0 +set vid_geometry 1280x720 +set s_enable 0`, isolated `.tmp/bot02-shots/<case>/` home directories, and in-engine `screenshotpng`:

- **`classic_startserver` (`q2re`, Win64, `ui_backend classic`):** Verified `pushmenu startserver` renders `initial map: q2dm1`, `rules: Deathmatch`, `max players: 12`, `bot count: 6`, `bot skill: Hardcore`, `bot auto-fill: 8 players`, and `begin game!` cleanly (`rc=0`, `0` leaks).
- **`modern_startserver` (`q2re`, Win64, `ui_backend modern`):** Verified `ui_modern_open startserver` renders the synchronized `Create Server & Bots` panel (`Rules: Deathmatch`, `Map: q2dm1`, `Max Players: 12`, `Bot Count: 6`, `Bot Skill: Hardcore (4)`, `Bot Auto-Fill: 8 players`, `Start Server`) (`rc=0`, `0` leaks).
- **`live_startmatch_q2re` (`q2re`, Win64 listen server):** One-click `bot_startmatch` (`bot_startCount 4`, `bot_minClients 6`) launched `q2dm1`, connected the local player in slot `0`, deferred and spawned 4 bots immediately, auto-filled the 5th bot (`6` total players), and ran active combat (`p95=0.750 ms`, `los_traces=1044`, `rc=0`, `0` leaks).
- **`live_horde_q2re` (`q2re`, Win64 listen server):** With a local human fighter connected (`slot 0`) and 3 bots added (`sv factory horde; gamemap q2dm1; addbots 3`), MMREX Horde started `Wave 1 of 12` (`Wave 1 has begun! LOCK AND LOAD!`, `3 Monsters`), and all 3 bots entered `goal=objective`, `role=horde`, `team=1`, `pm=0`, `solid=2` (`p95=0.750 ms` across 332 profiled frames).
- **`demo_nonregression_q2_disabled` and `demo_nonregression_q2_idle` (`q2`, Win32):** Retail `demo1.dm2` played back cleanly under both `bot_enable 0` (with `bot_minClients 8` ignored) and `bot_enable 1` (with `0` bots), recording `0` profiler samples, `nav_ready=no`, `0` searches, and `0` leaks (`rc=0`).

## Observed facts and known notes

- **MMREX Horde fighter requirement (observed retail/mod behavior):** Under the locally installed MMREX `game_x64.dll` Horde factory, a bot-only dedicated server with `0` human players immediately prints `DEFEATED! MATCH END: ALL FIGHTERS LOST!` at the end of Wave 1 countdown because the mod checks living human fighters; with at least one human player connected (verified in `live_horde_q2re`), Wave 1 starts normally and bots actively defend in `role=horde`.
- **`BOT-01` remains open:** Sustained long-duration soak / cold-vs-warm `.fnnav` cache qualification (`tests/bot_soak_test.py`) and malformed-map robustness evidence remain tracked under `BOT-01`.
