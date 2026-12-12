# 2026-12-12 — D-Day: Normandy Standalone Support & `game3_proxy` Multi-Profile Generalization

## Scope

Added full immutable startup profile, engine, filesystem, launcher, and ABI
support for **D-Day: Normandy** (`dday`, aliases `dday-normandy`,
`ddaynormandy`, `normandy`), the standalone GPL-2.0-or-later WWII tactical FPS
built on Q2PRO (`PowaBanga/DDaynormandyFPS`, `coringao/dday-normandy`, and
`InFerYes/dday`, upstream `CONFIG_GAME_BASE=dday` / `CONFIG_GAME_DEFAULT=dday`).

- **Base commit**: `a4259c1facfd7904d1e6cb290093f9de045f1d3a` (`q2proto`
  submodule clean at `17cdce41baa1032dee9e79cfe2f110a90f7b13e8`).
- **Host / toolchain**: Windows 11, Visual Studio 18 Insiders (MSVC
  `19.50.35724`, Meson + Ninja), Intel Iris Xe (OpenGL) / NVIDIA RTX 4060
  (Vulkan), OpenAL Soft WASAPI.
- **Stable build executables**:
  - Windows x64 (`win64-dev`): `meson/build/win64-dev/fntech2.exe`,
    `meson/build/win64-dev/fntech2.ded.exe`,
    `meson/build/win64-dev/fntech2-launcher.exe`
  - Windows x86 (`win32-dev`, `-Dwerror=true`):
    `meson/build/win32-dev/fntech2.exe`, `meson/build/win32-dev/fntech2.ded.exe`,
    `meson/build/win32-dev/fntech2-launcher.exe`
- **Permitted GPL compatibility inputs**:
  - `InFerYes/dday` (`7ebe713077fcd5841bb5ec6135c4a745165749e5`, GPL-2.0-or-later,
    all 8 WWII factions `usa`/`grm`/`rus`/`gbr`/`jpn`/`usm`/`ita`/`pol` + built-in
    AI bots) and upstream `PowaBanga/DDaynormandyFPS` configuration/entity contracts.
  - Compiled real 64-bit `gamex86_64.dll` (`733,696 B`) and 32-bit
    `gamex86.dll` (`609,280 B`) directly from `InFerYes/dday` into a disposable
    standalone `.tmp/rt-dday-fixture/dday/` fixture (zero `baseq2/` directory),
    plus a `.tmp/rt-dday-realdll-fixture/dday/` fixture containing only
    `gamex86_64.real.dll`.

## Implemented architecture and compatibility fixes

1. **Profile catalog, deterministic `dday/` probing & ABI policies
   (`inc/common/game_profile.h`, `src/common/game_profile.cpp`,
   `src/common/game_profile_engine.c`)**:
   - Registered `FNTECH2_TITLE_DDAY` and `FNTECH2_PROFILE_DDAY` (`key = "dday"`,
     aliases `dday-normandy`/`ddaynormandy`/`normandy`, `base_game = "dday"`,
     `config_file = "fntech2_dday.cfg"`,
     `server_config_file = "fntech2_dday_server.cfg"`,
     `discovery_mode = FNTECH2_DISCOVERY_EXPLICIT`,
     `module_abi = FNTECH2_MODULE_ABI_DDAY`, `archive_flags = PAK | PKZ`,
     `preferred_protocol = 36`, protocols `26`–`37` / `3434`–`3436`, strict
     isolation from `q2re` `1038`/`2022`/`2023`, `q2-test` `25`, and `tfol` `57`).
   - Added `ClassifyDDayDir()` probing loose D-Day markers
     (`maps/dday1..2.bsp`, `inland1.bsp`, `invade1.bsp`, `soviet1.bsp`,
     `ents/dday1..2.ent`, `cfg/dday1.cfg`, `players/usa/`, `players/grm/`,
     `models/weapons/{usa,grm,v_binoculars}/`, `pics/a_{m1,m98k,bar,mp40}.pcx`)
     and `.pak`/`.pkz` archive entries strictly when `baseq2/` yields no
     recognized installation — preserving classic Quake II + `dday/` mod
     installations as `q2` and flagging mixed standalone `action/` + `dday/`
     installations as `AMBIGUOUS`.
   - Advertised cross-platform native module naming including upstream
     `InFerYes/dday` `game<arch>.real.<ext>` fallback (`gamex86_64.dll` ->
     `gamex64.dll` -> `gamex86_64.real.dll` -> `gamex64.real.dll`,
     `gamex86.dll` -> `gamex86.real.dll`, `gamex86_64.so` ->
     `gamex86_64.real.so`, `gamei386.so` -> `gamei386.real.so`).
2. **Engine integration (`src/common/gamedll.c`, `src/common/mapdb.c`,
   `src/server/game3_proxy/game3_proxy.c`, `src/server/main.c`,
   `src/server/save.c`, `src/client/screen.c`, `src/refresh/images.c`)**:
   - Extended `src/common/gamedll.c` to support `dday/<platform>/` subfolders
     and `.real.dll` architecture mismatch diagnostics.
   - Generalized `MapDB_PopulateStandaloneMapsFallback()` in `src/common/mapdb.c`
     and added `MapDB_PopulateDDayFallback()` scanning installed `maps/*.bsp`.
   - Extended `game3_proxy.c`'s `longjmp`-safe scoped `basedir` CWD guard to
     `Com_GameIsDDay()` (and `+set game dday`) across `Init`, `Shutdown`,
     `SpawnEntities`, `ClientConnect`, `ClientBegin`, `ClientDisconnect`,
     `ClientCommand`, `RunFrame`, and `ServerCommand` so D-Day's relative stdio
     paths (`dday/motd.txt`, `dday/ents/*.ent`, `dday/campaigns/`,
     `dday/navigation/`, `dday/lastmaps.txt`, and legacy faction DLL loads)
     resolve cleanly from external `+set basedir` installations.
   - Defaulted `sv_fps` to stock `10 Hz` for `dday`, enabled classic save
     handling in `save.c`, and enabled optional crosshair and missing-palette
     fallback protection in `screen.c` and `images.c`.
3. **Launcher & unit tests (`src/launcher/launcher_catalog.cpp`,
   `src/launcher/launcher_icons.cpp`, `tests/game_profile_tests.cpp`,
   `tests/launcher_core_tests.cpp`)**:
   - Added procedural olive-drab WWII Allied invasion star-in-circle emblem
     (`EmblemKind::DDay`), `dday/<platform>/` host module detection, and
     `"D-Day: Normandy (dday)"` mod display name.
   - Expanded `game_profile_tests` (`8` profiles, `6` titles, `.real.dll`/`.real.so`
     naming, standalone `.pak`/loose `dday/` probing, classic Q2+`dday/`
     non-collision, mixed `action/`+`dday/` ambiguity, corrupt `dday/pak0.pak`
     rejection, protocol/archive isolation) and `launcher_core_tests`.

## Verification evidence

- **Automated tests**:
  - `win32-dev` (`-Dwerror=true`): `12 / 12` Meson C/C++ suites PASS.
  - `win64-dev`: `12 / 12` Meson C/C++ suites PASS.
  - `pytest tests/`: `71 / 71` Python contract, doc-link, doc-generation, and
    source tests PASS.
- **Live runtime, renderer & protocol probes** (all against standalone
  `.tmp/rt-dday-fixture/` with zero `baseq2/` folder, isolated `.tmp/` home
  directories, `+set vid_fullscreen 0 +set in_enable 0 +set in_nograb 1`, and
  engine `screenshotpng` captures):

| Probe | Build / Arch | Native Module | Outcome (observed) |
| --- | --- | --- | --- |
| Win64 dedicated (`com_gameProfile auto`, `q2dm1`, `gameList`) | `win64-dev` (x64) | `dday/gamex86_64.dll` (64-bit `InFerYes/dday`) | **PASS** (`RC=0`) — auto-detected `dday`, mounted `dday/pak0..1.pak`, listed all 8 profiles, clean shutdown. |
| Win64 dedicated `.real.dll` fallback (`base1`) | `win64-dev` (x64) | `dday/gamex86_64.real.dll` | **PASS** (`RC=0`) — loaded `.real.dll` fallback, advertised `dll_version Dday 5.066`, `gamedir dday`, `gamename dday`, `protocol 36`. |
| Win32 dedicated (`com_gameProfile auto`, `q2dm1`) | `win32-dev` (x86) | `dday/gamex86.dll` (32-bit `InFerYes/dday`) | **PASS** (`RC=0`) — auto-detected `dday`, loaded 32-bit `gamex86.dll`, `gamedir dday`, `protocol 36`. |
| Win64 OpenGL client (`q2dm1`, `dday/ents/q2dm1.ent`, `dday/motd.txt`) | `win64-dev` (x64) | `dday/gamex86_64.dll` | **PASS** (`RC=0`) — rendered Team Selection Menu (`Allies`/`Axis`), Class Selection Menu (`Infantry`..`Flamethrower`), spawned Infantry with live HUD (`100+` health, `8` ammo) and centered `dday/motd.txt`, OpenAL Soft active (`dday_x64_gl_teammenu.png`, `dday_x64_gl_classmenu.png`, `dday_x64_gl_ingame_motd.png`). |
| Win64 Vulkan client (`q2dm1`, Team Selection Menu) | `win64-dev` (x64) | `dday/gamex86_64.dll` | **PASS** (`RC=0`) — native Vulkan rendered pixel-consistent `q2dm1` + `D-DAY: NORMANDY` Team Selection Menu + `dday/motd.txt` (`dday_x64_vk_teammenu.png`). |
| Win32 OpenGL client (`base1` + `bots 2`) | `win32-dev` (x86) | `dday/gamex86.dll` | **PASS** (`RC=0`) — joined Axis Infantry on `base1` with 32-bit native DLL (`dday_x86_gl_base1.png`). |
| Live Win64 dedicated (`UDP 27988`) ↔ Win64 OpenGL client (Protocol `36`) | `win64-dev` (x64) | `dday/gamex86_64.dll` | **PASS** (`RC=0`) — connected over Q2PRO Protocol `36` with `0` redundant `FS_Restart`, joined Axis Infantry, exchanged live chat `grm DDayX64: DDay_proto36_x64_ok` (`dday_x64_mp_proto36.png`). |
| Non-regression (`aqtion` Win64, `q2` Win32, `q2re` Win64 dedicated) | `win64-dev` / `win32-dev` | native profile DLLs | **PASS** (`RC=0`) — `auto` selected `aqtion`, `q2`, and `q2re` cleanly. |

## Honest limitations and open items

- **Full upstream standalone `DDaynormandyFPS` asset pack & public servers**:
  Runtime evidence uses compiled GPL `InFerYes/dday` `gamex86_64.dll`/`gamex86.dll`
  paired with authentic `dday/ents/*.ent` and `dday/motd.txt` over `q2Clean`
  BSPs rather than the full 1.4 GB `DDaynormandyFPS` map/weapon/player asset
  pack. Live verification against a user-supplied full D-Day: Normandy
  standalone install (WWII weapon/player MD2s, sniper scopes, campaigns,
  objectives, and public D-Day servers) remains open.
