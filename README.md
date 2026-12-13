<div align="center">

<h1>fnTech2</h1>

### Unified modern source port for id Tech 2 games

<p>
  <a href="docs/fntech2/COMPATIBILITY.md"><img alt="Compatibility Status" src="https://img.shields.io/badge/Compatibility-In%20Progress-2563eb?style=for-the-badge"></a>
  <a href="#3-getting-started"><img alt="Quick Start" src="https://img.shields.io/badge/Quick-Start-16a34a?style=for-the-badge"></a>
  <a href="#4-documentation"><img alt="Player Documentation" src="https://img.shields.io/badge/Player-Docs-f59e0b?style=for-the-badge"></a>
  <a href="BUILD.md"><img alt="Build Guide" src="https://img.shields.io/badge/Build-Guide-7c3aed?style=for-the-badge"></a>
  <a href="LICENSE"><img alt="GPL-2.0 License" src="https://img.shields.io/badge/License-GPL--2.0-c2410c?style=for-the-badge"></a>
</p>

*Initial targets: Quake, Quake Rerelease, Hexen II, Quake II (retail, mission packs, demos, and Q2Test), Quake II Rerelease, Gravity Bone, Thirty Flights of Loving, AQtion, D-Day: Normandy, Paintball 2, Kingpin: Life of Crime, SiN / SiN Gold, Heretic II, Daikatana, Anachronox, UFO: Alien Invasion, and Soldier of Fortune · Base version: `0.1.0` · Current build: `0.1.0`*

</div>

> [!IMPORTANT]
> **fnTech2 is in active development.** `q2-test` has met its Windows x86
> compatibility gates, `q2re` has passed `6 / 8` gates on Windows x64, and
> `q1`, `q1re`, `q2`, `q2-demo`, `gravitybone`, `aqtion`, `dday`, `paintball2`,
> `kingpin`, `heretic2`, `daikatana`, `anachronox`, `ufoai`, and `sof` are playable,
> but full unified sign-off across all initial profiles is not yet complete.
> Check the
> [compatibility ledger](docs/fntech2/COMPATIBILITY.md) for verified evidence
> and open gates before relying on any profile.

## 1. Introduction

**fnTech2** is a free, modern, profile-driven engine for classic
and remastered id Tech 2 games — the id Tech 2 counterpart to
[fnTech3](https://github.com/themuffinator/fnTech3). You keep your own
legitimate copy of each game; fnTech2 replaces the engine
executable with modern graphics, spatial 3D audio, widescreen/high-DPI display
support, and clean profile isolation so every game still plays by its own
rules.

fnTech2 is built on
[Paril/q2repro](https://github.com/Paril/q2repro) (descended from
[Q2PRO](https://github.com/skullernet/q2pro) and id Software's GPL Quake II
release) and draws architectural and UX inspiration from
[WORR](https://github.com/DarkMatter-Productions/WORR).

### Initial games and status

| Game / edition | Startup profile | Status |
| --- | --- | --- |
| Quake (retail `id1` + mission packs `hipnotic`, `rogue` & QuakeC mods) | `q1` (`quake`, `quake1`, `id1`) | **Playable (Win64 x64 / Win32 x86)** — 64-bit-safe QuakeC v6/v7 + CSQC VM (`progs.dat`/`csprogs.dat`), `id1`/`hipnotic`/`rogue`/Arcane Dimensions 1.80 on OpenGL & Vulkan, live `game <mod>` switching, Mods/Maps/Server Browsers, widescreen HUD, speedrun demo tooling, `.dem`/`.sav`, UDP `slist` & Protocol `15`, and bidirectional `QuakeSpasm-Spiked` interop live-verified; direct 1997 `Winquake.exe` desktop interop & full campaign playthroughs open ([Games Guide](docs/GAMES.md#quake-q1)). |
| Quake Rerelease (2021 Nightdive / id Software) | `q1re` (`quake1re`, `q1-rerelease`, `quake-rerelease`) | **Playable (Win64 x64 / Win32 x86)** — immutable `q1re` profile (`QuakeEX.kpf` + `id1/`), `$qc_*` localization, `dopa`/`mg1`, Nine Inch Nails OGG music, and live-toggleable `r_q1_md5` GPU-skinned MD5 + `.lmp` glowmap overrides live-verified on OpenGL & Vulkan; full campaign playthroughs open ([Games Guide](docs/GAMES.md#quake-rerelease-q1re)). |
| Hexen II (retail `data1` + *Portal of Praevus* `portals` & demo) | `hexen2` (`hx2`, `hexen-2`, `hexenii`, `hexen-ii`) | **Fixture-verified (Win64 x64 / Win32 x86)** — architecture-neutral HexenC VM (`progs.dat`/`progs2.dat`, 118 builtins), 8-hull BSP29, `RAPO` v50 MDL, `IDSP` v2 SPR, 6-hull physics & `movechain`, Protocol `18`/`19` (UDP `26900`), `H2_CE_*` effects, hub saves, HUD/RPG sheet/objectives, and gothic native menus verified on OpenGL & Vulkan synthetic fixtures; live retail `data1/pak0.pak`/`pak1.pak`/`portals/pak3.pak` and retail interop gates await user-supplied retail files ([Games Guide](docs/GAMES.md#hexen-ii-hexen2)). |
| Quake II (retail `3.05`–`3.20` / `3.21` + mission packs `xatrix`, `rogue`, `ctf`, *Zaero*, *Juggernaut*) | `q2` (`quake2`) | **Playable (Win32 x86)** — retail `3.20` `baseq2`, `xatrix`, `rogue`, `ctf`, full retail *Zaero* (20/20 maps, VFS `.cin`, Visor HUD, Protocol `31` demos), and full retail 1998 *Juggernaut* (25/25 maps, Yamagi `.ent` mapfixes, `ntro.cin`, Protocol `26` demos) on OpenGL & Vulkan (plus 8 classic mods), bidirectional 1998 retail `quake2.exe` saves & Protocol `34` interop, demos `26`–`34` + MVD/GTV, and Linux `libcurl` HTTP downloads live-verified; standalone `3.05`–`3.19` DLLs & full manual campaign playthroughs open ([Games Guide](docs/GAMES.md#quake-ii-q2)). |
| Quake II Demo (all official shareware / demo releases, `3.05`–`3.20`) | `q2-demo` (`q2demo`) | **Playable on `3.20` demo subset (Win32 x86)** — `auto` marker detection, OpenGL & Vulkan, classic saves, protocols `26`–`34` demos, and pre-3.20 root-dir `gamex86.dll` fallback verified; standalone `3.05`–`3.20` shareware installer probes open ([Games Guide](docs/GAMES.md#quake-ii-demo-q2-demo)). |
| Quake II Test (October 1997 pre-release `q2test`) | `q2-test` (`q2test`) | **Supported (Win32 x86)** — all four `q2-test` gates `PASS` against October 1997 `E:\Games\Q2TEST` (`demo1`–`demo3` on OpenGL & Vulkan, isolated API v1 proxy, classic saves + Oct 1997 `save0`, Protocol `25` demo) ([Games Guide](docs/GAMES.md#quake-ii-test-q2-test)). |
| Quake II Rerelease (2023 Nightdive / id Software) | `q2re` (`quake2re`) | **Playable (Win64 x64, 6 / 8 gates `PASS`)** — stock retail `game_x64.dll`, `Q2Game.kpf`/`mapdb.json`/`.nav`, all 5 campaigns (including *Call of the Machine* `35.6 MB` `QBSP` & N64), 20-weapon wheel + DOF, `SSV2` saves, KEX `2022`/`2023` + `1038` + `.mvd2` demos, bidirectional `Q2REPRO` interop, and quiet offline service boundary verified; physical audio/controller & `ONL-02` sign-off open ([Games Guide](docs/GAMES.md#quake-ii-rerelease-q2re)). |
| Gravity Bone (2008 Blendo Games / KMQuake2) | `gravitybone` (`gb`) | **Playable (Win32 x86)** — live-verified on OpenGL & Vulkan with retail `kmq2gamex86.dll` (`parlo1`, `hof1`, `b01.roq+hof1`, VFS OGG music, `.script` materials, in-session save/load); full playthrough sign-off open ([Games Guide](docs/GAMES.md#gravity-bone-gravitybone)). |
| Thirty Flights of Loving (2012 Blendo Games / KMQuake2) | `tfol` (`thirtyflightsofloving`) | **ABI-verified (Win32 x86 / Win64 & Linux x64)** — 59-import KMQuake2 0.20 proxy, HUD, commentary, and `.script` GL/VK parity implemented and ABI-probed; retail TFoL asset verification awaits a user-supplied install ([Games Guide](docs/GAMES.md#thirty-flights-of-loving-tfol)). |
| AQtion (Action Quake 2 Standalone / Steam App `1978800`) | `aqtion` (`aq2`, `action`) | **Playable (Win64 x64 / Win32 x86)** — standalone `action/` `base_game`, x64/x86 `aq2-tng` ABI, `action/<platform>/` search, OpenGL HUD/teamplay menu, and Protocol `36` MP live-verified; Steam AQtion content pack & Vulkan re-check open ([Games Guide](docs/GAMES.md#aqtion-aqtion)). |
| D-Day: Normandy (Standalone WWII Q2PRO FPS) | `dday` (`dday-normandy`, `normandy`) | **Playable (Win64 x64 / Win32 x86)** — standalone `dday/` `base_game`, x64/x86 `InFerYes/dday` ABI + `.real.dll` fallback, scoped `basedir` CWD (`ents/`, `motd.txt`), OpenGL & native Vulkan Team/Class menus, and Protocol `36` MP live-verified; full upstream `DDaynormandyFPS` asset pack & public servers open ([Games Guide](docs/GAMES.md#d-day-normandy-dday)). |
| Digital Paint: Paintball 2 (Standalone Q2 FPS) | `paintball2` (`pb2`, `pball`, `dpball`) | **Playable (Win32 x86)** — standalone `pball/` `base_game`, official Build 48 `gamex86.dll` + `dp_botlib.dll`, SKM1+SKP multi-mesh team players & weapons, `hr4/` textures & HD skyboxes, native HUD on OpenGL & native Vulkan, Protocol `34` `.dm2` demos, and live Protocol `34` retail server interop (Direction A) verified; retail client Direction B & custom `.txt` menus/scoreboard UI open ([Games Guide](docs/GAMES.md#digital-paint-paintball-2-paintball2)). |
| Kingpin: Life of Crime (1999 Xatrix / Interplay) | `kingpin` (`kp`, `kpin`, `kingpin-life-of-crime`) | **Playable on 1999 Demo (Win32 x86)** — standalone `main/` `base_game`, isolated Retail/Demo `gamex86.dll` proxy, clean-room `IDPX` v4 MDX multi-subobject actors & viewmodels, embedded-palette PCX & `.tga` textures, pixel-accurate OpenGL & Vulkan parity, Kingpin HUD, OpenAL `voice_pitch`, cross-process saves, Protocol `31` `.dm2` demos, and live UDP `31510` MP verified on 1999 Demo; full retail `v1.00`–`v1.21` campaign & retail `kingpin.exe` interop open ([Games Guide](docs/GAMES.md#kingpin-life-of-crime-kingpin)). |
| SiN / SiN Gold (1998 Ritual Entertainment / Steam App `1313`) | `sin` (`sin1`, `singold`, `sin-gold`, `sin_gold`) | **Assets & ABI verified (Win64 x64 / Win32 x86)** — standalone `base/` `base_game` (`2015`/`ctf` mods), `SPAK`/`SRPK` `.sin` archives, `RBSP` v1, `.swl` textures, `SDEF`+`SBM`+`SAM` animated models, `SPRT`, `.mus` music, SiN HUD on OpenGL & native Vulkan, `.dm2` demos (`3436`), save/load, and 90-slot `GetGameApi` v13/v14 `sin_proxy` verified against real SiN assets (`silo`, `museum`) + synthetic v14 probe DLL; retail 1998/Gold 32-bit `gamex86.dll` & `SPAK` live gates and Protocol `41` interop open ([Games Guide](docs/GAMES.md#sin-sin)). |
| Heretic II (1998 Raven Software / Activision) | `heretic2` (`htic2`, `heretic-ii`, `heretic-2`, `hereticii`) | **Playable (Win32 x86)** — standalone `base/` + `Htic2-*.pak`, retail `gamex86.dll` + `Player.dll` + `H2Common.dll` via clean-room `quake2.dll` shim & 77-slot proxy, `.m8`/`.m32`/16-node `.fm` (Corvus mesh hiding)/`.sp2`/`.fnt`/`.bk`/`.smk`/OGG on OpenGL & native Vulkan, third-person camera, Client Effects, native HUD, `.dm2` demos, cross-process retail saves + retail `save0`, and UDP `28910` MP verified; retail `Heretic2.exe` Protocol `51` interop, retail `.dm2`, full campaign & custom menus open ([Games Guide](docs/GAMES.md#heretic-ii-heretic2)). |
| John Romero's Daikatana (2000 Ion Storm / Steam App `242980`) | `daikatana` (`dk`, `dk1`, `john-romeros-daikatana`) | **Playable (Win64 x64 / Win32 x86)** — standalone `data/` `base_game`, 72-byte compressed PAK, `IBSP` v41, WAL v3, BMP (+ chroma-key), DKF, `CVSC` `.vsc`, Microsoft IMA ADPCM (`0x0011`) WAV, `DKMD` v1/v2 on OpenGL & native Vulkan, architecture-neutral clean-room GPL runtime & native HUD, 9-map official Demo sweep, live GL ↔ VK ↔ GL switch, cross-process JSON saves, `.dm2` demos, and UDP `27992` MP live-verified; full 4-episode retail data & closed-source retail `dlls/*.dll` / `daikatana.exe` interop open ([Games Guide](docs/GAMES.md#daikatana-daikatana)). |
| Anachronox (2001 Ion Storm / id Tech 2 RPG) | `anachronox` (`anox`, `anoxdata`) | **Playable (Win64 x64 / Win32 x86)** — standalone `anoxdata/` `base_game`, all 11 retail `ADAT` v9 `.dat` archives (`18,645` files / `98` BSP maps) + July 2001 Demo, `ATD1`/`BMP`/`MD2` v15/`MDA1` clean-room codecs, alpha-tested world grates & foliage on OpenGL & Vulkan, architecture-neutral built-in RPG runtime, native `GRAPHICS.dat` HUD, cross-process JSON saves, and `.dm2` demos live-verified; full `.ape` bytecode VM quest scripts & `.s` cutscenes open ([Games Guide](docs/GAMES.md#anachronox-anachronox)). |
| UFO: Alien Invasion 2.5 (Standalone Tactical Strategy) | `ufoai` (`ufo`, `ufo-ai`, `ufoalieninvasion`) | **Playable (Win32 x86)** — standalone `base/` (`0*.pk3`), official 32-bit `base/game.dll` (API v10), BSP v78 multi-tile RMA, 3D Earth Geoscape / 2D map / PHALANX Base / Equipment / Battlescape on OpenGL & native Vulkan with live `r_renderer` switching, cross-process XML `.savx` saves, FreeType 2 fonts + `.mo` i18n, and bidirectional TCP Protocol `18` interop against official `ufoded.exe` & `ufo.exe` live-verified; full campaign playthrough & physical audio/controller checks open ([Games Guide](docs/GAMES.md#ufo-alien-invasion-ufoai)). |
| Soldier of Fortune (2000 Raven Software / Activision) | `sof` (`soldieroffortune`, `sof1`, `sof-platinum`, `sof-gold`) | **Playable (Win64 x64 / Win32 x86)** — standalone `base/` `base_game`, `IBSP` v46 decoupled lightmaps & alpha-test, `.m32`/`.ifl`/`.adp`/`pics/sky/*.txt` and full uncompressed/compressed multi-frame `.ghb` GHOUL models (all 12 animated first-person viewmodels), architecture-neutral built-in `GetSoFGameAPI`, native `pics/interface2` HUD on OpenGL & native Vulkan, 52-map retail sweep, saves, `.dm2` demos, and Protocol `36` MP live-verified; retail `gamex86.dll`/Protocol `3434`–`3436` interop, `.rmf`/`.os`/`.dms`, and Demo `tut1` GL timeout open ([Games Guide](docs/GAMES.md#soldier-of-fortune-sof)). |

**Unified compatibility across all profiles is still in progress.** The
[Games Guide](docs/GAMES.md) states plainly what each profile expects and what
is currently verified, and the
[compatibility ledger](docs/fntech2/COMPATIBILITY.md) records every measured
test behind it.

fnTech2 contains no game files, no retail DLLs, and no
proprietary runtimes. Use your own legitimate installations; fnTech2
reads them without modifying them.

## 2. Foundation & Planned Features

Inherited from `q2repro` / `Q2PRO` / `q2proto` and expanding toward the
fnTech3 unified feature set:

- **Immutable startup game profiles & native launcher** — one engine for
  multiple id Tech 2 titles (`q1`, `q1re`, `hexen2`, `q2`, `q2-demo`,
  `q2-test`, `q2re`, `gravitybone`, `tfol`, `aqtion`, `dday`, `paintball2`,
  `kingpin`, `sin`, `heretic2`, `daikatana`, `anachronox`, `ufoai`, `sof`),
  plus the standalone SDL3 + Dear ImGui `fntech2-launcher`
  for read-only Steam/GOG/Xbox/local installation discovery. Select a profile
  once at startup via `+set com_gameProfile <key>` (or deterministic
  archive-marker auto-detection) before the filesystem, network, or game
  modules initialize.
- **Modular protocol support (`q2proto` + game-specific codecs)** — Quake 1
  (`15`/`666`/`999`), vanilla Quake II `34` (with retail `3.20` interop),
  classic demos `25`–`34`, Kingpin `31`/`32`, R1Q2 `35`, Q2PRO `36`, SiN `41`,
  Heretic II `51`, Q2REPRO `1038`, KEX `2022`/`2023`, and UFO:AI TCP `18` under
  strict per-profile admission.
- **Dual OpenGL & Vulkan renderers** — modular in-process renderer dispatch
  (`r_renderer` = `opengl` or `vulkan`, switchable live from Video Setup or
  console with automatic OpenGL fallback). Both backends share per-pixel
  lighting, dynamic shadow maps + classic planar `gl_shadows`, bloom, HDR,
  color correction/LUT, MD2/MD3/MD5 models, PNG/JPEG/TGA/DDS textures,
  bidirectional `gl_*`/`vk_*` cvar sync, and high-DPI SDL3/Win32 windowing;
  Vulkan loads dynamically at runtime (`vulkan-1.dll` / `libvulkan.so.1`) on
  both x64 and x86 builds without static SDK linkage.
- **Spatial audio** — OpenAL Soft backend with EFX reverb (`al_reverb`), Ogg
  Vorbis / PCM music playback, and legacy software mixer option.
- **Rerelease content support** — `.kpf`/`.pak`/`.pkz` natural-sorted
  archives, `mapdb.json` episode/level metadata, `.nav` bot navigation queries,
  KFont text, and weapon wheel/carousel support.
- **Diagnostics, demos & security** — persistent autocompleting console, HTTP
  downloads via libcurl, demo seeking and multiview demos (MVD/GTV), and strict
  untrusted-input hardening.
- **Vanilla-to-modern presets & RmlUi modern UI *(opt-in `ui_backend modern`)*** —
  catering for every player from purist retail/retro configurations up to
  competitive and modern remastered play via a shared 7-tier preset &
  transactional settings engine (`Vanilla / Purist` through `Ultra`, 15 s
  Keep-or-Revert guard) and an opt-in, MIT-licensed RmlUi 6.3 + FreeType 2
  modern UI (`ui_backend classic|modern`, defaulting to `classic` with zero
  overhead) coexisting alongside classic `fntech2.menu` and Quake 1 `.lmp`
  menus on OpenGL and Vulkan ([RmlUi Modern UI](docs/fntech2/RMLUI_MODERN_UI.md),
  [2026-12-12 record](docs/fntech2/2026-12-12-rmlui-modern-ui.md)).

## 3. Getting Started

Clone the repository with its required `q2proto` submodule:

```sh
git clone --recurse-submodules https://github.com/themuffinator/fnTech2.git
```

Build `fntech2` and `fntech2.ded` using the
[Build Guide](BUILD.md), then launch with an explicit profile, read-only game
folder (`basedir`), and isolated writable folder (`homedir`).

### Starting the client (windowed)

```powershell
# Quake 1 retail (Windows x64 or x86 build; add -hipnotic or -rogue for mission packs)
.\fntech2.exe +set com_gameProfile q1 +set basedir "<Quake 1 folder>" +set homedir ".\.tmp\q1-home" +set vid_fullscreen 0

# Quake II Rerelease (Windows x64 build)
.\fntech2.exe +set com_gameProfile q2re +set basedir "C:\Program Files (x86)\Steam\steamapps\common\Quake 2\rerelease" +set homedir ".\.tmp\q2re-home" +set vid_fullscreen 0

# Classic Quake II retail (Windows x86 build for retail gamex86.dll; add -zaero or -juggernaut for commercial expansions)
.\fntech2.exe +set com_gameProfile q2 +set basedir "<Quake II folder>" +set homedir ".\.tmp\q2-home" +set vid_fullscreen 0

# Quake II Demo / Q2Test (Windows x86 build for retail gamex86.dll)
.\fntech2.exe +set com_gameProfile q2-demo +set basedir "<Quake II Demo folder>" +set homedir ".\.tmp\q2demo-home" +set vid_fullscreen 0
.\fntech2.exe +set com_gameProfile q2-test +set basedir "<Q2Test folder>" +set homedir ".\.tmp\q2test-home" +set vid_fullscreen 0

# Gravity Bone (Windows x86 build for retail kmq2gamex86.dll)
.\fntech2.exe +set com_gameProfile gravitybone +set basedir "<Gravity Bone folder>" +set homedir ".\.tmp\gb-home" +set vid_fullscreen 0

# Thirty Flights of Loving (Windows x64 or x86 build matching kmq2gamex64/x86.dll)
.\fntech2.exe +set com_gameProfile tfol +set basedir "<Thirty Flights of Loving folder>" +set homedir ".\.tmp\tfol-home" +set vid_fullscreen 0

# AQtion / Action Quake 2 Standalone (Windows x64 or x86 build matching action/gamex86_64.dll or gamex86.dll)
.\fntech2.exe +set com_gameProfile aqtion +set basedir "<AQtion folder>" +set homedir ".\.tmp\aqtion-home" +set vid_fullscreen 0

# D-Day: Normandy Standalone (Windows x64 or x86 build matching dday/gamex86_64.dll or gamex86.dll)
.\fntech2.exe +set com_gameProfile dday +set basedir "<D-Day folder>" +set homedir ".\.tmp\dday-home" +set vid_fullscreen 0

# Digital Paint: Paintball 2 (Windows x86 build for official Build 48 pball/gamex86.dll)
.\fntech2.exe +set com_gameProfile paintball2 +set basedir "<Paintball 2 folder>" +set homedir ".\.tmp\pb2-home" +set vid_fullscreen 0

# Kingpin: Life of Crime (Windows x86 build for official main/gamex86.dll)
.\fntech2.exe +set com_gameProfile kingpin +set basedir "<Kingpin folder>" +set homedir ".\.tmp\kingpin-home" +set vid_fullscreen 0

# SiN / SiN Gold (Windows x86 build for retail 1998/Gold gamex86.dll; add +set game 2015 for Wages of Sin)
.\fntech2.exe +set com_gameProfile sin +set basedir "<SiN folder>" +set homedir ".\.tmp\sin-home" +set vid_fullscreen 0

# Heretic II (Windows x86 build for retail base/gamex86.dll + Player.dll + H2Common.dll)
.\fntech2.exe +set com_gameProfile heretic2 +set basedir "<Heretic II folder>" +set homedir ".\.tmp\h2-home" +set vid_fullscreen 0

# John Romero's Daikatana (Windows x64 or x86 build via built-in clean-room GPL runtime)
.\fntech2.exe +set com_gameProfile daikatana +set basedir "<Daikatana folder>" +set homedir ".\.tmp\daikatana-home" +set vid_fullscreen 0

# Anachronox (Windows x64 or x86 build; architecture-neutral clean-room RPG runtime)
.\fntech2.exe +set com_gameProfile anachronox +set basedir "<Anachronox folder>" +set homedir ".\.tmp\anox-home" +set vid_fullscreen 0

# UFO: Alien Invasion 2.5 (Windows x86 build for official 32-bit base/game.dll)
.\fntech2.exe +set com_gameProfile ufoai +set basedir "<UFOAI-2.5 folder>" +set homedir ".\.tmp\ufoai-home" +set vid_fullscreen 0

# Soldier of Fortune (Windows x64 or x86 build — architecture-neutral built-in runtime)
.\fntech2.exe +set com_gameProfile sof +set basedir "<Soldier of Fortune folder>" +set homedir ".\.tmp\sof-home" +set vid_fullscreen 0

# Or launch the native desktop game manager
.\fntech2-launcher.exe
```

Run `gameList` in the console to inspect every registered profile, its aliases,
module ABI boundary, and the active process selection.

### Dedicated server

```powershell
.\fntech2.ded.exe +set com_gameProfile q2re +set basedir "<Quake II Rerelease folder>" +set homedir ".\.tmp\q2re-server" +map q2dm1
```

See [Getting Started](docs/GETTING_STARTED.md) for full command-line options,
Steam/GOG auto-discovery behavior, and home-directory isolation.

## 4. Documentation

The [documentation index](docs/README.md) lists every guide and engineering
record.

### Player guides

- [Launcher Guide](docs/LAUNCHER.md) — discovering installed games and
  launching profiles with `fntech2-launcher`.
- [Migration Guide](docs/MIGRATION.md) — switching cleanly from Steam KEX,
  Yamagi Quake II, or Q2PRO.
- [Getting Started](docs/GETTING_STARTED.md) — launching profiles, home
  folders, console basics, and dedicated servers.
- [Games Guide](docs/GAMES.md) — `q1`, `q1re`, `q2`, `q2-demo`, `q2-test`, `q2re`,
  `gravitybone`, `tfol`, `aqtion`, `dday`, `paintball2`, `kingpin`, `sin`,
  `heretic2`, `daikatana`, `anachronox`, `ufoai`, and `sof` requirements, architecture
  boundaries, and current status.

### Technical and maintainer docs

- [Build Guide](BUILD.md) — compiling fnTech2 with Meson and
  Ninja on Windows and Linux.
- [Architecture Overview](docs/fntech2/ARCHITECTURE.md) — profiles, boundaries,
  `q2proto`, filesystem, renderers, and verification.
- [Vanilla-to-Modern Presets & RmlUi Modern UI](docs/fntech2/RMLUI_MODERN_UI.md) —
  experience preset spectrum (`Vanilla / Purist` through `Ultra`),
  transactional settings engine (`UXLN-04`), and opt-in MIT RmlUi 6.3
  architecture and optimization budgets (`UXLN-05`–`UXLN-07`).
- [Compatibility Ledger](docs/fntech2/COMPATIBILITY.md) — unified goal,
  evidence levels, gate matrices, and release sign-off rules.
- [Development Roadmap](docs/fntech2/ROADMAP.md) — active engineering tracks
  and checkpoints.
- [Releasing Guide](docs/fntech2/RELEASING.md) — versioning and ordinary draft
  release workflow.
- [Changelog](CHANGELOG.md) — reviewed user-visible history starting at
  `0.1.0`.
- [Mission & Contributor Rules](AGENTS.md) — architecture invariants,
  evidence policy, and runtime-test safety.

## 5. Credits

fnTech2 builds directly on
[Paril/q2repro](https://github.com/Paril/q2repro),
[res2k/q2proto](https://github.com/res2k/q2proto),
[Q2PRO](https://github.com/skullernet/q2pro), and id Software's GPL Quake II
release, following the unified-engine model of
[fnTech3](https://github.com/themuffinator/fnTech3) and adapting GPL-2.0-or-later
Vulkan/OpenGL renderer components from
[WORR](https://github.com/DarkMatter-Productions/WORR).

See [CREDITS.md](CREDITS.md) for pinned source lineage and acknowledgements,
and [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md) for third-party licenses.

## 6. Legal

### License

fnTech2 is free software under the
[GNU General Public License, version 2](LICENSE). Inherited engine sources are
GPL-2.0-or-later and retain their original copyright and license headers.
fnTech2 comes with no warranty.

### Clean-room & compliance

fnTech2 is developed under `GPL-2.0-or-later` to remain as
legally and license compliant as is reasonably and practically possible. It
does not incorporate proprietary, private, leaked, or reverse-engineered engine
code (including the KEX engine), and targets retail compatibility solely
through GPL-compatible open-source baselines, published specifications/SDKs,
and black-box interoperability with user-supplied installations.

### Bring your own games

fnTech2 is an engine only. It contains no game data, maps,
models, sounds, music, retail game modules, or proprietary runtimes. To play,
you need a legitimate copy of each game installed on your computer.

### Online services & trademarks

fnTech2 never fakes Steam, PlayFab, Xbox, or other online
services; unavailable services fail honestly. All game names and trademarks
belong to their respective owners, and fnTech2 is not affiliated
with or endorsed by them.
