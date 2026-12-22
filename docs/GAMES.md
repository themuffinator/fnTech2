# Games Guide

Every build of fnTech2 includes all twenty-two registered id Tech 2 profiles
spanning nineteen titles (`q1`, `q1re`, `qw`, `hexen2`, `hw`, `q2`, `q2-demo`, `q2-test`,
`q2re`, `kmq2`, `sin`, `heretic2`, `kingpin`, `daikatana`, `sof`, `anachronox`,
`gravitybone`, `tfol`, `aqtion`, `dday`, `paintball2`, and `ufoai`) and, when
built with Vulkan headers (`-Dvulkan=auto`, enabled by default when available),
both the **OpenGL** and **Vulkan** renderers (`+set r_renderer opengl` or
`+set r_renderer vulkan`, or via **Video Setup -> renderer**). Every profile
honors its own retail module, archive, save, demo, and gameplay rules while
giving every player the full purist-to-modern spectrum — from 1997 Software,
3dfx Voodoo2, PSX, N64, and CRT purism with classic menus (`0.00 ms` modern-UI
overhead) to competitive high-FPS play and modern GPU-driven visuals, spatial
OpenAL Soft audio, SDL3 gyro/haptics, and RmlUi menus. You can discover
and launch installed copies through the standalone
[fnTech2 Launcher](LAUNCHER.md) (`fntech2-launcher`). No build flag hides a
game.

In the [Modern UI](fntech2/RMLUI_MODERN_UI.md), the mouse pointer changes
to an I-beam wherever you can edit a field or select text in the console.
The arrow returns over buttons, scrollbars and the on-screen keyboard.

**Full unified compatibility across the `1.0` core milestone and the complete
twenty-two-profile catalog is not yet complete** (`q2-test` has met all four of
its compatibility gates on Windows x86 and `q2re` has passed `6 / 8` gates on
Windows x64, while every other profile still carries open or partial gates) —
see the [compatibility ledger](fntech2/COMPATIBILITY.md) for the exact evidence
behind each gate.

On compatible BSP liquid surfaces, select `r_liquid_quality 3` (High) or
`4` (Ultra) for flowing water, wakes, eddies and foam that drifts downstream.
Swimmers stir currents below the surface. Waterfalls flex as the flow changes
and drive currents in the pool below. Ultra also carries bubbles and suspended
particles with those currents. Both renderers use the same simulation. Use `r_liquid_quality 0` for Classic.
Swimming, collision and map water levels follow the selected game throughout.
See the [liquid settings](CVARS.md) for overrides.

## At a glance: lineage and module boundaries

| Lineage | Profile | Base dir | Module model / retail Windows arch | Quick jump |
| --- | --- | --- | --- | --- |
| Quake | `q1` | `id1` | Architecture-neutral QuakeC v6/v7 + CSQC VM (x64 / x86 / Linux / macOS) | [Quake (`q1`)](#quake-q1) |
| Quake | `q1re` | `id1` | Architecture-neutral QuakeC VM + `QuakeEX.kpf` (x64 / x86 / Linux / macOS) | [Quake Rerelease (`q1re`)](#quake-rerelease-q1re) |
| Quake | `qw` | `id1` (`qw/` layered) | Architecture-neutral `qwprogs.dat` QuakeC VM, Protocol `28` (x64 / x86 / Linux / macOS) | [QuakeWorld (`qw`)](#quakeworld-qw) |
| Quake | `hexen2` | `data1` | Architecture-neutral HexenC v6 VM (x64 / x86 / Linux / macOS) | [Hexen II (`hexen2`)](#hexen-ii-hexen2) |
| Quake | `hw` | `data1` (`hw/` layered) | Architecture-neutral `hwprogs.dat` HexenC VM, Huffman Protocol `24`–`26` (x64 / x86 / Linux / macOS) | [HexenWorld (`hw`)](#hexenworld-hw) |
| Quake II | `q2` | `baseq2` | Native classic API v1/v2/v3 (`gamex86.dll` Win32 x86; native `.so`/`.dylib` on POSIX) | [Quake II (`q2`)](#quake-ii-q2) |
| Quake II | `q2-demo` | `baseq2` | Native classic demo API (`gamex86.dll` Win32 x86) | [Quake II Demo (`q2-demo`)](#quake-ii-demo-q2-demo) |
| Quake II | `q2-test` | `baseq2` | Isolated Oct 1997 API v1 proxy (`gamex86.dll` Win32 x86) | [Quake II Test (`q2-test`)](#quake-ii-test-q2-test) |
| Quake II | `q2re` | `baseq2` | Native Rerelease `GetGameAPI` + `GetCGameAPI` (`game_x64.dll` Win64 x64) | [Quake II Rerelease (`q2re`)](#quake-ii-rerelease-q2re) |
| Quake II | `kmq2` | `baseq2` | Isolated KMQuake2 0.20–0.21 / Lazarus proxy (`kmq2gamex64`/`x86`, x64 & x86) | [KMQuake2 / Lazarus (`kmq2`)](#kmquake2-lazarus-kmq2) |
| Licensee | `sin` | `base` | Isolated SiN `GetGameApi` v13/v14 proxy (`gamex86.dll` Win32 x86) | [SiN (`sin`)](#sin-sin) |
| Licensee | `heretic2` | `base` | Isolated 77-import proxy + `quake2.dll` shim (`gamex86.dll` Win32 x86) | [Heretic II (`heretic2`)](#heretic-ii-heretic2) |
| Licensee | `kingpin` | `main` | Isolated Retail/Demo proxy (`main/gamex86.dll` Win32 x86) | [Kingpin: Life of Crime (`kingpin`)](#kingpin-life-of-crime-kingpin) |
| Licensee | `daikatana` | `data` | Architecture-neutral clean-room GPL runtime (x64 / x86 / Linux / macOS) | [Daikatana (`daikatana`)](#daikatana-daikatana) |
| Licensee | `sof` | `base` | Architecture-neutral clean-room `GetSoFGameAPI` (x64 / x86 / Linux / macOS) | [Soldier of Fortune (`sof`)](#soldier-of-fortune-sof) |
| Licensee | `anachronox` | `anoxdata` | Architecture-neutral clean-room RPG runtime (x64 / x86 / Linux / macOS) | [Anachronox (`anachronox`)](#anachronox-anachronox) |
| Standalone | `gravitybone` | `baseq2` | Isolated KMQuake2 proxy (`kmq2gamex86.dll` Win32 x86) | [Gravity Bone (`gravitybone`)](#gravity-bone-gravitybone) |
| Standalone | `tfol` | `baseq2` | Isolated KMQuake2 0.20 proxy (`kmq2gamex64`/`x86`, x64 & x86) | [Thirty Flights of Loving (`tfol`)](#thirty-flights-of-loving-tfol) |
| Standalone | `aqtion` | `action` | Native classic API v3 (`gamex86_64`/`gamex86`, x64 & x86) | [AQtion (`aqtion`)](#aqtion-aqtion) |
| Standalone | `dday` | `dday` | Native classic API v3 + `.real` fallback (`gamex86_64`/`gamex86`, x64 & x86) | [D-Day: Normandy (`dday`)](#d-day-normandy-dday) |
| Standalone | `paintball2` | `pball` | Native classic API v3 (`pball/gamex86.dll` + `dp_botlib.dll` Win32 x86) | [Digital Paint: Paintball 2 (`paintball2`)](#digital-paint-paintball-2-paintball2) |
| Standalone | `ufoai` | `base` | Native UFO:AI 2.5 API v10 (`base/game.dll` Win32 x86; matching `.so` on POSIX) | [UFO: Alien Invasion (`ufoai`)](#ufo-alien-invasion-ufoai) |

## Quake (`q1`)

- **Canonical key**: `q1` (aliases: `quake`, `quake1`, `id1`)
- **Base directory**: `id1` (official mission packs and custom mods selected
  with `-hipnotic`, `-rogue`, `-game <mod>`, stacked `-game <base> -game <addon>`,
  live in-console `game <mod>`, or the in-game **Mods Browser** / **Maps Browser**;
  mounts `.pak`, `.pk3`, and `.zip` archives)
- **Scope**: Original retail Quake 1 (`1.06`–`1.09` shareware and registered
  `id1/pak0.pak` + `pak1.pak` or unpacked trees), official mission packs
  (*Scourge of Armagon* `hipnotic`, *Dissolution of Eternity* `rogue`), and
  community mega-maps/mods (including *Arcane Dimensions* 1.80), with WAD2
  (`gfx.wad`), `.lmp`, BSP29 / `2PSB` / `BSP2`, `BSPX`, `.lit` / HDR `LIT2`
  lightmaps, external `.ent` and `textures/` (`_glow`/`_luma`), `effectinfo.txt`
  multi-stage particles, MDL (`IDPO` v6), SPR (`IDSP` v1), standalone
  `maps/b_*.bsp` items, EXP2 fog, 6-face `gfx/env/*` skyboxes, `2x`
  `gl_overbright`, liquid alpha, OGG/VFS soundtrack streaming, BSP
  `leaf_ambients` + underwater EFX, fixed `72 Hz` physics, authentic `gfx.wad`
  Status Bar (stock / `hipnotic` / `rogue`), optional modern widescreen HUD
  (`scr_sbarstyle 1`) + `scr_sbarscale`/`scr_menuscale`/`scr_conscale`, retail
  `gfx/*.lmp` Menus + in-game Mods/Maps/Server Browsers, speedrun `.dem` demo
  tooling (`demo_setspeed`, `demo_pause`, `demo_seek`, `demo_rewind`,
  `scr_showtimer`, `scr_showspeed`), and retail `SAVEGAME_VERSION = 5` `.sav`
  savegames.
- **Module boundary**: Architecture-neutral 64-bit-safe QuakeC v6 and FTE v7
  16/32-bit bytecode VM (`progs.dat`, `PR_EXT_QC_32BIT` extended opcodes, all
  78 standard builtins plus community `DP_*` / `FTE_*` / `KRIMZON_*` /
  `EXT_BITSHIFT` / sandboxed `FRIK_FILE` extensions, `#232 addstat`,
  `DP_SV_ROTATINGBMODEL`, `DP_QC_GETSURFACE`, weather/particle TEs,
  `pr_checkextension = 1`, dynamic up to `32768` edicts and `4096` model/sound
  precaches) plus an isolated Client-Side QuakeC VM (`csprogs.dat` / `EXT_CSQC`,
  toggleable via `cl_nocsqc`), supported identically on Windows x64
  (`win64-dev`), Windows x86 (`win32-dev`), Linux, and macOS builds without
  native DLL architecture constraints.
- **Protocols**: NetQuake Protocol `15`, FitzQuake `666`, and RMQ `999`
  (auto-promoting `15 → 666 → 999` by default, or locked with `sv_protocol 15`)
  over loopback and UDP (default port `26000`), with non-blocking LAN & master
  server discovery (`slist` / `menu_join`).
- **Current status**: Playable on both Windows x64 (`win64-dev`) and Windows
  x86 (`win32-dev`). Retail `id1`, `hipnotic`, `rogue`, `PAK0.PAK`/`PAK1.PAK`
  auto-detection, Arcane Dimensions 1.80 (`start`, `ad_sepulcher`, `ad_azad`,
  `ad_tears` with `[ENGINE] Advanced Engine`, `effectinfo.txt`, live weather,
  and `csprogs.dat` CSQC HUD) on OpenGL & Vulkan, live `game <mod>` switching,
  Mods/Maps/Server Browsers, modern widescreen HUD, speedrun demo controls, live
  GL ↔ VK switching, `.dem` playback & recording, cross-process `.sav`, UDP
  `slist` & Protocol `15` multiplayer, and bidirectional Protocol `15` + `.sav`
  interoperability with `QuakeSpasm-Spiked` 0.93.2 are live-verified. Direct
  interactive desktop interop with 1997 `Winquake.exe`, full campaign
  playthroughs, and physical audio/controller checks remain open in the ledger.

## Quake Rerelease (`q1re`)

- **Canonical key**: `q1re` (aliases: `quake1re`, `q1-rerelease`, `quake-rerelease`)
- **Base directory**: `id1` (inside the 2021 *Quake* Remaster `rerelease/` installation tree)
- **Scope**: 2021 Nightdive / id Software *Quake* Rerelease installations
  (`QuakeEX.kpf` + `id1/`), including *Dimension of the Past* (`dopa`),
  *Dimension of the Machine* (`mg1`), `localization/loc_english.txt` (`$qc_*`
  and `{0}`..`{7}` expansion), Nine Inch Nails `id1/music/track*.ogg`
  soundtrack streaming, and live-toggleable GPU-skinned `.md5mesh`/`.md5anim` +
  `*_XX_00.lmp` (with fullbright glowmap) model overrides (`r_q1_md5 1|0`) on
  both OpenGL and Vulkan, reusing fnTech2's 64-bit-safe QuakeC + CSQC VMs,
  `.dem` demos, `.sav` saves, and NetQuake `15`/`666`/`999` networking.
- **Current status**: Playable on both Windows x64 (`win64-dev`) and Windows
  x86 (`win32-dev`). Automatic `QuakeEX.kpf` + `id1/` detection, launcher
  discovery, `1,646`-entry localization, `id1` (`e1m1`) → `dopa` (`e5m1`) →
  `mg1` (`start`) live switching, OGG soundtrack playback, and live-toggleable
  `r_q1_md5` MD5 ↔ MDL rendering on both OpenGL and Vulkan are live-verified.
  Full campaign playthroughs remain open in the ledger.

## QuakeWorld (`qw`)

- **Canonical key**: `qw` (aliases: `quakeworld`, `qworld`, `qwcl`, `qwsv`)
- **Base directory**: `id1` with `qw/` layered on top (`homedir/qw` > `basedir/qw` > `homedir/id1` > `basedir/id1`; optional QW mods such as `fortress`, `ktx`, `ktpro`, `arena`, and `ctf` stack above `qw/` via `-game <mod>` or `+set game <mod>`)
- **Scope**: id Software's internet multiplayer Quake expansion (**QuakeWorld**
  Protocol `28`, UDP `27500`), running on user-supplied Quake `id1/pak0.pak` +
  `pak1.pak` and `qw/qwprogs.dat` (with `progs.dat` fallback). Includes client-side
  `QW_PlayerMove` prediction (ground, 18-unit steps, edge friction, `+270` jump,
  canonical QW air acceleration, waterjump, spectator fly), delta-compressed
  entities & 48-bit `svc_nails`, `QW_BlockSequenceCRCByte` proxy checksums,
  BSP29 MD4 `sv_mapcheck` checksums, 16-bit `pmodel`/`emodel` CRCs, custom 8-bit
  `.pcx` player skins with shirt/pants translation, sandboxed `svc_download`,
  QuakeWorld Rankings scoreboard (`ping`, `pl`, `time`, `frags`, `team`, `name`,
  spectators), `slist` OOB `status` queries, `.qwd` demo recording/playback with
  interactive scrubber controls, `.mvd` playback, and OpenGL + native Vulkan
  rendering with OpenAL Soft audio.
- **Module boundary**: Architecture-neutral 64-bit-safe QuakeC VM supporting
  `qwprogs.dat` (`CRC 54730`, dynamic entity field remapping, `newmis`, spectator
  callbacks, and QW builtins `#0..#82`) identically across Windows x64, Windows
  x86, Linux, and macOS.
- **Current status**: Playable on both Windows x64 (`win64-dev`) and Windows
  x86 (`win32-dev`). Dedicated `dm4`/`dm6` servers, Win64 OpenGL & Vulkan +
  Win32 OpenGL parity, live UDP `27500` teamplay, `.qwd` record/playback
  round-trip + corrupt `.qwd` rejection, launcher companion discovery, and
  **live bidirectional Protocol `28` peer interoperability** against both
  **FTEQW64** and **ezQuake** are verified. Real tournament `.mvd` playback,
  major QW mod packs (`fortress`/`ktx`), retail 1998 `qwsv`/`glqwcl` interop,
  and physical audio/input checks remain open in the ledger.

## Hexen II (`hexen2`)

- **Canonical key**: `hexen2` (aliases: `hx2`, `hexen-2`, `hexenii`, `hexen-ii`)
- **Base directory**: `data1` (*Portal of Praevus* expansion selected with
  `-portals` / `-game portals`; also supports Hexen II Demo and custom mods
  mounting `.pak`, `.pk3`, and `.zip` archives)
- **Scope**: Raven Software's *Hexen II* (`v1.03` / `v1.11`, Steam App `9060`)
  and *Portal of Praevus* (`portals`, `v1.12`), including 8-hull BSP29
  (`80 B` `dmodel_t`, base vs. `portals` hull 4 bounds, `"MIDI"`/`"CD"`
  worldspawn keys), `RAPO` v50 alias models (separate `num_st`, 16-byte
  triangles, `H2_MF_HOLEY`/T7G1/T4A4 transparency), `IDSP` v2 sprites,
  `strings.txt`, `puzzles.txt`, `infolist.txt`, `maplist.txt` (`progs2.dat`
  hub selector), `gfx/menu/conchars.lmp`, 6-hull physics (`ent.hull`,
  `H2_SOLID_PHASE`, `H2_MOVETYPE_*`, `movechain`), hub level persistence
  (`changelevel <map> [startspot]`), `H2_CE_*` client effects, Hexen II HUD
  (`+showinfo`, `+infoplaque`, `invleft`/`invright`/`invuse`), and native
  class/difficulty menus (Paladin, Crusader, Necromancer, Assassin, plus
  Demoness in *Portal of Praevus*).
- **Module boundary**: Architecture-neutral 64-bit-safe HexenC v6 bytecode VM
  (`progs.dat` / `progs2.dat`, CRCs `38488`, `26905`, and `14046`, dynamic
  field remapping, `CALL1H..8H`, `FETCH_GBL_*`, `CSTATE`/`CWSTATE`, `OP_RAND*`,
  and all 118 Hexen II builtins), supported identically on Windows x64
  (`win64-dev`), Windows x86 (`win32-dev`), Linux, and macOS builds without
  native DLL architecture constraints.
- **Protocols**: Raven Protocol `18` (v1.11) and Protocol `19` (v1.12 / *Portal
  of Praevus*) over loopback and UDP (default port `26900`, `"HEXENII"`
  control-packet handshake).
- **Current status**: Fixture-verified on Windows x64 (`win64-dev`) and Windows
  x86 (`win32-dev`) via `hexen2_compat_tests`, headless `fntech2.ded.exe`, and
  windowed OpenGL & Vulkan visual parity captures against a clean-room
  synthetic `data1/` fixture. Live retail verification against user-supplied
  `data1/pak0.pak`, `pak1.pak`, and `portals/pak3.pak` installations and
  bidirectional retail peer interop remain open in the compatibility ledger.

## HexenWorld (`hw`)

- **Canonical key**: `hw` (aliases: `hexenworld`, `h2w`, `hwcl`, `hwsv`)
- **Base directory**: `data1` with optional `portals/` and `hw/` layered on top
  (`homedir/hw` > `basedir/hw` > optional `portals/` > `homedir/data1` >
  `basedir/data1`; Siege and custom mods such as `siege` and `hwctf` stack
  above `hw/` via `-game <mod>` or `+set game <mod>`)
- **Scope**: Raven Software's 1998 internet multiplayer expansion for *Hexen II*
  (**HexenWorld**, including Siege mode and the 6th *Dwarf* player class),
  running on user-supplied `data1/` assets plus `hw/pak4.pak` and
  `hw/hwprogs.dat` (with `progs.dat` fallback). Includes Raven Software's
  static Huffman packet compression on UDP `26950` and loopback, 8-byte
  `hw_netchan_t` (no qport), direct OOB `connect <portals> "<userinfo>"`
  handshake, 3-byte `U_*` entity deltas (including `FL_CLASS_DEPENDENT`
  per-class model substitution), 16-bit `PF_*` playerinfo, 40-bit
  `svc_packmissile`, `svc_update_inv` (`SC1_*`/`SC2_*`), 6-hull
  `HW_PlayerMove` prediction (standing hull 1 vs. crouched hull 3, foot-origin
  shift, `hasted`, flying, waterjump, spectator), Siege top HUD banner,
  HexenWorld Rankings scoreboard (`PING | TIME | FRAGS | CLASS | TEAM | NAME`),
  Huffman-aware `slist` server queries, self-contained `.qwd` (28-byte usercmd
  with `light_level`) recording/playback with demo scrubber bar, and OpenGL +
  native Vulkan rendering with OpenAL Soft audio.
- **Module boundary**: Architecture-neutral 64-bit-safe HexenC v6 bytecode VM
  supporting all five official `hwprogs.dat` CRCs (`25203`, `61593`, `40218`,
  `48691`, `27922`), Siege globals/fields, and the 121-entry `hw_pr_builtins[]`
  table identically across Windows x64, Windows x86, Linux, and macOS.
- **Protocols**: HexenWorld Protocol `24` / `25` / `26` over Huffman-compressed
  loopback and UDP (default port `26950`).
- **Current status**: Fixture-verified on Windows x64 (`win64-dev`) and Windows
  x86 (`win32-dev`) via `hw_compat_tests`, headless Win64 & Win32
  `fntech2.ded.exe`, windowed Win64 OpenGL & native Vulkan + Win32 OpenGL
  visual parity renders, live UDP `26950` Huffman Vulkan ↔ `fntech2.ded.exe`
  Siege multiplayer + chat, and cross-process `.qwd` record/playback + corrupt
  rejection against a clean-room synthetic fixture. Live retail verification
  against user-supplied `data1`/`hw/pak4.pak`/`hwprogs.dat` installations and
  bidirectional retail `hwsv`/`hwcl` peer interop remain open in the
  compatibility ledger.

## Quake II (`q2`)

- **Canonical key**: `q2` (aliases: `quake2`, `q2-retail`)
- **Base directory**: `baseq2` (mission packs and expansions selected with
  `+set game xatrix`, `rogue`, `ctf`, `zaero`, `jugfull`/`juggernaut`, CLI
  shortcuts `-zaero` and `-juggernaut`/`-jugfull`/`-jugg`/`-jug`, live
  `mod_switch <mod>`, or the Classic / Modern **Mods & Expansions** menu)
- **Scope**: Original retail Quake II (`3.05` through `3.20` and `3.21` GPL),
  official expansions (*The Reckoning*, *Ground Zero*, *Threewave CTF*), and
  commercial expansions including *Zaero* (Team Evolve, 1998 — VFS `.cin`
  streaming from `pak0.pak`, `sv_allow_index_overflow` classic sound-table
  resilience, `gl_polyblend` userinfo, `zdm6` CD track `1` silence, 9 Zaero
  weapon/item bindings, and 20-map campaign `MapDB`) and *Juggernaut: The New
  Story* (Canopy Games, 1998 — `baseq2` game-library inheritance, Yamagi-compatible
  `sv_entfile` `maps/<map>@<crc>.ent` mapfixes with syntax & inline-submodel
  validation, VFS `.cin` streaming, and campaign ordering with BSP `worldspawn`
  title extraction).
- **Native module boundary**: Retail Windows game modules are 32-bit x86
  (`gamex86.dll`, API v1/v2/v3 adapted via `game3_proxy` and `game3_convert`,
  including pre-3.20 root-directory `gamex86.dll` fallback after mod dir and
  `baseq2/`). Loading retail `gamex86.dll` (including retail *Zaero*) requires
  a 32-bit Windows x86 build (`win32-dev`); data-only expansions such as
  *Juggernaut* inherit `baseq2`'s matching game module on either 32-bit or
  64-bit builds. KMQuake2-ABI modules (`kmq2gamex86.dll`/`kmq2gamex64.dll`)
  inside classic `q2` mod directories are flagged honestly as `kmq2 ABI` rather
  than misloaded.
- **Protocols (`q2proto`)**: Vanilla `34`, R1Q2 `35`, Q2PRO `36`, and classic
  demos across protocols `26`–`34`. Retail classic `137,216 B` `.sv2` /
  `server.ssv` savegames are enabled by default for `q2` (auto-detecting
  `SSV2`/`SAV2` vs retail binary on load).
- **Current status**: Playable on Windows x86 (`win32-dev`). Retail `3.20`
  `baseq2`, `xatrix`, `rogue`, `ctf`, full retail *Zaero* (`zaero/gamex86.dll`,
  20/20 maps, VFS `elogo.cin`+`zlogo.cin`, Visor HUD, 4 Protocol `31` demos,
  classic saves, live Vulkan `mod_switch`, Protocol `34`/`36` MP), and full
  retail 1998 *Juggernaut* CD (`jugfull/`, 25/25 maps `base1`–`jug21` +
  `jdm1`/`2`/`4`/`5`, real Yamagi `jug13@7ed4.ent`/`jug19@a903.ent` mapfixes,
  `ntro.cin`, 2 Protocol `26` demos, custom models/textures/skies, classic
  saves, Protocol `34`/`36` MP) on OpenGL & Vulkan, 8 classic community mods
  (`oblivion`, `lithium`, `3tctf`, `opentdm`, `coopordie`, `stroggdm`,
  `gladiator`, `tourney`), archive precedence & corrupt `.pak` rejection,
  bidirectional retail 1998 `quake2.exe` ↔ `fnTech2` OpenGL classic saves,
  multi-protocol demos (`26`, `31`, `32`, `33`, `34` + `record` + `.mvd2`/GTV),
  bidirectional Protocol `34` multiplayer interop against retail `quake2.exe`,
  and Linux `libcurl` HTTP asset downloads are live-verified. Standalone
  `3.05`–`3.19` retail DLL probes, full manual campaign playthroughs, and
  physical audio/controller sign-off remain open.

## Quake II Demo (`q2-demo`)

- **Canonical key**: `q2-demo` (aliases: `q2demo`, `quake2-demo`)
- **Base directory**: `baseq2`
- **Scope**: All official Quake II shareware and demo releases (`3.05` through
  `3.20` demos, including the `3.05`, `3.12`, `3.14`, `3.19`, and `3.20` demo
  packages and demos, with or without `q2dm1`).
- **Native module boundary**: Retail Windows demo modules are 32-bit x86
  (`gamex86.dll`, supporting both `baseq2/gamex86.dll` and pre-3.20 root-dir
  `<basedir>/gamex86.dll` fallback, API v1/v2/v3). Store auto-discovery is
  disabled for this profile so it never silently mounts a retail Steam
  Rerelease folder; supply `+set basedir` pointing at your demo installation.
- **Current status**: Playable on a `3.20` demo subset on Windows x86
  (`auto` marker detection, `mapdb` fallback, OpenGL & Vulkan, cross-process
  classic save/load, protocol `26`–`34` demo playback, and pre-3.20 root-dir
  `gamex86.dll` fallback verified). Live probes against original standalone
  `3.05`–`3.20` shareware installers remain open.

## Quake II Test (`q2-test`)

- **Canonical key**: `q2-test` (aliases: `q2test`, `quake2-test`)
- **Base directory**: `baseq2`
- **Scope**: The October 1997 pre-release Quake II technology test
  (`q2test.exe`, `baseq2/pak0.pak` with `demo1`–`demo3` and `demos/demo1.dm2`,
  root-directory pre-retail `gamex86.dll`, and retail classic `save0`). As
  noted in id Software's original `readme.txt`, `q2test` is a pre-release
  single-player test build with pre-retail data, 10 Hz input sampling, and
  networking disabled.
- **Native module boundary**: Pre-release Windows module is 32-bit x86
  (`gamex86.dll`, 42-slot pre-retail `game_import_t` / 20-field
  `game_export_t`), isolated through `inc/shared/q2test_game.h` and
  `src/server/q2test_proxy/` alongside the bounds-checked Protocol `25` demo
  decoder (`src/client/demo_q2test.{h,c}`) and pure retail classic save codec
  (`src/server/save_classic.{h,c}`).
- **Current status**: **Supported (Windows x86)** — all four `q2-test` gates
  in the compatibility ledger are `PASS`, live-verified against October 1997
  `E:\Games\Q2TEST` (`demo1`–`demo3` on OpenGL & Vulkan, weapons/inventory,
  cross-process classic save/load + Oct 1997 `save0`, and 582-frame Protocol
  `25` `demos/demo1.dm2`).

## Quake II Rerelease (`q2re`)

- **Canonical key**: `q2re` (aliases: `quake2re`, `q2-rerelease`, `rerelease`)
- **Base directory**: `baseq2` (inside the `rerelease/` installation tree)
- **Scope**: The 2023 Nightdive / id Software *Quake II Rerelease* (Steam,
  GOG, and Microsoft Store editions), including `Q2Game.kpf`, `mapdb.json`,
  `.nav` navigation meshes, MD5 models, KFont, weapon wheel/carousel, and the
  bundled campaigns/expansions.
- **Native module boundary**: Retail Windows Rerelease ships 64-bit x64
  `game_x64.dll` exporting both `GetGameAPI` and `GetCGameAPI`. Loading retail
  `game_x64.dll` requires a 64-bit Windows x64 build (`win64-dev`).
- **Protocols (`q2proto`)**: `Q2REPRO` (`1038`), `KEX_DEMOS` (`2022`), and
  `KEX` (`2023`).
- **Current status**: **Playable on Windows x64 (`win64-dev`, `6 / 8` ledger
  gates `PASS`)**. Stock retail Nightdive `game_x64.dll` (`GetGameAPI` +
  `GetCGameAPI`), `Q2Game.kpf`/`mapdb.json`/`.nav`/natural-sorted archive
  precedence, all 5 retail campaigns (Base, *The Reckoning*, *Ground Zero*,
  *Call of the Machine* up to `35.6 MB` `QBSP`, *Quake II 64*), 20-weapon radial
  weapon wheel + DOF bokeh, dynamic lighting/shadowmapping (`0` Vulkan VUIDs),
  cross-process `SSV2` savegames (`VK -> GL -> VK`), KEX `2022`/`2023` +
  Q2REPRO `1038` + `.mvd2` demos, bidirectional Protocol `1038` `Q2REPRO`
  interop (proprietary PlayFab/Steam transport in `quake2ex_steam.exe` is an
  accepted non-goal), and honest offline service failure are live-verified.
  Subjective physical OpenAL listening/HRTF (`AUD-01`) and physical controller
  hardware sign-off (`INP-01`) remain open in the ledger.

## KMQuake2 / Lazarus (`kmq2`)

- **Canonical key**: `kmq2` (aliases: `kmquake2`, `lazarus`, `kmq2-lazarus`)
- **Base directory**: `baseq2` (mounts `.pak`, `.pkz`, and `.pk3` archives natively;
  supports KMQuake2 multi-mod stacking via `basegame` / `basegame2` / `basegame3`)
- **Scope**: General KMQuake2 `0.20`–`0.21` and *Lazarus* single-player campaigns
  and community mods (including `missionpack`, `zaero`, `rogue`, `xatrix`,
  `awaken2`, `3zb2`, `.pk3` maps, and Lazarus campaign packs), with extended
  limits (`8192` edicts/models, `2048` images, `+/-32768` coordinates), custom
  temp entities, dynamic `svc_fog` / `svc_sky`, loop attenuation, bounds-checked
  zlib `.savz` savegames, Quake 3-style `scripts/*.arena` metadata and
  `levelshots/` previews in Classic & Modern RmlUi menus, and generalized OpenGL
  & Vulkan world + model `.script` material shaders (`animmap`, `scroll`, `turb`,
  `rotate`/`scale`/`stretch`, spherical `envmap`, animated `glow`, `detail`
  mod2x, `alphatest`, `twosided`, `noshadow`, lightmapped translucent glass, and
  planar `mirror` / `func_reflect`).
- **Native module boundary**: Supports both 64-bit (`kmq2gamex64.dll`,
  `kmq2game*.so`/`.dylib`) and 32-bit (`kmq2gamex86.dll`) KMQuake2/Lazarus
  modules through the isolated generalized `kmq2_proxy` (`src/server/kmq2_proxy/`),
  strictly separated from retail `q2` and `q2re`. `fntech2-launcher` surfaces a
  dedicated **KMQuake2 / Lazarus** companion card whenever KMQuake2 modules are
  present under an installation.
- **Current status**: **Playable on Windows x64 (`win64-dev`) and Windows x86
  (`win32-dev`) — `Q2CL-03` closed**. Live-verified across `11 / 11` real Win64
  & Win32 KMQuake2/Lazarus DLLs, cross-process `.savz` save/load on Win64 &
  Win32, Classic & Modern RmlUi `.arena` + `levelshots/` previews, and
  pixel-verified OpenGL & Vulkan world/model `.script` shader parity. Full
  multi-campaign playthroughs and physical audio/controller checks remain open in
  the ledger.

## Gravity Bone (`gravitybone`)

- **Canonical key**: `gravitybone` (aliases: `gb`, `gravity-bone`)
- **Base directory**: `baseq2` (single-player only; mounts `.pk3` and `.pak`
  archives in KMQuake2 precedence order)
- **Scope**: Blendo Games' *Gravity Bone* (2008 / Steam App `974090`),
  including `parlo1` (*Friendly Mutton Chops*), `hof1` (*Bad Finger Boogie*),
  `video/b01.roq` and `video/blank.cin` cinematics, archive-backed Ogg Vorbis
  music (`music/*.ogg`), KMQuake2 `.script` materials (`envmap`, `trans`,
  `blendfunc`, `twosided`, `noshadow`, `fullbright`, `glow`, `tcmod`), Blendo
  HUD (`STAT_HINTTITLE`, `STAT_HUDMSG`, `STAT_USEABLE`, `STAT_WEAPBOX`,
  viewfinder/photo counter, `picn2`, vignette), and Blendo temp entities.
- **View and lighting** — Standalone Gravity Bone starts at 80° and widens
  the angle on wide screens. Set `cl_gunfov 0` to keep items in step with
  the camera. **Blendo Bloom (SDR)** uses the [game’s colour glow](fntech2/2026-12-18-blendo-lighting.md)
  on OpenGL and Vulkan. Turn it off to use the general bloom settings.
- **Menus** — In Classic and Modern, choose **Career → Start New Game** to
  begin at *Friendly Mutton Chops*. **Load Game** lists quick saves and level
  entry separately from the 19 manual slots. **Save Game** becomes available
  during play. **Options** groups Sound, Controls and Display first, with
  additional fnTech2 settings in **More Options**. Modern uses the game's
  lettering, illustrations and quit poster. The pause menu dims the level
  behind it. Set `cl_menuBlur 1` if you prefer a blurred background.
- **Console** — Modern uses a translucent black console with white text
  and an orange lower edge. Set `ui_opaque_backing 1` for an opaque
  background or `con_retained 0` for the Classic console.
- **Default controls** — Left click uses the selected item. Press **E** to
  interact, scroll up for the previous item, and scroll down or right click
  for the next. **F6** quicksaves and **F9** quickloads. To rebind these,
  open **Options → Controls → Customize Keys** in either menu.
- **Native module boundary**: Retail Windows Gravity Bone ships 32-bit x86
  `kmq2gamex86.dll` (KMQuake2 API v3 with 47 `game_import_t` entries,
  `LARGE_MAP_SIZE`, `NEW_ENTITY_STATE_MEMBERS`, `NEW_PLAYER_STATE_MEMBERS`,
  isolated through `src/server/kmq2_proxy/`). Loading retail `kmq2gamex86.dll`
  requires a 32-bit Windows x86 build (`win32-dev`).
- **Loading existing saves** — The Windows x86 client restores the first
  mission's waterfall effect when Windows moves the game DLL. Existing
  fnTech2 saves work without conversion. [Reload tests](fntech2/2026-12-17-gravitybone-save-relocation.md)
  covered both missions across OpenGL and Vulkan.
- **Current status**: Live-verified on Windows x86 (`win32-dev`) across both
  OpenGL and Vulkan (`parlo1`, `hof1`, `b01.roq+hof1`, `music/elena.ogg`,
  `menu_main`, `STAT_HINTTITLE`, `STAT_WEAPBOX`, `ch1.tga` crosshair, `.script`
  materials, and save/load across restarts). Full end-to-end playthrough and audio
  balance sign-off remain open in the ledger.

## Thirty Flights of Loving (`tfol`)

- **Canonical key**: `tfol` (aliases: `thirtyflightsofloving`,
  `thirty-flights-of-loving`, `thirtyflights`)
- **Base directory**: `baseq2` (single-player only; mounts `.pk3` and `.pak`
  archives in KMQuake2 precedence order, supporting the main campaign,
  developer commentary mode `commentary 1`, and bundled Gravity Bone levels)
- **Scope**: Blendo Games' *Thirty Flights of Loving* (2012 / Steam App
  `214700`), extending Gravity Bone with 59 KMQuake2 `game_import_t` entries
  (full VFS file/seek/tell API), `cvar_t` `integer`/`description` tail,
  `commentary` mode, 4× fly speed multiplier, `_intro.ogg` → loop `.ogg` music
  transitions, `barsong` menu soundtrack, 45 RPM LP loading screen
  (`loadscreen.pcx` / `loadscreen_gb`), `RDF_LETTERBOX`/`RDF_CAMERAEFFECT`,
  `STAT_ATTACHMENT1/2`, `STAT_GUNARMS`, `STAT_MOVESLOW`, `EV_LOUDSTEP`,
  `TE_BLOODCOUGH`/`TE_LOBBYGLASS`/`TE_SHRED`, and TFoL `TE_HEATBEAM` (music
  notes), `TE_HEATBEAM_SPARKS` (hearts), and `TE_EXPLOSION1_NP` (waterfall)
  effects.
- **View and lighting** — Both stories use the Thirty Flights camera
  (90° at 4∶3) and the same [colour glow](fntech2/2026-12-18-blendo-lighting.md) on
  OpenGL and Vulkan. Set `cl_gunfov 0` for matching item framing. Disable
  **Blendo Bloom (SDR)** to use the general bloom settings.
- **Career** — Choose **1. Thirty Flights of Loving** to start Hair Fascinator
  or **2. Gravity Bone** for the included story. The **Developer Commentary**
  line beneath each title starts that story with commentary. Choosing the
  title again starts a normal game. Both Classic and Modern use the small
  pause card during play. Modern adds **Resume**.
- **Saves** — **Save Game** is available during play. The 23 manual slots
  run from `save2` through `save24`. Load Game also lists level entry
  (`save0`), the checkpoint (`save1`) and quicksaves. **F6** quicksaves
  and **F9** quickloads.
- **Controls** — **E** interacts, left click uses an item and the wheel cycles
  items. Open **Options → Controls → Customize Keys** to change bindings.
  Set `con_retained 0` for the Classic console.
- **Native module boundary** — The tested Windows Steam installation contains
  `baseq2/kmq2gamex86.dll`. Use the Windows x86 client. A 64-bit build requires
  a matching `kmq2gamex64` module for its platform.
- **Current status** — [Windows x86 retail checks](fntech2/2026-12-18-tfol-menus-and-reloads.md)
  covered both menus, the console, both stories with and without commentary
  and repeated OpenGL and Vulkan loads. The 64-bit module evidence comes from
  an ABI probe. Full playthroughs, listening checks and hands-on input remain open.

## AQtion (`aqtion`)

- **Canonical key**: `aqtion` (aliases: `aq2`, `action`, `actionquake2`)
- **Base directory**: `action` (standalone — does not require `baseq2/`; mounts
  `.pak` and `.pkz` archives, with classic Quake II installs containing an
  `action/` mod subfolder remaining `q2` under `auto` detection)
- **Scope**: Standalone *AQtion* / *Action Quake 2: The Next Generation*
  (Steam App `1978800`), including teamplay (`action/action.ini`), deathmatch,
  CTF, domination, jump mode, `aq2rtx.pkz` MD3 models, `.loc` locations,
  sniper scope zoom, IR vision goggles (`RDF_IRGOGGLES`), and Q2PRO Protocol
  `36` / R1Q2 `35` / Vanilla `34` networking.
- **Native module boundary**: Ships cross-platform classic API v3 modules
  (`gamex86_64.dll` / `gamex64.dll` on Win64, `gamex86.dll` on Win32,
  `gamex86_64.so` / `gamei386.so` on Linux, `gamex86_64.dylib` /
  `gamearm64.dylib` on macOS) either directly inside `action/` or under
  multi-platform `action/<platform>/` subfolders (`win64`, `win32`, `linux`,
  `macos`), bridged through `game3_proxy` with scoped `basedir` CWD support for
  `action/action.ini` and `10 Hz` stock `sv_fps` (`GMF_VARIABLE_FPS` supported).
- **Current status**: Playable on Windows x64 (`win64-dev`) and Windows x86
  (`win32-dev`). Standalone `action/` mounting, `auto` detection, `action/win64/`
  lookup, OpenGL rendering (`base1`, `q2dm1`, AQ2-TNG v2.81 Team Selection
  Menu, `aq2rtx.pkz` MD3 viewmodels, AQ2 HUD), OpenAL Soft audio, and live
  Win64 Protocol `36` client/server play are verified against compiled GPL
  `aq2-tng` modules. Live verification against the official Steam AQtion asset
  pack, public AQtion servers, and Vulkan rendering remains open.

## D-Day: Normandy (`dday`)

- **Canonical key**: `dday` (aliases: `dday-normandy`, `ddaynormandy`, `normandy`)
- **Base directory**: `dday` (standalone — does not require `baseq2/`; mounts
  `.pak` and `.pkz` archives plus loose `dday/` content, with classic Quake II
  installs containing a `dday/` mod subfolder remaining `q2` under `auto`
  detection)
- **Scope**: Standalone GPL *D-Day: Normandy* WWII tactical multiplayer/bot FPS
  (`PowaBanga/DDaynormandyFPS`, `coringao/dday-normandy`, `InFerYes/dday`),
  including Allied/Axis faction & MOS class selection (`usa`, `grm`, `gbr`,
  `rus`, `pol`, `ita`, `jpn`, `usm`), `.ent` map overrides, campaigns, MOTD,
  built-in AI bots, and Q2PRO Protocol `36` / R1Q2 `35` / Vanilla `34`
  networking.
- **Native module boundary**: Ships cross-platform classic API v3 modules
  (`gamex86_64.dll` / `gamex64.dll` / `gamex86_64.real.dll` on Win64,
  `gamex86.dll` / `gamex86.real.dll` on Win32, `gamex86_64.so` /
  `gamex86_64.real.so` / `gamei386.so` / `gamei386.real.so` on Linux, and
  `.dylib` on macOS) either directly inside `dday/` or under `dday/<platform>/`,
  bridged through `game3_proxy` with `longjmp`-safe scoped `basedir` CWD
  support for `dday/motd.txt`, `dday/ents/*.ent`, `dday/campaigns/`,
  `dday/navigation/`, and legacy faction DLLs, plus `10 Hz` stock `sv_fps`.
- **Current status**: Playable on Windows x64 (`win64-dev`) and Windows x86
  (`win32-dev`). Standalone `dday/` mounting, `auto` detection, `.real.dll`
  fallback, `dday/ents/*.ent` and `dday/motd.txt` loading via scoped `basedir`
  CWD, OpenGL/Vulkan rendering, team/class menus, OpenAL Soft audio, and live
  Win64 Protocol `36` client/server play are verified against compiled GPL
  `InFerYes/dday` modules. Live verification against the full upstream
  standalone `DDaynormandyFPS` asset pack and public D-Day servers remains
  open.

## Digital Paint: Paintball 2 (`paintball2`)

- **Canonical key**: `paintball2` (aliases: `pb2`, `pball`, `dpball`)
- **Base directory**: `pball` (standalone — does not require `baseq2/`; mounts
  `.pak` and `.pkz` archives plus loose `pball/` content, executes
  `configs/default.cfg`, with classic Quake II installs containing a `pball/`
  mod subfolder remaining `q2` under `auto` detection)
- **Scope**: Standalone GPL *Digital Paint: Paintball 2* (official Build 48),
  including CTF/elimination/siege paintball gameplay, built-in `dp_botlib.dll`
  bots, hierarchical `SKM1`+`SKP` skeletal player and weapon models with
  multi-mesh `pb2{r,b,p,y}.skin` team skins, `hr4/` 4× high-resolution world
  textures and skyboxes (`CS_SKY` fog-suffix stripping), Paintball 2 Protocol
  `34` extensions (`TE_PAINT_GRENADE`, `TE_DEBUG_LINE`, `build=48` userinfo),
  and the native Paintball 2 HUD (`cl_hudstyle 1`).
- **Native module boundary**: Official Paintball 2 Build 48 ships 32-bit x86
  `pball\gamex86.dll` (classic API v3) alongside `dp_botlib.dll`, bridged
  through `game3_proxy` with `longjmp`-safe scoped `basedir` CWD support for
  `pball/configs/rotation.txt`, `pball/maps/ent/*.ent`, `botnav/*.botnav`, and
  `dp_botlib.dll`, plus `10 Hz` stock `sv_fps`. Loading official Build 48
  `pball\gamex86.dll` requires a 32-bit Windows x86 build (`win32-dev`).
- **Current status**: Playable on Windows x86 (`win32-dev`). Standalone
  `pball/` mounting, `auto` detection, 6-map dedicated sweep, OpenGL and native
  Vulkan parity (`arenaball`, `castle1`, `pb2dm1`, `1024×1024` `env/hr4/*.jpg`
  skyboxes, 7-mesh SKM1+SKP team players and world weapons, native Paintball 2
  HUD), Protocol `34` `.dm2` demo record/playback, live Protocol `34` interop
  against the official retail `paintball2.exe` Build 48 dedicated server
  (Direction A, `0` spurious downloads), and `fntech2.exe` ↔ `fntech2.ded.exe`
  UDP Protocol `34` are live-verified. Interop Direction B (retail graphical
  `paintball2.exe` client → `fntech2.ded`), custom Paintball 2 `.txt` menus,
  client-side scoreboard/vote UI, and 3D world flag indicators remain open.

## Kingpin: Life of Crime (`kingpin`)

- **Canonical key**: `kingpin` (aliases: `kp`, `kpin`, `kingpin-life-of-crime`)
- **Base directory**: `main` (standalone — does not require `baseq2/`; mounts
  `.pak` and `.pkz` archives plus loose `main/` content, Steam App `38430` /
  GOG / Interplay discovery, `fntech2_kingpin.cfg`, `fntech2_kingpin_server.cfg`,
  and Kingpin key aliases `U_ARROW`/`D_ARROW`/`L_ARROW`/`R_ARROW`/`ESC` plus
  `+activate` (`KP_BUTTON_ACTIVATE`))
- **Scope**: Xatrix Entertainment / Interplay's *Kingpin: Life of Crime* (1999),
  including standalone `main/` archive probing (`Pak0.pak`, `maps/sr1.bsp`,
  `models/actors/thug/head.mdx`, `pics/h_man10.tga`), clean-room `IDPX` v4 MDX
  multi-subobject model loading & per-subobject skin/hide-mask rendering across
  OpenGL and Vulkan, embedded-palette Kingpin `.pcx` textures and `.tga` wall /
  HUD / actor textures (`SURF_ALPHA` → `SURF_ALPHATEST`), clean-room Protocol
  `31`/`32` wire & `.dm2` demo codec (default UDP port `31510`, 3104
  configstrings, keeping `q2proto/` upstream-clean), OpenAL `voice_pitch` &
  Kingpin `actors/player/` sexed sounds, world fog, lightflares, directional
  `CS_JUNIORS`, all Kingpin temp-entity / muzzleflash / footstep events,
  `Kingpin_Pmove`, Base85 savegame bridging, and the Kingpin HUD/layout engine.
- **Native module boundary**: Official retail Kingpin (`v1.00`–`v1.21`) and the
  1999 Kingpin Demo ship 32-bit Windows x86 `main\gamex86.dll` (`GetGameAPI`
  v3), bridged through fnTech2's isolated `kingpin_proxy` (`src/server/kingpin_proxy/`)
  with automatic runtime detection of Retail (49-slot import / 92-byte export /
  848-byte `entity_state_t` / 1028-byte `edict_t`) and 1999 Demo (48-slot import
  / 88-byte export / 844-byte `entity_state_t` / 1020-byte `edict_t`,
  `MAX_SOUNDS=256` configstring normalization, and pre-`TE_GUNSHOT_VISIBLE`
  temp-entity boundary normalization) plus a `longjmp`-safe scoped `basedir` CWD
  guard (`"."` shadow `basedir` cvar avoiding `gamex86.dll`'s 64-byte stack
  buffer overflow on long install paths). Loading official 32-bit
  `main\gamex86.dll` requires a 32-bit Windows x86 build (`win32-dev`); 64-bit
  builds compile cleanly and can load a matching 64-bit module if supplied.
- **Current status**: Playable on Windows x86 (`win32-dev`) against the official
  1999 Kingpin Demo (`sr1`, `sr2`, `sr3`, `bar_sr`, `pawn_sr`, `sewer`, `bike`).
  `auto` profile detection, 7-map dedicated sweep, pixel-accurate OpenGL and
  native Vulkan visual parity (multi-part MDX actors & skins, 4-part first-person
  weapon viewmodels, Pawn-O-Matic panels, HUD, `.tga` world & skyboxes),
  cross-process `save`/`load` round-trip, native Protocol `31` `.dm2` demo
  record/playback, live UDP Protocol `31` client↔server on port `31510`, and
  `fntech2-launcher` discovery/emblem are live-verified. Full retail Kingpin
  `v1.00`–`v1.21` campaign playthroughs, retail `kingpin.exe` bidirectional
  multiplayer interop, and physical audio/input verification await a
  user-supplied full retail installation.

## SiN (`sin`)

- **Canonical key**: `sin` (aliases: `sin1`, `singold`, `sin-gold`, `sin_gold`)
- **Base directory**: `base` (standalone — does not require `baseq2/`; mounts
  `.sin` `SPAK`/`SRPK`, `.pak`, and `.pkz` archives in natural order; supports
  *Wages of Sin* `+set game 2015` and *SiN Capture the Flag* `+set game ctf`)
- **Scope**: Ritual Entertainment's *SiN* (1998) / *SiN Gold* (Steam App
  `1313`), including `SPAK` and `SRPK` `.sin` archives, `RBSP` v1 maps (`180 B`
  texinfo, `36 B` faces, `16` lightmap styles, `BSPX` `DECOUPLED_LM`/
  `FACENORMALS`), `.swl` mipmapped paletted textures (256-entry magenta
  color-key transparency with edge RGB bleed), `SDEF` (`.def`) + `SBM` + `SAM`
  animated models (per-group hit-location damage multipliers, bones, frame
  commands, weighted random aliases), `SPRT` (`.spr`) sprites, `.mus`
  interactive soundtracks, SiN HUD (health/armor icons, head/body/legs armor
  zones, clip/reserve ammo, exit sign, powerup timer), and `fntech2-launcher`
  Steam/local discovery.
- **Native module boundary**: Retail 1998 *SiN* and *SiN Gold* ship 32-bit x86
  `gamex86.dll` exporting `GetGameApi` (API v13 / v14, 90 `sin_game_import_t`
  slots and 29 `sin_game_export_t` fields), isolated through
  `inc/shared/sin_game.h` and `src/server/sin_proxy/` (SiN feet-at-origin
  `Sin_Pmove`, Möller–Trumbore `fulltrace` hit-location raycasting, `Surf_*`,
  `CalcCRC`, `SoundLength`, and ASCII85/JSON savegame bridging). Loading retail
  32-bit `gamex86.dll` requires a 32-bit Windows x86 build (`win32-dev`).
- **Protocols**: Extended Q2PRO v2 (`1038`) and extended `.dm2` demos (`3436`)
  for local/fnTech2 play, with retail SiN Protocol `41` admitted by the profile
  (native Protocol `41` wire interop remains open).
- **Current status**: **Assets & ABI verified (Windows x64 & x86)**. Real SiN
  `SRPK` (`pak0.sin`), `RBSP` v1 (`silo`, `museum`), `.swl`, `.def`/`.sbm`/
  `.sam` multi-frame animated characters & viewmodels, `.mus` OpenAL playback,
  SiN HUD, save/load round-trip, `.dm2` demo record/playback, and live OpenGL ↔
  Vulkan visual parity are verified alongside a clean-room v14 ABI probe DLL
  (`sin_probe_game`) on both `win64-dev` and `win32-dev`. Live verification
  against a legitimate retail 1998 *SiN* / *SiN Gold* installation (32-bit
  `gamex86.dll`, retail `SPAK` `pak0.sin`, *Wages of Sin* `2015/`) and retail
  Protocol `41` multiplayer interop remain open in the ledger.

## Heretic II (`heretic2`)

- **Canonical key**: `heretic2` (aliases: `htic2`, `heretic-ii`, `heretic-2`, `hereticii`)
- **Base directory**: `base` (standalone — mounts `Htic2-*.pak` archives with
  `Htic2-1.pak > Htic2-0.pak` precedence, `Music/track%02d.ogg`, and
  `base/video/*.smk`)
- **Scope**: Raven Software / Activision's *Heretic II* (1998, retail v1.06 /
  v1.07h Enhancement Pack), including `.m8` palettized and `.m32` RGBA textures,
  16-node `.fm` Flex Models (with per-node `H2_FMNI_NO_DRAW` mesh hiding for
  Corvus's armor, weapons, and limbs), `.sp2` sprites, `.fnt` proportional
  fonts, `.bk` tiled book backgrounds (`book/Back/b_conback8.bk`), `pics/Skies/`
  skyboxes, `H2_NormalizeSurfFlags` material-bit isolation, FFmpeg
  `smackvideo`/`smackaudio` `.smk` cinematics, 14-track OGG music, `gamemsg.txt`
  / `levelmsg.txt` localization, `CS_MODELS`/`CS_SOUNDS` token decompression,
  damped third-person camera (`cl_camera_*`), clean-room Client Effects, native
  `CS_STATUSBAR` HUD interpreter, retail `server.ssv` + `123,136 B` `<map>.sv2`
  savegames, and UDP port `28910` networking (Protocol `51` codec + internal
  `1038` transport).
- **Native module boundary**: Retail Windows *Heretic II* ships 32-bit x86 DLLs
  (`base/gamex86.dll`, `base/Player.dll`, and root `H2Common.dll`, which imports
  9 symbols from `quake2.dll`). fnTech2 provides a clean-room Win32 x86
  `quake2.dll` bridge shim (`src/common/h2_quake2_shim.c`), pre-init fixed base
  reservation (`H2_ReserveNativeModuleBase()` so retail non-ASLR saves restore
  cleanly across restarts), and an isolated 77-slot server proxy
  (`src/server/heretic2_proxy/`). Running retail `gamex86.dll` requires a
  32-bit Windows x86 build (`win32-dev`); 64-bit builds (`win64-dev`) report
  the x86-on-x64 mismatch honestly and support 64-bit Heretic II modules (as
  verified with `heretic2_probe_game.dll`).
- **Current status**: Playable on Windows x86 (`win32-dev`). Auto-detection
  (`Htic2-0.pak`), launcher discovery with automatic Win32 dispatch, 6-map
  dedicated sweep + coop (`ssdocks`, `sswarehouse`, `sstown`, `tutorial`,
  `dmandoria`, `andplaza`), OpenGL and native Vulkan visual parity (including
  live `VK -> GL` `vid_restart force`), exact 16-node Corvus mesh hiding,
  third-person camera, native HUD, Tome of Power `.bk` console background,
  OGG music, `.smk` video/audio decoding, `.dm2` demo record/playback,
  cross-process `save`/`load` (`ssdocks` & `sswarehouse`) + direct retail
  `save0` loading, and live UDP `28910` `fntech2.ded` ↔ `fntech2` Vulkan
  multiplayer (`0` failed downloads) are live-verified. Bidirectional Protocol
  `51` wire interop directly against retail `Heretic2.exe`, playback of retail
  Protocol `51` `.dm2` captures, full single-player campaign playthrough, and
  custom Heretic II `.cfg`/book menus remain open in the ledger.

## Daikatana (`daikatana`)

- **Canonical key**: `daikatana` (aliases: `dk`, `dk1`, `john-romeros-daikatana`)
- **Base directory**: `data` (standalone — does not require `baseq2/`; mounts
  72-byte Daikatana `.pak` archives with RLE/back-reference decompression plus
  `.pkz` and loose `data/` content, Steam App `242980` / GOG / local discovery)
- **Scope**: *John Romero's Daikatana* (2000 Ion Storm / Eidos, retail &
  official April 2000 Demo), including `data/pak1..6.pak`, `IBSP` v41 maps
  (`21` lumps including RGB light-color and plane-face lumps, `32 B` leafs,
  remapped surface/content flags), WAL v3 (`892 B` header + embedded `768 B`
  palette), 8/24/32-bit BMP (with index `255` and magenta `RGB(255,0,255)`
  chroma-key transparency + `pics/colormap.bmp`), DKF fonts, `CVSC` XOR `0x96`
  `.vsc` data tables (`weapons.vsc`, `aidata.vsc`, `monstersounds.vsc`,
  `mapnames.vsc`), `e*decoinfo.csv` decorations, `DKMD` v1 (8-bit) and v2
  (11-10-11 packed) multi-surface models, `env/32bit/` skyboxes, worldspawn
  fog, plural `sounds/` resolution with Microsoft IMA ADPCM (`0x0011`) WAV
  decoding and `music/*.mp3` streaming, authentic `pics/statusbar/` HUD
  (portraits, 4-window bar, 7-slot weapon strip, save gems, XP/boosts), and
  `dkchars`/`dkqcon` console art.
- **Module boundary**: Retail Daikatana ships closed-source Windows DLLs
  (`dlls/physics.dll`, `world.dll`, `weapons.dll`, `gce.dll`) without a public
  GPL-compatible SDK; fnTech2 never reverse-engineers or loads them. Instead,
  fnTech2 runs an architecture-neutral **clean-room GPL built-in Daikatana
  server runtime** (`src/daikatana/`) driven directly by the user's retail/demo
  asset tables, running identically on Windows x64 (`win64-dev`), Windows x86
  (`win32-dev`), Linux, and macOS builds over Protocol `36` (default UDP port
  `27992`) with `.dm2` demos and cross-process JSON saves.
- **Current status**: Playable on both Windows x64 (`win64-dev`) and Windows
  x86 (`win32-dev`). Auto-detection, 9-map official Demo sweep (`e1m1a`–`e3dm2`),
  OpenGL and native Vulkan visual parity (`e1m1a` + Daikatana + Superfly &
  Mikiko, `e2m2a`, `e3m2a`, `e1dm1`), live GL ↔ VK ↔ GL switching, IMA ADPCM
  SFX decoding (`0` errors across `1,441` demo WAVs), cross-process save/load,
  `.dm2` demo record/playback, and live UDP `27992` multiplayer (`0` download
  failures) are live-verified. Full 4-episode retail campaign data/cutscenes,
  closed-source retail `dlls/*.dll` loading, and closed-source `daikatana.exe`
  wire/save interoperability remain open in the ledger.

## Anachronox (`anachronox`)

- **Canonical key**: `anachronox` (aliases: `anox`, `anoxdata`)
- **Base directory**: `anoxdata` (standalone — does not require `baseq2/`;
  mounts all 11 retail `ADAT` v9 `.dat` archives — `BATTLE.dat`,
  `GAMEFLOW.dat`, `GRAPHICS.dat`, `MAPS.dat`, `MODELS.dat`, `OBJECTS.dat`,
  `PARTICLES.dat`, `SCRIPTS.dat`, `SOUND.dat`, `SPRITES.dat`, `TEXTURES.dat` —
  plus loose `MUSIC/`, `SOUND/`, and `CONFIGS/` folders)
- **Scope**: 2001 Ion Storm / Eidos Interactive *Anachronox* (full 2-CD retail
  release, Steam App `242940`, GOG, and the official July 2001 Demo), including
  `IBSP` v38 maps (98 retail maps across Anachronox, Sunder, Democratus,
  Hephaestus, Sender Station, Krapton, Hive, and Limbus), `ATD1` procedural /
  animated textures, 8/24/32-bit `BMP`, multi-surface `MD2` v15 (`ver_hi=0/1/2`)
  and `MDA1` model profiles, two-sided alpha-tested foliage and world grates on
  OpenGL and Vulkan, VFS MP3 soundtrack playback, native `GRAPHICS.dat` party
  HUD (portraits, plaques, FatStat, Fatima dialogue), `.dm2` demo recording and
  playback, and cross-process JSON save/load.
- **Module boundary**: Architecture-neutral clean-room built-in RPG server
  runtime (`FNTECH2_MODULE_ABI_ANACHRONOX`), runnable identically on Windows x64
  (`win64-dev`), Windows x86 (`win32-dev`), Linux, and macOS with zero
  proprietary retail DLL dependencies (`anox.exe`, `gamex86.dll`, `anoxgfx.dll`,
  and `PLUGINS/*.dll` are intentionally never loaded).
- **Current status**: Playable on both Windows x64 (`win64-dev`) and Windows
  x86 (`win32-dev`). Full 2-CD retail (`18,645` archive files, `98` BSP maps)
  and July 2001 Demo mounting, OpenGL and Vulkan visual parity (`whitendon`,
  `bricksb`, `hephaestus`, `levant`, `rowdys`, `baltown`, `senderss`,
  `demo_levant` with alpha-tested foliage, grates, skyboxes, and fog), native
  `GRAPHICS.dat` HUD, party switching/combat/MysTech/FatStat commands, live
  GL ↔ VK ↔ GL switching, cross-process JSON save/load, and `.dm2` demo
  record/playback are live-verified. Full binary `.ape` bytecode VM quest
  scripts, Cinemachronox `.s` cutscenes, and full 98-map campaign playthrough
  sign-off remain open in the ledger.

## UFO: Alien Invasion (`ufoai`)

- **Canonical key**: `ufoai` (aliases: `ufo`, `ufo-ai`, `ufoalieninvasion`)
- **Base directory**: `base` (standalone — does not require `baseq2/`; mounts
  `base/0*.pk3` archives plus loose `base/` files, with `fntech2_ufoai.cfg`
  profile-scoped configs)
- **Scope**: Standalone GPL *UFO: Alien Invasion* 2.5 turn-based tactical
  strategy and global defense campaign (`ufoaiorg/ufoai` `ufoai_2.5`),
  including BSP v78 multi-tile loading, Random Map Assembly (`sv_rma`) and 3D
  grid pathfinding/tracing, `.ufo` script engine, declarative UI framework
  (`base/ufos/ui/*.ufo`), Campaign (`HARD_LINKED_CGAME=1`: 3D Earth Geoscape
  and 2D flat map, PHALANX bases, facilities, research, aircraft, equipment,
  and gzipped XML `.savx` saves), Battlescape tactical combat, Skirmish, and
  Multiplayer. Built directly on fnTech2's unified OpenGL & Vulkan
  `R_Mesh3D`/`R_UI` renderers (live-switchable via `r_renderer`), OpenAL Soft +
  FFmpeg audio, FreeType 2 TrueType font rasterizer, SDL3/native input,
  self-contained C++ XML DOM, and self-contained GNU `.mo` localization loader
  (zero `SDL 1.2`, `SDL_mixer`, `SDL_ttf`, `mxml`, or `libintl` dependencies).
- **Native module boundary**: Official Windows UFO:AI 2.5 ships 32-bit x86
  `base/game.dll` (`GAME_API_VERSION = 10`, `sizeof(game_import_t) == 332`,
  `offsetof(game_import_t, Trace) == 0x2c`). Loading the official Windows 2.5
  `base/game.dll` requires a 32-bit Windows x86 build (`win32-dev`); 64-bit
  builds (`win64-dev`) reject 32-bit PE modules honestly with a clear
  architecture diagnostic and require a matching 64-bit `game.dll` / `game.so`.
- **Protocols**: UFO:AI TCP Protocol `18` (default port `27910`), interoperable
  in both directions with official UFO:AI 2.5 `ufo.exe` and `ufoded.exe`.
- **Current status**: Playable on Windows x86 (`win32-dev`) against the
  official UFO:AI 2.5 release (`11` `0*.pk3` archives / `8,092` files and
  unmodified 32-bit `base/game.dll`). Dedicated server RMA (`+village2`),
  Main Menu, 3D Earth Geoscape & 2D flat map, PHALANX Base view, Equipment UI,
  cross-process XML `.savx` save/load round-trip, 3D Battlescape tactical
  combat (`16,706`-triangle African village with bilinear lightmaps, soldiers,
  and spotted Ortnok alien), live OpenGL ↔ Vulkan switching on all views, and
  bidirectional TCP Protocol `18` multiplayer interop against official
  `ufoded.exe` and `ufo.exe` are live-verified. Full end-to-end campaign
  playthrough, Equipment soldier portrait clip alignment, and physical
  audio/controller checks remain open in the ledger.

## Soldier of Fortune (`sof`)

- **Canonical key**: `sof` (aliases: `soldieroffortune`, `sof1`, `sof-platinum`, `sof-gold`)
- **Base directory**: `base` (standalone — does not require `baseq2/`; mounts
  `.pak` and `.pkz` archives plus loose `base/` content; detects retail CD /
  Platinum / Gold and official 2000 Demo installations deterministically via
  `base/pak0.pak` markers)
- **Scope**: 2000 Raven Software / Activision *Soldier of Fortune* (retail
  32-map campaign + 20 DM/CTF maps and the official 2000 Demo), including
  `IBSP` v46 maps (`44 B` faces with decoupled lightmaps, `32 B` leaves,
  `SOF_SURF_ALPHA_TEXTURE` → `SURF_ALPHATEST`), `.m32` v4 textures, `.ifl`
  animated image lists, `.adp` 4-bit IMA ADPCM audio, `pics/sky/*.txt` 6-face
  skybox scripts, `.fnt` bitmap fonts, `.rof` ROFF v1 motion scripts, `.sp`
  Strip localization packages, full uncompressed & compressed multi-frame `.ghb`
  GHOUL 3D models (including all 12 animated first-person viewmodels), native
  `pics/interface2` HUD, cross-process JSON saves, `.dm2` demos, and Protocol
  `36` multiplayer.
- **Module boundary**: Architecture-neutral clean-room built-in server runtime
  (`GetSoFGameAPI`, labeled **Built-in** in `fntech2-launcher`), running
  identically on Windows x64 (`win64-dev`), Windows x86 (`win32-dev`), Linux,
  and macOS without requiring retail 32-bit `gamex86.dll` or `player.dll`
  binaries (Raven Software never released a public SDK).
- **Current status**: Playable on both Windows x64 (`win64-dev`) and Windows
  x86 (`win32-dev`). All `52 / 52` retail maps (dedicated sweep), OpenGL and
  native Vulkan visual parity (`irq1a`, `jpn1`, `ger1`, `tsr1`, `kos1`, `sib1`,
  `tut1`), live VK ↔ GL switching, native `pics/interface2` HUD, `.adp` audio
  (OpenAL Soft WASAPI & DirectSound), cross-process JSON save/load, `.dm2`
  demo record/playback, Protocol `36` UDP multiplayer (`dm/nycdm1`), official
  2000 Demo (`tsr1` GL/VK & `tut1` ded), and launcher discovery are
  live-verified. Retail `gamex86.dll` / Protocol `3434`–`3436` interop, runtime
  GHOUL bolt-on attachment transforms, `.rmf` menus, `.os` Behave scripting,
  `.dms` dynamic music, and an official 2000 Demo `tut1` graphical OpenGL
  timeout remain open in the ledger.
