<div align="center">

<h1>fnTech2</h1>

### One unified id Tech 2 engine — from 1996 purism to modern play

<p>
  <a href="docs/fntech2/COMPATIBILITY.md"><img alt="Compatibility Status" src="https://img.shields.io/badge/Compatibility-In%20Progress-2563eb?style=for-the-badge"></a>
  <a href="#3-getting-started"><img alt="Quick Start" src="https://img.shields.io/badge/Quick-Start-16a34a?style=for-the-badge"></a>
  <a href="#4-documentation"><img alt="Player Documentation" src="https://img.shields.io/badge/Player-Docs-f59e0b?style=for-the-badge"></a>
  <a href="BUILD.md"><img alt="Build Guide" src="https://img.shields.io/badge/Build-Guide-7c3aed?style=for-the-badge"></a>
  <a href="LICENSE"><img alt="GPL-2.0 License" src="https://img.shields.io/badge/License-GPL--2.0-c2410c?style=for-the-badge"></a>
</p>

*22 profiles across 19 titles: Quake, Quake Rerelease, QuakeWorld, Hexen II, HexenWorld, Quake II (retail, mission packs, demos, Q2Test, and KMQuake2 / Lazarus), Quake II Rerelease, Gravity Bone, Thirty Flights of Loving, AQtion, D-Day: Normandy, Paintball 2, Kingpin: Life of Crime, SiN / SiN Gold, Heretic II, Daikatana, Anachronox, UFO: Alien Invasion, and Soldier of Fortune · Base version: `0.1.0` · Current build: `0.1.0`*

</div>

> [!IMPORTANT]
> **fnTech2 is in active development.** Every build ships all twenty-two
> registered id Tech 2 profiles with zero gating flags: `q2-test` has passed
> all `4 / 4` Windows x86 gates, `q2re` has passed `7 / 8` Windows x64 gates,
> `q1`, `q1re`, `qw`, `q2`, `q2-demo`, `kmq2` (`Q2CL-03` closed), `gravitybone`, `aqtion`, `dday`, `paintball2`,
> `kingpin` (1999 Demo), `heretic2`, `daikatana`, `anachronox`, `ufoai`, and
> `sof` are playable, `sin` assets and v14 ABI are verified, `tfol` is
> retail-tested on Windows x86, and `hexen2` and `hw` are fixture-verified. Full compatibility sign-off
> across the `1.0` core milestone and the full twenty-two-profile catalog is not
> yet complete — check the [compatibility ledger](docs/fntech2/COMPATIBILITY.md)
> for observed evidence and open gates.

## 1. Introduction

**fnTech2** is a free, engine-only, profile-driven source port
built to appeal to **every id Tech 2 player — from strict 1996–1998 purists to
modern high-refresh remaster enthusiasts**, without making either side
compromise. It is the id Tech 2 counterpart to
[fnTech3](https://github.com/themuffinator/fnTech3): one unified distribution
— one client (`fntech2`), one dedicated server
(`fntech2.ded`), and one native desktop launcher
(`fntech2-launcher`) — currently spanning twenty-two registered
profiles across nineteen id Tech 2 titles, from *Quake*, *QuakeWorld*, *Hexen II*, *HexenWorld*, and
*Q2Test* through classic *Quake II*, official mission packs, commercial
expansions (*Zaero*, *Juggernaut*), and *KMQuake2 / Lazarus*, commercial licensees (*SiN*, *Heretic II*,
*Kingpin*, *Daikatana*, *Soldier of Fortune*, *Anachronox*), indie and
standalone community titles (*Gravity Bone*, *Thirty Flights of Loving*,
*AQtion*, *D-Day: Normandy*, *Paintball 2*, *UFO: Alien Invasion*), and the
2021 *Quake* and 2023 *Quake II* Rereleases.

You keep your own legitimate copies of each game untouched on disk.
fnTech2 locks a single immutable game profile at startup —
preserving each game's exact archive precedence, module ABI, wire protocol,
demos, saves, and gameplay timing — while putting **you** completely in control
of how every game looks, sounds, and plays. Want authentic 1997 256-color
software rendering, 3dfx Voodoo2, PlayStation 1, Nintendo 64, or CRT
presentation with classic menus and zero modern overhead? One click. Want
stripped-down competitive high-FPS clarity and speedrun demo scrubbing? One
click. Want GPU-driven Vulkan shadowmaps, clustered lighting, optical bokeh
DOF, spatial OpenAL HRTF/EFX, gyro/Flick Stick/haptics, zero-authoring bots,
and a crisp HiDPI modern UI? One click — and every enhancement turns cleanly
off with zero penalty for purists and older hardware.

fnTech2 is built on
[Paril/q2repro](https://github.com/Paril/q2repro) (descended from
[Q2PRO](https://github.com/skullernet/q2pro) and id Software's GPL Quake II
release), uses [res2k/q2proto](https://github.com/res2k/q2proto) for Quake II
wire/demo protocols, and incorporates GPL-2.0-or-later renderer and UX work
from [WORR](https://github.com/DarkMatter-Productions/WORR) and
[fnTech3](https://github.com/themuffinator/fnTech3).

### From purists to modern players — built for everyone

No single aesthetic, hardware baseline, or control scheme is forced on anyone.
fnTech2 spans the complete player spectrum out of the box:

| Player cohort | How fnTech2 appeals to you |
| --- | --- |
| **Strict Purists & Retro Hardware Fans** | Authentic **Vanilla / Purist** preset, GPU-emulated **Software (1997)** 256-color palette & Bayer dithering, era-authentic **3dfx Voodoo2** (RGB565 + 4×1 DAC filter), **PlayStation 1** (GTE snap & affine UVs), **Nintendo 64** (3-point filtering & VI AA), and **Retro CRT** display modes; classic menus (`fntech2.menu` / Q1 `gfx/*.lmp`) with `0.00 ms` modern-UI cost, classic HUD, `sv_map_fixes 0`, and authentic retail simulation timing (`72 Hz` Quake 1, stock Quake II `10 Hz`/`40 Hz`), saves, demos, and peer interop. |
| **Older, 32-Bit & Handheld Systems** | **Low Power / Minimum** preset, truthful 4-tier hardware capability ladder (`r_renderTier`), dynamic pool growth, automatic OpenGL fallback when Vulkan is unavailable, Win32 `/LARGEADDRESSAWARE` + graceful 4-stage OOM fallback, and first-class Linux, Steam Deck / Gamescope, and macOS Apple Silicon portability. |
| **Competitive & Speedrun Players** | **Performance / Competitive** preset, decoupled high-refresh sub-millisecond frame pacing (zero busy-spin), raw mouse + CPI/power acceleration, exact retail wire & demo parity, multi-master filtered Server Browser, interactive `.dm2`/`.dem` scrubbing (`demo_pause`/`seek`/`rewind`/`speed`), MVD/GTV relay, `libcurl` HTTP fast downloads, and zero visual or UI clutter. |
| **Modern Desktop & Remaster Players** | **Balanced**, **Quality**, and **Ultra / Remastered** presets, live-switchable GPU-driven **OpenGL** and **Vulkan** renderers (`PERF-01`–`PERF-13`, `REND-01`–`REND-20`), unified legacy + PBR materials (SSS, clearcoat, outdoor rain wetness), Forward+ Hi-Z SSR & contact shadows, shadowmaps (adaptive tiers, per-face & copy-free dual-cube split, blue-noise Vogel-disk PCF), clustered dynamic lighting, projected cookies/gobos/IES & coronas, compute-froxel volumetrics, CAS upscale & opt-in TAA, crease-preserving model subdivision & `glTF 2.0` replacement models, optical bokeh DOF, spatial **OpenAL Soft** (EFX reverb, HRTF, live device hotplug), **SDL3** gamepads with gravity-aligned **gyro**, **Flick Stick**, and **haptics**, and the default HiDPI retained **RmlUi 6.3 Modern UI** (`ui_backend modern`) with 15-second Keep-or-Revert display safety. |
| **Modders, Mappers, Admins & Preservationists** | Lifted mega-map limits (`QBSP`, `BSPX`, `BSP2`, `LIT2`, SlopStudio `slopmap2` `RLIT` `.relight` non-destructive HDR/indirect/lightgrid/atmosphere relighting, `32768` Q1 edicts, FTE v7 QuakeC + `EXT_CSQC`, `effectinfo.txt`), live `mod_switch` / `game <mod>`, in-game Mods & Maps Browsers, zero-authoring **Recast/Detour** bots (`addbot`), lean server-only `fntech2.ded`, demos back to Oct 1997 Protocol `25`, and strictly clean-room `GPL-2.0-or-later` engine-only packaging. |

### Games and status

All twenty-two registered profiles are available in every build. Each game's
requirements, native-module architecture boundary, and verified evidence are
documented in the [Games Guide](docs/GAMES.md) and
[Compatibility Ledger](docs/fntech2/COMPATIBILITY.md):

| Lineage | Game / edition | Startup profile | Status |
| --- | --- | --- | --- |
| Quake | Quake (retail `id1` + `hipnotic`, `rogue` & QuakeC/CSQC mods) | `q1` (`quake`, `quake1`, `id1`) | **Playable (Win64 / Win32 / POSIX)** — 64-bit-safe QuakeC v6/v7 + CSQC VM (`progs.dat`/`csprogs.dat`), `id1`/`hipnotic`/`rogue`/Arcane Dimensions 1.80 on OpenGL & Vulkan, live `game <mod>`, Mods/Maps/Server Browsers, widescreen HUD, speedrun demo tooling, `.dem`/`.sav`, UDP `slist` & Protocol `15`, and bidirectional `QuakeSpasm-Spiked` interop live-verified; 1997 `Winquake.exe` desktop interop & full campaign playthroughs open ([guide](docs/GAMES.md#quake-q1)). |
| Quake | Quake Rerelease (2021 Nightdive / id Software) | `q1re` (`quake1re`, `q1-rerelease`, `quake-rerelease`) | **Playable (Win64 / Win32 / POSIX)** — immutable `q1re` profile (`QuakeEX.kpf` + `id1/`), `$qc_*` localization, `dopa`/`mg1`, Nine Inch Nails OGG music, and live-toggleable `r_q1_md5` GPU-skinned MD5 + `.lmp` glowmap overrides live-verified on OpenGL & Vulkan; full campaign playthroughs open ([guide](docs/GAMES.md#quake-rerelease-q1re)). |
| Quake | QuakeWorld (`qw` / Protocol `28` + `qwprogs.dat`) | `qw` (`quakeworld`, `qworld`, `qwcl`, `qwsv`) | **Playable (Win64 / Win32 / POSIX)** — `qw/` layered over `id1/`, 64-bit-safe `qwprogs.dat` (`CRC 54730`) QuakeC VM, Protocol `28` UDP `27500` (`QW_PlayerMove` prediction, delta entities, `svc_nails`, `.pcx` skins, QW scoreboard), OpenGL & Vulkan parity, `.qwd` record/playback + corrupt rejection, and **live bidirectional Protocol `28` peer interop** with **FTEQW64** and **ezQuake** verified; tournament `.mvd` playback, major QW mods (`fortress`/`ktx`), and retail 1998 `qwsv`/`glqwcl` interop open ([guide](docs/GAMES.md#quakeworld-qw)). |
| Quake | Hexen II (retail `data1` + *Portal of Praevus* `portals` & demo) | `hexen2` (`hx2`, `hexen-2`, `hexenii`, `hexen-ii`) | **Fixture-verified (Win64 / Win32 / POSIX)** — architecture-neutral HexenC VM (`progs.dat`/`progs2.dat`, 118 builtins), 8-hull BSP29, `RAPO` v50 MDL, `IDSP` v2 SPR, 6-hull physics & `movechain`, Protocol `18`/`19` (UDP `26900`), `H2_CE_*` effects, hub saves, HUD/RPG sheet/objectives, and gothic native menus verified on OpenGL & Vulkan synthetic fixtures; live retail `data1/pak0.pak`/`pak1.pak`/`portals/pak3.pak` and retail peer interop await user-supplied retail files ([guide](docs/GAMES.md#hexen-ii-hexen2)). |
| Quake | HexenWorld (`hw` / Protocol `24`–`26` + Huffman + Siege) | `hw` (`hexenworld`, `h2w`, `hwcl`, `hwsv`) | **Fixture-verified (Win64 / Win32 / POSIX)** — `hw/` + optional `portals/` over `data1/`, 64-bit-safe `hwprogs.dat` HexenC VM (5 official CRCs, 121 builtins), Raven static Huffman Protocol `24`–`26` (UDP `26950`), 6-hull `HW_PlayerMove`, Siege HUD + 6th class *Dwarf* + Rankings scoreboard, OpenGL & Vulkan parity, live UDP `26950` multiplayer + chat, and `.qwd` (28-byte usercmd) record/playback + corrupt rejection verified on synthetic fixtures; retail `data1`/`hw/pak4.pak`/`hwprogs.dat` and retail `hwsv`/`hwcl` peer interop await user-supplied retail files ([guide](docs/GAMES.md#hexenworld-hw)). |
| Quake II | Quake II (retail `3.05`–`3.20`/`3.21` + `xatrix`, `rogue`, `ctf`, *Zaero*, *Juggernaut*) | `q2` (`quake2`, `q2-retail`) | **Playable (Win32 x86)** — retail `3.20` `baseq2`, `xatrix`, `rogue`, `ctf`, full retail *Zaero* (20/20 maps) and *Juggernaut* (25/25 maps) on OpenGL & Vulkan, exhaustive `109 / 109` retail map sweep, bidirectional 1998 retail `quake2.exe` saves on **both OpenGL & Vulkan** (`0x20000000` DLL base reservation) & Protocol `34` interop, 25+ classic mods (*Rocket Arena 2*, *JailBreak*, *Eraser Bot*, *WOD Xtreme*, etc.) + opt-in `fs_allow_pk3` HD packs, demos `26`–`34` + MVD/GTV, and Linux `libcurl` HTTP downloads live-verified; standalone `3.05`–`3.19` DLLs & full manual campaign playthroughs open ([guide](docs/GAMES.md#quake-ii-q2)). |
| Quake II | Quake II Demo (official shareware / demo releases, `3.05`–`3.20`) | `q2-demo` (`q2demo`, `quake2-demo`) | **Playable on `3.20` demo subset (Win32 x86)** — `auto` marker detection, OpenGL & Vulkan, classic saves, protocols `26`–`34` demos, and pre-3.20 root-dir `gamex86.dll` fallback verified; standalone `3.05`–`3.20` shareware installer probes open ([guide](docs/GAMES.md#quake-ii-demo-q2-demo)). |
| Quake II | Quake II Test (October 1997 pre-release `q2test`) | `q2-test` (`q2test`, `quake2-test`) | **Supported (Win32 x86 — 4 / 4 gates `PASS`)** — live-verified against October 1997 retail `q2test` (`demo1`–`demo3` on OpenGL & Vulkan, isolated 42-import API v1 proxy, classic saves + Oct 1997 `save0`, 582-frame Protocol `25` demo) ([guide](docs/GAMES.md#quake-ii-test-q2-test)). |
| Quake II | Quake II Rerelease (2023 Nightdive / id Software) | `q2re` (`quake2re`, `q2-rerelease`, `rerelease`) | **Playable (Win64 x64 — 7 / 8 gates `PASS`)** — stock retail `game_x64.dll`, `Q2Game.kpf`/`mapdb.json`/`.nav`, all 5 campaigns (including *Call of the Machine* `35.6 MB` `QBSP` & *Quake II 64*), 20-weapon radial wheel + DOF, `SSV2` saves, KEX `2022`/`2023` + `1038` + `.mvd2` demos, bidirectional `Q2REPRO` interop, and fail-closed optional online services (`ONL-02` closed) verified; physical controller hardware sign-off (`INP-01`) open ([guide](docs/GAMES.md#quake-ii-rerelease-q2re)). |
| Quake II | KMQuake2 / Lazarus (Extended Quake II 0.20–0.21 Campaigns & Mods) | `kmq2` (`kmquake2`, `lazarus`, `kmq2-lazarus`) | **Playable (Win64 / Win32 — `Q2CL-03` closed)** — isolated `kmq2` profile + launcher companion card, generalized 32/64-bit `kmq2_proxy` (`11 / 11` real DLLs live-verified), `.pk3` + `basegame`..`basegame3`, cross-process zlib `.savz` saves, `.arena` + `levelshots/` in Classic & RmlUi menus, and OpenGL/Vulkan world + model `.script` shader parity live-verified ([guide](docs/GAMES.md#kmquake2-lazarus-kmq2)). |
| Licensee | SiN / SiN Gold (1998 Ritual Entertainment + *Wages of Sin*) | `sin` (`sin1`, `singold`, `sin-gold`, `sin_gold`) | **Assets & ABI verified (Win64 / Win32)** — standalone `base/` (`2015`/`ctf` mods), `SPAK`/`SRPK` `.sin` archives, `RBSP` v1, `.swl` textures, `SDEF`+`SBM`+`SAM` animated models, `SPRT`, `.mus` music, SiN HUD on OpenGL & Vulkan, `.dm2` (`3436`), save/load, and 90-slot `GetGameApi` v13/v14 `sin_proxy` verified against real SiN assets (`silo`, `museum`) + v14 probe DLL; retail 1998/Gold 32-bit `gamex86.dll`, retail `SPAK`, and Protocol `41` interop open ([guide](docs/GAMES.md#sin-sin)). |
| Licensee | Heretic II (1998 Raven Software / Activision) | `heretic2` (`htic2`, `heretic-ii`, `heretic-2`, `hereticii`) | **Playable (Win32 x86)** — standalone `base/` + `Htic2-*.pak`, retail `gamex86.dll` + `Player.dll` + `H2Common.dll` via clean-room `quake2.dll` shim & 77-slot proxy, `.m8`/`.m32`/16-node `.fm` (Corvus mesh hiding)/`.sp2`/`.fnt`/`.bk`/`.smk`/OGG on OpenGL & Vulkan, third-person camera, Client Effects, native HUD, `.dm2`, cross-process retail saves + retail `save0`, and UDP `28910` MP verified; retail `Heretic2.exe` Protocol `51` interop, retail `.dm2`, full campaign & custom menus open ([guide](docs/GAMES.md#heretic-ii-heretic2)). |
| Licensee | Kingpin: Life of Crime (1999 Xatrix / Interplay) | `kingpin` (`kp`, `kpin`, `kingpin-life-of-crime`) | **Playable on 1999 Demo (Win32 x86)** — standalone `main/`, isolated Retail/Demo `gamex86.dll` proxy, clean-room `IDPX` v4 MDX multi-subobject actors & viewmodels, embedded-palette PCX & `.tga` textures, OpenGL & Vulkan parity, Kingpin HUD, OpenAL `voice_pitch`, cross-process saves, Protocol `31` `.dm2`, and live UDP `31510` MP verified on 1999 Demo; full retail `v1.00`–`v1.21` campaign & retail `kingpin.exe` interop open ([guide](docs/GAMES.md#kingpin-life-of-crime-kingpin)). |
| Licensee | John Romero's Daikatana (2000 Ion Storm / Eidos) | `daikatana` (`dk`, `dk1`, `john-romeros-daikatana`) | **Playable (Win64 / Win32 / POSIX)** — standalone `data/`, 72-byte compressed PAK, `IBSP` v41, WAL v3, BMP (+ chroma-key), DKF, `CVSC` `.vsc`, IMA ADPCM WAV, `DKMD` v1/v2 on OpenGL & Vulkan, architecture-neutral clean-room GPL runtime & native HUD, 9-map official Demo sweep, live GL ↔ VK switching, JSON saves, `.dm2`, and UDP `27992` MP live-verified; full 4-episode retail data & closed-source retail `dlls/*.dll` / `daikatana.exe` interop open ([guide](docs/GAMES.md#daikatana-daikatana)). |
| Licensee | Soldier of Fortune (2000 Raven Software / Activision) | `sof` (`soldieroffortune`, `sof1`, `sof-platinum`, `sof-gold`) | **Playable (Win64 / Win32 / POSIX)** — standalone `base/`, `IBSP` v46 decoupled lightmaps & alpha-test, `.m32`/`.ifl`/`.adp`/`pics/sky/*.txt` and full uncompressed/compressed multi-frame `.ghb` GHOUL models (all 12 animated first-person viewmodels), architecture-neutral built-in `GetSoFGameAPI`, native `pics/interface2` HUD on OpenGL & Vulkan, 52-map retail sweep, saves, `.dm2`, and Protocol `36` MP live-verified; retail `gamex86.dll`/Protocol `3434`–`3436` interop, `.rmf`/`.os`/`.dms`, and Demo `tut1` GL timeout open ([guide](docs/GAMES.md#soldier-of-fortune-sof)). |
| Licensee | Anachronox (2001 Ion Storm / Eidos RPG) | `anachronox` (`anox`, `anoxdata`) | **Playable (Win64 / Win32 / POSIX)** — standalone `anoxdata/`, all 11 retail `ADAT` v9 `.dat` archives (`18,645` files / `98` BSP maps) + July 2001 Demo, `ATD1`/`BMP`/`MD2` v15/`MDA1` clean-room codecs, alpha-tested world grates & two-sided foliage on OpenGL & Vulkan, architecture-neutral built-in RPG runtime, native `GRAPHICS.dat` HUD, JSON saves, and `.dm2` live-verified; full `.ape` bytecode VM quest scripts & `.s` cutscenes open ([guide](docs/GAMES.md#anachronox-anachronox)). |
| Indie / Standalone | Gravity Bone (2008 Blendo Games / KMQuake2) | `gravitybone` (`gb`, `gravity-bone`) | **Playable (Win32 x86)** — live-verified on OpenGL & Vulkan with retail `kmq2gamex86.dll` (`parlo1`, `hof1`, full entity/TE/decal/particle/envmap/scroll `.script` parity, `b01.roq+hof1`, VFS OGG music, viewfinder HUD, save/load across restarts). Full playthrough & audio balance sign-off open ([guide](docs/GAMES.md#gravity-bone-gravitybone)). |
| Indie / Standalone | Thirty Flights of Loving (2012 Blendo Games / KMQuake2) | `tfol` (`thirtyflightsofloving`, `thirty-flights-of-loving`, `thirtyflights`) | **Retail-tested (Windows x86)** — Classic and Modern Career menus, commentary for both stories, OpenGL and Vulkan reloads. Windows x64 ABI probe only. Full playthrough and audio checks remain open ([guide](docs/GAMES.md#thirty-flights-of-loving-tfol)). |
| Indie / Standalone | AQtion (Action Quake 2 Standalone) | `aqtion` (`aq2`, `action`, `actionquake2`) | **Playable (Win64 / Win32)** — standalone `action/`, x64/x86 `aq2-tng` ABI, `action/<platform>/` lookup, OpenGL HUD/teamplay menu, `aq2rtx.pkz` MD3 viewmodels, and Protocol `36` MP live-verified; official Steam AQtion asset pack & Vulkan re-check open ([guide](docs/GAMES.md#aqtion-aqtion)). |
| Indie / Standalone | D-Day: Normandy (Standalone WWII FPS) | `dday` (`dday-normandy`, `ddaynormandy`, `normandy`) | **Playable (Win64 / Win32)** — standalone `dday/`, x64/x86 `InFerYes/dday` ABI + `.real.dll` fallback, scoped `basedir` CWD (`ents/`, `motd.txt`), OpenGL & Vulkan Team/Class menus, and Protocol `36` MP live-verified; full upstream `DDaynormandyFPS` asset pack & public servers open ([guide](docs/GAMES.md#d-day-normandy-dday)). |
| Indie / Standalone | Digital Paint: Paintball 2 (Standalone Build 48) | `paintball2` (`pb2`, `pball`, `dpball`) | **Playable (Win32 x86)** — standalone `pball/`, official Build 48 `gamex86.dll` + `dp_botlib.dll`, SKM1+SKP multi-mesh team players & weapons, `hr4/` textures & HD skyboxes, native HUD on OpenGL & Vulkan, Protocol `34` `.dm2`, and live Protocol `34` retail server interop (Direction A) verified; retail client Direction B & custom `.txt` menus/scoreboard UI open ([guide](docs/GAMES.md#digital-paint-paintball-2-paintball2)). |
| Indie / Standalone | UFO: Alien Invasion 2.5 (Tactical Strategy) | `ufoai` (`ufo`, `ufo-ai`, `ufoalieninvasion`) | **Playable (Win32 x86)** — standalone `base/` (`0*.pk3`), official 32-bit `base/game.dll` (API v10), BSP v78 multi-tile RMA, 3D Earth Geoscape / 2D map / PHALANX Base / Equipment / 3D Battlescape on OpenGL & Vulkan with live `r_renderer` switching, XML `.savx` saves, FreeType 2 fonts + `.mo` i18n, and bidirectional TCP Protocol `18` interop against official `ufoded.exe` & `ufo.exe` live-verified; full campaign playthrough & physical audio/controller checks open ([guide](docs/GAMES.md#ufo-alien-invasion-ufoai)). |

**Unified compatibility across all profiles is still in progress.** The
[Games Guide](docs/GAMES.md) details every profile's requirements and module
architecture boundaries, and the
[Compatibility Ledger](docs/fntech2/COMPATIBILITY.md) records every measured
test behind them.

fnTech2 contains no game files, no retail DLLs, and no
proprietary runtimes. Use your own legitimate installations; fnTech2
reads them without modifying them.

## 2. Features

### Available today

- **Immutable startup profiles & unified multi-arch launcher** — twenty-two
  registered profiles across nineteen id Tech 2 titles with deterministic
  archive-marker detection (`com_gameProfile auto`), strict per-profile ABI and
  protocol isolation, and the standalone SDL3 + Dear ImGui
  `fntech2-launcher` (discovering Steam, GOG, Xbox/MS Store, and
  local folders read-only, offering inline Mod/Map/Skill pickers, and
  auto-dispatching `win64` vs. `win32` engine builds from a unified Windows
  package).
- **Dual OpenGL & Vulkan GPU-driven renderers (`PERF-01`–`PERF-13`, `REND-01`–`REND-20`)** —
  in-process `refexport_t` dispatch (`r_renderer` = `opengl` or `vulkan`,
  live-switchable with zero leaks and automatic OpenGL fallback; dynamic
  `VK_NO_PROTOTYPES` Vulkan loading on x64 and x86). Both backends share a
  bounded parallel job system, truthful 4-tier hardware capability ladder
  (`r_renderTier`), progressive texture mip streaming (`r_mipStreaming`) &
  unified 5-category `listAssetResidency`, `16×8×24` compute clustered dynamic
  lighting, GPU compute lightstyles, GPU-resident shadowmaps (128-page SSBO
  scaling up to 4096 px, adaptive `128..2048 px` tiers with `80–90%` VRAM
  auto-budgeting, per-face cube invalidation & copy-free dual-cube split,
  turn-steady + cached far Sun CSM, blue-noise Vogel-disk PCF & perforated
  cutout shadow dithering, bilinear `textureGather` PCSS, `r_shadow_report`) +
  classic planar `gl_shadows`, gateable `r_lighting_mode` (`classic` / `hybrid` /
  `realtime` plus Vulkan `rt_hybrid` hybrid raytracing and `rt_full` full path
  tracing with dual hardware `VK_KHR_ray_query` + compute-shader binned-SAH BVH
  backends, SVGF denoising, raytraced liquids, and zero-VRAM rollback) with
  automatic BSP light/emissive/Sun-sky/indirect-GI extraction
  & opt-in dynamic multi-bounce GI (`r_realtime_gi 3`), projected spotlight
  cookies / 360° octahedral gobos / IESNA LM-63 photometric atlas & depth-occluded
  HDR coronas, indoor sky-exposure roof masking, & opt-in SSAO/GTAO +
  screen-space contact shadows, unified legacy + PBR materials (`r_pbr 0|1|2`,
  SSS, clearcoat, sky-gated outdoor weather wetness, POM, IBL probes, BSPX
  deluxemaps), Forward+ Hi-Z SSR (`r_ssr`, continuous `4×` MSAA), gateable
  `r_volumetrics` (`0` off / `1` Tier 1 LRU-pooled raymarch / `2` Tier 2/3
  compute 3D froxels) with shadowed cookie-projected light shafts & unified
  global/height/underwater/noise/local fog media, optional 1-bounce portals &
  security cameras (`r_portals`), native GPU BC1–BC7 `.dds` + `.ktx2` textures,
  bindless Multi-Draw Indirect & compute frustum/backface/Hi-Z culling,
  double-buffered immutable render-thread frame snapshots, `O(1)` loose-dir VFS
  indexing, cross-map texture LRU, parallel archive I/O & Vulkan pipeline
  warming, gateable scene-referred linear HDR (`r_colorPipeline`) + OS HDR
  output (`r_hdrDisplay`) + scotopic adaptation + 3D-in-2D color-grading strip
  LUTs (`r_colorLut`) + HDR calibration + `.pfm` export, CAS sharpening upscale
  (`r_resolutionscale_filter 2`) & strictly opt-in Halton-jittered TAA/TAAU
  (`r_taa`), bloom, optical bokeh DOF, optional lit & reactive BSP decals,
  environment-aware lit smoke, caustics, planar reflections, soft particles,
  MSAA A2C, waterfall sheets, wakes and underwater currents on High and Ultra,
  cinematic underwater, camera motion blur, full cel
  shading, player highlights, crease-preserving load-time Phong model
  subdivision (`r_model_subdivision`), clean-room `glTF 2.0` (`.gltf`/`.glb`)
  replacement models, non-destructive SlopStudio `slopmap2` `RLIT` (`.relight`)
  external HDR/indirect/deluxemap/lightgrid/atmosphere relighting (`r_relight*`,
  `relightinfo`, `relightcheck`), and unified support for `.bsp`
  (`BSP29`/`2PSB`/`BSP2`/`IBSP` v38/v41/v46/`RBSP` v1/`QBSP`/`BSPX`/BSP v78),
  `.mdl`/`RAPO`, `.md2` (incl. v15/`MDA1`), `.md3`, `.md5mesh`, `.gltf`/`.glb`,
  `.mdx`, `.sbm`/`.sam`, `.fm`, `.dkm`, `.ghb`, and `.skm`/`.skp` models.
- **14-tier vanilla-to-modern & era-authentic retro preset spectrum (`REND-13`)** —
  one-click presets from **Vanilla / Purist**, **Retro CRT**, **Software
  (1997)** (GPU-emulated 256-color palette/Bayer dithering), **Rendition
  Verité (1996)** (`vQuake` crisp 480p bilinear RGB565), **Matrox Mystique
  (1996)** (sharp nearest texels + smooth Gouraud), **PowerVR PCX2 (1997)**
  (tile 2×2 RGB565 dither), **3dfx Voodoo2** (RGB565 + 4×1 horizontal DAC
  filter), **PlayStation 1** (GTE vertex snap + affine UVs + RGB555), and
  **Nintendo 64** (3-point barycentric filtering + VI AA) through **Low Power**,
  **Performance / Competitive**, **Balanced**, **Quality**, and **Ultra** —
  composable with **NTSC Composite / S-Video**, **1998 TFT/LCD** (RGB subpixel
  grid + RGB666 FRC + motion ghosting), and **Monochrome Amber / Green / White
  CRT phosphor** (with temporal persistence), paired with truthful hardware
  auto-detect, per-row reset marks, dependent-row capability gates, and a
  15-second Keep-or-Revert transactional display guard.
- **Retained RmlUi 6.3 Modern UI & classic menus** — the MIT-licensed
  **RmlUi 6.3 + FreeType 2** HiDPI retained Modern UI and console are active by
  default (`ui_backend modern`, `con_retained 1`, never linked into
  `fntech2.ded`) with profile themes, live 3D Player Setup,
  optional Modern HUD, and automatic per-screen fallback, while classic
  `fntech2.menu`, Quake 1 `gfx/*.lmp`, Hexen II gothic menus, and UFO:AI
  declarative UI remain first-class and one click away (`ui_backend classic`,
  zero overhead) ([RmlUi Modern UI Guide](docs/fntech2/RMLUI_MODERN_UI.md)).
  The modern pointer changes from an arrow to an I-beam over text fields,
  the console prompt and selectable console output.
  Both menus offer Gravity Bone's **Career** flow, item controls and 19
  manual save slots using the player's [installation](docs/GAMES.md#gravity-bone-gravitybone).
  [Thirty Flights of Loving](docs/GAMES.md#thirty-flights-of-loving-tfol) adds the
  bundled story, separate commentary starts and 23 manual save slots.
  Both games use [profile-specific lighting and item framing](docs/fntech2/2026-12-18-blendo-lighting.md)
  on OpenGL and Vulkan. The Blendo glow is selectable in SDR.
- **Modern desktop, save & mod ergonomics (`CORE-01`–`CORE-04`)** — borderless
  windowed fullscreen (`vid_fullscreen 0/1/2`), multi-monitor `vid_display`,
  seamless `vid_restart fast` window reuse, FBO-first Alt+Tab-safe gamma
  (`r_ignorehwgamma 1`), Hor+/Vert+ widescreen/ultrawide scaling, per-game
  window icons (`cl_gameIcon`), Win32 `/LARGEADDRESSAWARE` + graceful 4-stage
  OOM fallback, atomic rotating `quicksave`/`quickload` + unified Save UI,
  `cl_loadpaused`, opt-in CRC-verified `maps/<map>@<crc>.ent` map fixes,
  per-mod config isolation, and live `mod_switch` / `game <mod>` switching.
- **Spatial audio & live hotplug** — OpenAL Soft backend with automatic
  disconnect/default-device hotplug recovery (`ALC_SOFT_system_events` /
  `alcReopenDeviceSOFT`), selectable output devices, HRTF, EFX room reverb +
  per-map `.environments`, underwater low-pass, Doppler, FFmpeg-backed music
  and cinematics (`.ogg`, `.mp3`, `.wav`, IMA ADPCM, `.adp`, `.cin`, `.roq`,
  `.smk`, `.ogv`), and classic Software DMA fallback.
- **Precision input, SDL3 gamepads, gyro & haptics** — reworked low-latency
  input policy, raw mouse + CPI/power acceleration, cross-backend SDL3 gamepad
  support, gravity-aligned **gyro aiming** (Real-World Scale), **Flick Stick**,
  adaptive outer-rim stick boost, combat + audio-envelope **haptics** with
  gyro dampening, and weapon wheel/carousel controls.
- **Protocols, multiplayer, demos & zero-authoring bots** — profile-strict
  networking across NetQuake `15`/`666`/`999`, Raven `18`/`19`, Quake II
  `34`/`35`/`36`, Kingpin `31`/`32`, SiN `41`, Heretic II `51`, Q2REPRO `1038`,
  KEX `2022`/`2023`, and UFO:AI TCP `18`; multi-master filtered Server Browser;
  interactive `.dm2`/`.dem` scrubbing (back to Oct 1997 Protocol `25`) and
  MVD/GTV relay; `libcurl` HTTP fast downloads; and built-in zero-authoring
  **Recast/Detour** navmesh + 3D `VolumeNav` + trait-stack bots (`addbot`).

### On the roadmap

Active post-`1.0` and qualification tracks in the
[Development Roadmap](docs/fntech2/ROADMAP.md) include: general `kmq2`/Lazarus
profile (`Q2CL-03`), wall-occluded spatial audio & `.azb` zones (`AUD-03`), in-game 3D Dear ImGui
Entity Editor (`UXLN-09`), interactive console & pro screenshot/FFmpeg capture
(`UXLN-10`), engine sidecar package & offline HTML manual (`REL-03`), and
deferred optional unified Vulkan path tracing (`OPT-01`).

## 3. Getting Started

Clone the repository with its required `q2proto` submodule:

```sh
git clone --recurse-submodules https://github.com/themuffinator/fnTech2.git
```

Build `fntech2`, `fntech2.ded`, and
`fntech2-launcher` using the [Build Guide](BUILD.md), or unpack
a unified release archive.

### Recommended: launch with `fntech2-launcher`

Run `fntech2-launcher.exe` (or `./fntech2-launcher`
on Linux/macOS) to discover your read-only Steam, GOG, Xbox/MS Store, and local
installations automatically, pick a **Mod**, **Map**, and **Skill** inline, and
launch the matching 64-bit or 32-bit engine binary with one click.

### Starting the client from the command line (windowed)

Pass an explicit profile (or `auto`), read-only game folder (`basedir`), and
isolated writable folder (`homedir`):

```powershell
# Quake & Hexen II family (Windows x64/x86, Linux, macOS — architecture-neutral VMs)
.\fntech2.exe +set com_gameProfile q1 +set basedir "<Quake 1 folder>" +set homedir ".\.tmp\q1-home" +set vid_fullscreen 0
.\fntech2.exe +set com_gameProfile q1re +set basedir "<Quake Rerelease folder>" +set homedir ".\.tmp\q1re-home" +set vid_fullscreen 0
.\fntech2.exe +set com_gameProfile qw +set basedir "<Quake / QuakeWorld folder>" +set homedir ".\.tmp\qw-home" +set vid_fullscreen 0
.\fntech2.exe +set com_gameProfile hexen2 +set basedir "<Hexen II folder>" +set homedir ".\.tmp\hexen2-home" +set vid_fullscreen 0
.\fntech2.exe +set com_gameProfile hw +set basedir "<Hexen II / HexenWorld folder>" +set homedir ".\.tmp\hw-home" +set vid_fullscreen 0

# Quake II core & official releases (Win64 for q2re; Win32 x86 for retail 32-bit gamex86.dll)
.\fntech2.exe +set com_gameProfile q2re +set basedir "C:\Program Files (x86)\Steam\steamapps\common\Quake 2\rerelease" +set homedir ".\.tmp\q2re-home" +set vid_fullscreen 0
.\fntech2.exe +set com_gameProfile q2 +set basedir "<Quake II folder>" +set homedir ".\.tmp\q2-home" +set vid_fullscreen 0
.\fntech2.exe +set com_gameProfile q2-demo +set basedir "<Quake II Demo folder>" +set homedir ".\.tmp\q2demo-home" +set vid_fullscreen 0
.\fntech2.exe +set com_gameProfile q2-test +set basedir "<Q2Test folder>" +set homedir ".\.tmp\q2test-home" +set vid_fullscreen 0

# Commercial id Tech 2 licensees (Win32 x86 for sin/heretic2/kingpin retail DLLs; Win64/Win32/POSIX for daikatana/sof/anachronox)
.\fntech2.exe +set com_gameProfile sin +set basedir "<SiN folder>" +set homedir ".\.tmp\sin-home" +set vid_fullscreen 0
.\fntech2.exe +set com_gameProfile heretic2 +set basedir "<Heretic II folder>" +set homedir ".\.tmp\h2-home" +set vid_fullscreen 0
.\fntech2.exe +set com_gameProfile kingpin +set basedir "<Kingpin folder>" +set homedir ".\.tmp\kingpin-home" +set vid_fullscreen 0
.\fntech2.exe +set com_gameProfile daikatana +set basedir "<Daikatana folder>" +set homedir ".\.tmp\daikatana-home" +set vid_fullscreen 0
.\fntech2.exe +set com_gameProfile sof +set basedir "<Soldier of Fortune folder>" +set homedir ".\.tmp\sof-home" +set vid_fullscreen 0
.\fntech2.exe +set com_gameProfile anachronox +set basedir "<Anachronox folder>" +set homedir ".\.tmp\anox-home" +set vid_fullscreen 0

# Standalone indie & community titles
.\fntech2.exe +set com_gameProfile gravitybone +set basedir "<Gravity Bone folder>" +set homedir ".\.tmp\gb-home" +set vid_fullscreen 0
.\fntech2.exe +set com_gameProfile tfol +set basedir "<Thirty Flights of Loving folder>" +set homedir ".\.tmp\tfol-home" +set vid_fullscreen 0
.\fntech2.exe +set com_gameProfile aqtion +set basedir "<AQtion folder>" +set homedir ".\.tmp\aqtion-home" +set vid_fullscreen 0
.\fntech2.exe +set com_gameProfile dday +set basedir "<D-Day folder>" +set homedir ".\.tmp\dday-home" +set vid_fullscreen 0
.\fntech2.exe +set com_gameProfile paintball2 +set basedir "<Paintball 2 folder>" +set homedir ".\.tmp\pb2-home" +set vid_fullscreen 0
.\fntech2.exe +set com_gameProfile ufoai +set basedir "<UFOAI-2.5 folder>" +set homedir ".\.tmp\ufoai-home" +set vid_fullscreen 0
```

Useful console commands once in-game: `gameList` (inspect all 22 profiles),
`r_renderer vulkan` / `opengl` (switch renderer live), `preset vanilla` /
`software` / `verite` / `mystique` / `powervr` / `voodoo2` / `psx` / `n64` / `competitive` / `balanced` / `ultra`,
`ui_backend modern` / `classic`, and `addbot` (zero-authoring Recast/Detour
bots).

### Dedicated server

```powershell
.\fntech2.ded.exe +set com_gameProfile q2re +set basedir "<Quake II Rerelease folder>" +set homedir ".\.tmp\q2re-server" +map q2dm1
```

See [Getting Started](docs/GETTING_STARTED.md) for expansion shortcuts
(`-hipnotic`, `-rogue`, `-portals`, `-zaero`, `-juggernaut`, `+set game ...`),
portable mode (`portable.txt`), and Steam/GOG/Xbox auto-discovery rules.

## 4. Documentation

The [documentation index](docs/README.md) lists every guide and engineering
record.

### Player guides

- [Launcher Guide](docs/LAUNCHER.md) — discovering your id Tech 2 library,
  drag-and-drop mod install, presets, companion GPL modules, and unified
  64-bit/32-bit dispatch with `fntech2-launcher`.
- [Getting Started](docs/GETTING_STARTED.md) — launching profiles, presets,
  renderers, home folders, console basics, bots, and dedicated servers.
- [Games Guide](docs/GAMES.md) — all twenty-two profiles (`q1`, `q1re`, `qw`,
  `hexen2`, `hw`, `q2`, `q2-demo`, `q2-test`, `q2re`, `kmq2`, `sin`, `heretic2`,
  `kingpin`, `daikatana`, `sof`, `anachronox`, `gravitybone`, `tfol`, `aqtion`,
  `dday`, `paintball2`, and `ufoai`), module architecture boundaries, and
  current status.
- [Display & Renderers](docs/DISPLAY.md), [Visuals & HUD](docs/VISUALS.md),
  [Audio & Subtitles](docs/AUDIO.md), [Console & Storage](docs/CONSOLE.md),
  [Screenshots & Demos](docs/SCREENSHOTS.md),
  [Map Overrides & Editor](docs/ENTITY_EDITOR.md), and
  [CVar Reference](docs/CVARS.md) — also bundled offline in every release
  archive as searchable HTML under `manual/index.html` ([Offline Manual](docs/manual/README.md)).
- [Migration Guide](docs/MIGRATION.md) — switching cleanly from Steam KEX,
  Yamagi Quake II, Q2PRO, KMQuake2, QuakeSpasm / Ironwail / vkQuake / FTEQW,
  Hammer of Thyrion, or retail standalone installs (plus Steam Deck & macOS).

### Technical and maintainer docs

- [Build Guide](BUILD.md) — compiling fnTech2 with Meson and
  Ninja on Windows (x64 & x86), Linux (x64 & ARM64), and macOS (Apple Silicon).
- [Engine Sidecar Package](docs/fntech2/PACKAGES.md) — deterministic
  profile-scoped `fntech2-pkg.fnz` sidecar archive contract and audit rules.
- [Architecture Overview](docs/fntech2/ARCHITECTURE.md) — profiles, boundaries,
  `q2proto`, filesystem, renderers, bots, audio, input, and verification.
- [Vanilla-to-Modern Presets & RmlUi Modern UI](docs/fntech2/RMLUI_MODERN_UI.md) —
  14-tier experience preset spectrum, transactional settings engine (`UXLN-04`),
  and MIT-licensed RmlUi 6.3 architecture and budgets (`UXLN-05`–`UXLN-07`).
- [Compatibility Ledger](docs/fntech2/COMPATIBILITY.md) — unified goal,
  evidence levels, per-profile gate matrices, and release sign-off rules.
- [Development Roadmap](docs/fntech2/ROADMAP.md) — active engineering tracks,
  `1.0` gate, and post-`1.0` modernization roadmap.
- [Releasing Guide](docs/fntech2/RELEASING.md) — versioning and ordinary draft
  release workflow.
- [Changelog](CHANGELOG.md) — reviewed user-visible history starting at `0.1.0`.
- [Mission & Contributor Rules](AGENTS.md) — architecture invariants, evidence
  policy, and runtime-test safety.

## 5. Credits

fnTech2 builds directly on
[Paril/q2repro](https://github.com/Paril/q2repro),
[res2k/q2proto](https://github.com/res2k/q2proto),
[Q2PRO](https://github.com/skullernet/q2pro), and id Software's GPL Quake and
Quake II source releases, following the unified-engine model of
[fnTech3](https://github.com/themuffinator/fnTech3) and incorporating
GPL-2.0-or-later components from
[WORR](https://github.com/DarkMatter-Productions/WORR) and
[UFO: Alien Invasion](https://github.com/ufoaiorg/ufoai).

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
