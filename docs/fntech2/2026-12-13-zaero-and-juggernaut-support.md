# Zaero and Juggernaut Commercial Expansion Support (2026-12-13)

- **Date**: 2026-12-13
- **Version**: `0.1.0`
- **Branch**: `feat/zaero-juggernaut-support` (based on `main` `960ccb3d`)
- **Platform / Compiler**: Windows 11 x64 (`MSVC 19.50.35724`, Meson `1.10.2`, `-Dwerror=true`)
- **GPUs verified**: Intel Iris Xe Graphics (OpenGL `win32wgl` GLSL backend) and NVIDIA GeForce RTX 4060 Laptop GPU (Vulkan)

## Architectural summary

Both *Quake II Mission Pack: Zaero* (Team Evolve, 1998) and *Juggernaut: The New Story for Quake II* (Canopy Games / Head Games, 1998) are commercial Quake II expansions layered over `baseq2/pak0.pak` (matching *The Reckoning* `xatrix` and *Ground Zero* `rogue`). They remain first-class expansions under the `q2` profile (and mod-aware under `q2re`, e.g. `zaereo`) rather than separate startup profiles, preserving unambiguous `com_gameProfile=auto` detection (`AGENTS.md` Invariant 2).

### Changes implemented

1. **Shared expansion helpers & `.ent` validation (`inc/common/q2_expansions.h`, `src/common/q2_expansions.c`)**:
   - Mod recognition and friendly titles for `zaero`, `zaereo`, `juggernaut`, `jugfull`, `jugg`, `jug`, and `canopy`.
   - Mod-aware co-op end-screen restart (`victory.pcx` and Juggernaut's `jugend.pcx` -> `zbase1`, `base1`, `jug1`, `xswamp`, `rmine1`) wired into `src/server/init.c`.
   - Bounded BSP `worldspawn` `"message"` extraction and Yamagi/Q2PRO CRC-16 + strict external `.ent` validator (rejecting empty, oversized `> 4 MiB`, embedded NUL, unbalanced `{}`/quotes, missing key values, and out-of-range `"model" "*N"` inline submodels while permitting `//` comments).
2. **VFS `.cin` streaming from archives (`src/client/cin.c`)**:
   - Replaced whole-file `FS_LoadFile` VFS buffering with streaming `FS_OpenFile` / `FS_Read` / `FS_Seek` / `FS_CloseFile` via custom `AVIOContext`, avoiding `MAX_LOADFILE` (`EFBIG`) failures and multi-megabyte RAM spikes.
   - Loose files (`FS_TYPE_REAL`) remain highest priority; VFS fallback is enabled for `.cin` (`AV_CODEC_ID_IDCIN`) across all profiles (fixing `zaero/pak0.pak:video/elogo.cin`, `video/zlogo.cin`, and `baseq2/pak0.pak:video/idlog.cin`) and `.roq` for Blendo `.pk3` profiles while keeping `.ogv`/`.mkv`/`.mp4` strictly `FS_TYPE_REAL`.
3. **Yamagi-compatible `.ent` mapfixes (`inc/common/cmodel.h`, `src/common/cmodel.c`)**:
   - Added archived `sv_entfile` (default `1`), falling back to `maps/<map>@<crc>.ent` then `maps/<map>.ent` on non-Q1 profiles when `map_override_path` is empty.
   - When the loaded BSP belongs to the active mod directory (e.g., retail Juggernaut's `jugfull/maps/base1.bsp`), unhashed `<path>/<mapname>.ent` fallback is restricted to `FS_PATH_GAME` so an unhashed `baseq2/maps/base1.ent` never bleeds onto a mod's replacement map, while CRC-hashed `@<crc>.ent` files continue to match strictly by entity-lump CRC-16.
   - Every external `.ent` file is validated via `CM_ValidateExternalEntityString` against the loaded BSP's `nummodels`; invalid files log a warning and fall back cleanly to the embedded BSP entity lump.
4. **Zaero classic sound-table overflow resilience (`src/server/game.c`, `src/server/main.c`, `src/server/init.c`)**:
   - Added `sv_allow_index_overflow` (`0` = auto, `1` = allow all, `-1` = strict `ERR_DROP`). Auto mode protects classic `q2` + `zaero` against 256-sound configstring exhaustion on dense hubs (`zdef1`, `zdef4`, `ztomb1`, `ztomb3`) with retail `gamex86.dll` (compiled without `CACHE_SOUND`), logging a warning and returning `0` instead of dropping the server.
5. **`gl_polyblend` userinfo, CD track 1 silence, safe `mod_switch` config fallback, CLI shortcuts, and KMQuake2 ABI honesty**:
   - `src/client/main.c` (`CL_SyncModUserinfo`): keeps `CVAR_USERINFO` on `gl_polyblend` strictly while classic `zaero` is active (without touching renderer code) and strips it when leaving `zaero`.
   - `src/client/sound/ogg.c`: treats numeric CD track `1` as silence on `q2` (CD-ROM data track, fixing Zaero `zdm6`).
   - `src/common/files.c`: loads `fntech2config.cfg` with `FS_TYPE_REAL | FS_PATH_ANY` after `default.cfg` so live `mod_switch` into a mod without its own config restores base user bindings and `vid_fullscreen 0` instead of letting mod `default.cfg` (`unbindall`, `vid_fullscreen 1`) clobber them.
   - `src/common/files.c` & `src/common/gamedll.c`: matches candidate mod DLLs against `Com_GameManagerNativeModuleFilename`, flagging `kmq2game*` modules under classic `q2` honestly as `kmq2 ABI` in UI and emitting an actionable ABI diagnostic in `GameDll_Load`.
   - `src/common/common.c`: added `-zaero` and `-juggernaut` / `-jugfull` / `-jugg` / `-jug` CLI shortcuts (`-juggernaut` probes existing `juggernaut`/`jugfull`/`jugg`/`jug`/`canopy` folders under `basedir`).
6. **Curated `MapDB`, menus, RmlUi, and `fntech2-launcher` (`src/common/mapdb.c`, `src/client/ui/q2pro.menu`, `src/client/ui_rmlui/`, `src/launcher/launcher_catalog.cpp`)**:
   - Added curated Zaero (14 SP units + 6 DM maps verified from retail `pak0.pak`/`pak2.pak`) and Juggernaut (21 SP maps `base1` `"THE DESCENT"` -> `jug2` `"ICE CAVES"` -> ... -> `jug21` `"Bauth Chamber"` + 4 DM maps `jdm1`, `jdm2`, `jdm4`, `jdm5`, verified directly from the retail 1998 CD `target_changelevel` graph) fallbacks with bounded BSP `worldspawn` `"message"` title extraction; expanded `mapdb_episode_t.command` to 64 bytes.
   - Added 9 Zaero weapon/item bindings (`Flare Gun`, `Sniper Rifle`, `Sonic Cannon`, `Push`, `Visor`, `Plasma Shield`, `IRED`, `EMPNuke`, `A2K`) to `src/client/ui/q2pro.menu`.
   - Updated Modern RmlUi `Host_EnumMods()` to enumerate installed mods dynamically via `FS_ListMods()` (with arch/ABI tags) and `load_mod` to invoke `mod_switch`.
   - Updated `fntech2-launcher` display names, `ManualProbeOrder()` climb-out for expansion subfolders, and campaign map sorting for Zaero and Juggernaut.

## Build & automated test results

- **Win64 (`meson/build/win64-dev`, `-Dwerror=true`)**: Clean build (`fntech2.exe`, `fntech2.ded.exe`, `fntech2-launcher.exe`); **`18 / 18`** Meson tests pass (including new `zaero_juggernaut_compat_tests` and extended `launcher_core_tests`).
- **Win32 (`meson/build/win32-dev`, `-Dwerror=true`)**: Clean build (`fntech2.exe`, `fntech2.ded.exe`, `fntech2-launcher.exe`); **`18 / 18`** Meson tests pass.
- **Python suite (`pytest`)**: **`86 / 86`** passed (including `core_pacing_isolation_source_tests`, `docs_links_tests`, `generate_docs_tests`, `roadmap_contract_tests`, `q2_defacto_gates_tests`).

## Runtime verification evidence

### Retail Zaero (full legitimate retail assets, Win32 x86)

Fixture: read-only `baseq2` (`E:\Games\q2Clean\baseq2`) + full retail Zaero (`E:\_SOURCE\_ASSETS\Zaero`: `pak0.pak` 958 files, `pak1.pak` 1 file, `pak2.pak` 12 files, retail `gamex86.dll` 461,312 B x86, loose `video/intro.cin` & `video/outro.cin`, sprites).

- **20/20 map sweep (`fntech2.ded.exe -zaero`)**: All 14 SP maps (`zbase1`, `zbase2`, `zdef1`–`4`, `zwaste1`–`3`, `ztomb1`–`4`, `zboss`) and all 6 DM maps (`zdm1`–`6`) loaded cleanly with retail `zaero/gamex86.dll` and `sv_allow_index_overflow = 0`.
- **VFS `.cin` streaming**: `map *elogo.cin+zlogo.cin+zbase1` streamed both `video/elogo.cin` (`1.0 MB`) and `video/zlogo.cin` (`4.1 MB`) directly from `zaero/pak0.pak` with zero `Couldn't load` errors and transitioned cleanly into `zbase1` ("Outer Perimeter"); `newgame` likewise streamed `elogo.cin` and advanced to loose `video/intro.cin`.
- **OpenGL & Vulkan rendering**: Verified via engine `screenshotpng` captures on `zbase1`, `zdef1` (Visor HUD `Tracking Shield Generator` + countdown `29` + icon, Sniper Rifle on Vulkan & Sonic Cannon on OpenGL), `ztomb1`, `zboss`, and `zdm1`.
- **Retail demos**: All four retail Protocol `31` demos (`zdemo1.dm2`–`zdemo4.dm2`) played cleanly.
- **Audio (`zdm6` CD track 1)**: Confirmed track `1` maps to silence on `q2`.
- **Classic save/load**: Cross-process retail classic save (`save zaero_rt` on `zbase1` -> restart -> `load zaero_rt`) restored `zbase1` cleanly.
- **Live Vulkan `mod_switch`**: Switched `baseq2 -> zaero -> jugfull -> baseq2`; confirmed custom keybind (`bind k`) and `vid_fullscreen 0` survived `zaero/default.cfg`, while `gl_polyblend 1` appeared in `userinfo` strictly while in `zaero` and cleared upon leaving.
- **Multiplayer interop**: `fntech2.exe` connected to `fntech2.ded.exe` on `zdm1` ("Abandoned Stronghold") over both vanilla Protocol `34` and Q2PRO Protocol `36`.
- **UI & KMQuake2 ABI honesty**: Classic **Mods & Expansions**, Classic **Weapon Bindings** (all 9 Zaero items), and Modern RmlUi **Mods** & **Zaero Campaigns** (20 maps in authentic unit order) verified via screenshots; KMQuake2-only `zaero_kmq2` (`kmq2gamex86.dll` / `kmq2gamex64.dll`) displayed `kmq2 ABI` in UI and logged the explicit KMQuake2 ABI diagnostic in `GameDll_Load`.

### Retail Juggernaut (full legitimate 1998 retail USA CD, Win32 x86)

Fixture: read-only `baseq2` (`E:\Games\q2Clean\baseq2`) + unpacked retail 1998 USA CD (`Juggernaut (USA).bin`/`.cue` -> InstallShield 5 `DATA1.CAB` -> `JUGFULL/`: 25 loose `.bsp` maps, 766 custom `.wal` textures, 10 custom `.md2` models + skins, 48 skybox files `env1_`–`env4_`, 66 `.wav` sounds, 7 `.cin` movies `ntro.cin`/`end1.cin`/`end3.cin`/`end7.cin`/`end11.cin`/`end15.cin`/`end.cin`, 2 Protocol `26` `.dm2` demos, `pics/help.pcx` + `pics/jugend.pcx`, no custom DLL -> inherits `baseq2/gamex86.dll`) plus real Yamagi Quake II mapfixes (`jug13@7ed4.ent`, `jug19@a903.ent`) staged in isolated `homedir`.

- **25/25 retail map sweep (`fntech2.ded.exe -juggernaut`)**: All 21 SP campaign maps (`base1` `"THE DESCENT"` through `jug21` `"Bauth Chamber"`) and all 4 DM arenas (`jdm1`, `jdm2`, `jdm4`, `jdm5`) loaded cleanly via `-juggernaut` auto-resolving `jugfull/` and inheriting retail `baseq2/gamex86.dll`.
- **Real Yamagi `.ent` mapfixes & unhashed `base1.ent` isolation**: Retail `jug13.bsp` (exact CRC-16 `7ed4`) loaded `maps/jug13@7ed4.ent` and retail `jug19.bsp` (exact CRC-16 `a903`) loaded `maps/jug19@a903.ent`; retail `jugfull/maps/base1.bsp` cleanly ignored `baseq2/maps/base1.ent` with zero warning; malformed `.ent` rejection (`*999` out-of-range inline submodel) also verified in fixture and unit tests.
- **Co-op `jugend.pcx` loop**: Verified `map jugend.pcx` in co-op mode sets `nextserver` to `gamemap "!*base1"`.
- **OpenGL & Vulkan rendering + custom assets**: Verified via engine `screenshotpng` captures on `base1` (`"THE DESCENT"`, Vulkan & OpenGL), `jug2` (`"ICE CAVES"`), `jug3` (`"THE JUNGLE"` with custom Chimp/Yeti monster), `jug13` (`"THE CIVIC CENTER"` with `jug13@7ed4.ent`), `jug19` (`"THE HEART OF DARKNESS"` with `jug19@a903.ent`, custom Behemoth monsters, and custom Blender weapon viewmodel/worldmodel), `jug21` (`"Bauth Chamber"`), and `jdm1` (`"JUGDM1"`, OpenGL).
- **Retail `.cin` & Protocol `26` demos**: Verified `map *ntro.cin+base1` plays retail `video/ntro.cin` into `base1` (`"THE DESCENT"`), and both retail Protocol `26` demos (`demos/demo1.dm2`, `demos/demo2.dm2`) play cleanly.
- **Classic save/load, Modern RmlUi & Multiplayer**: Cross-process save/load on retail `jug13` (`jug13@7ed4.ent` active) restored cleanly; Modern RmlUi Campaigns displayed all 25 retail maps in exact `base1` -> `jug2`..`jug21` -> `jdm1`..`jdm5` progression with live-extracted BSP worldspawn titles; live Protocol `34` & `36` MP connections succeeded on both `jdm1` and `jug13`.

### Non-regression

- Win64 `fntech2.ded.exe` (`q2re`, retail `game_x64.dll`, `base1`) and Win32 `fntech2.ded.exe` (`q2`, retail `baseq2/gamex86.dll`, `base1`) verified clean.
