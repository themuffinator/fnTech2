# fnTech2 compatibility ledger

All twenty-two registered profiles (`q1`, `q1re`, `qw`, `hexen2`, `hw`, `q2`, `q2-demo`, `q2-test`, `q2re`, `kmq2`,
`gravitybone`, `tfol`, `aqtion`, `dday`, `paintball2`, `kingpin`, `sin`, `heretic2`, `daikatana`, `anachronox`, `ufoai`, `sof`) are accessible in every build.
Experimental status describes incomplete compatibility evidence, not a startup
restriction.
Native-module architecture requirements (32-bit x86 vs 64-bit x64) and every
open compatibility gate remain in force.

## Unified goal and supported-game scope

fnTech2's unified goal is one modern, everything-to-everyone id Tech 2 engine
distribution and shared executable set (`fntech2`, `fntech2.ded`, and
`fntech2-launcher`) supporting all twenty-two immutable startup profiles across
nineteen titles (with the `1.0` core milestone gating `q2`, `q2-demo`,
`q2-test`, and `q2re` across Windows x64/x86 and Linux x64 while all twenty-two
profiles progress independently through this ledger):

| Game / edition | Startup profile | Current availability & status |
| --- | --- | --- |
| Quake (retail `id1` + mission packs `hipnotic`, `rogue` & mods) | `q1` (`quake`, `quake1`, `id1`) | Playable (Win64 x64 & Win32 x86 via 64-bit-safe QuakeC v6/v7 + CSQC VM). Live-verified on OpenGL & Vulkan (`id1`, `hipnotic`, `rogue`, Arcane Dimensions 1.80 with `csprogs.dat` & `effectinfo.txt`, live `game <mod>` switching, Mods/Maps/Server Browsers, widescreen HUD, speedrun demo tooling, `.dem` playback/recording, cross-process `.sav`, UDP `slist` & Protocol `15`, and bidirectional Protocol `15` + `.sav` interop with `QuakeSpasm-Spiked` 0.93.2); direct interactive desktop interop with 1997 `Winquake.exe` and full campaign playthroughs remain `PARTIAL`. |
| Quake Rerelease (2021 Nightdive / id Software) | `q1re` (`quake1re`, `q1-rerelease`, `quake-rerelease`) | Playable (Win64 x64 & Win32 x86, `3 / 5` gates `PASS`). Immutable `q1re` profile (`auto` → `QuakeEX.kpf` + `id1/`), launcher discovery, `localization/loc_english.txt` (`$qc_*` + `{0}`..`{7}`), `dopa` (`e5m1`), `mg1` (`start`), Nine Inch Nails OGG music, live-toggleable GPU-skinned MD5 + `.lmp` glowmap overrides (`r_q1_md5`) on OpenGL & Vulkan, and cross-platform quiet optional online-services boundary (`ONL-02` closed) verified; full Remaster campaign playthroughs and physical controller sign-off remain open. |
| QuakeWorld (`qw` / Protocol `28` + `qwprogs.dat`) | `qw` (`quakeworld`, `qworld`, `qwcl`, `qwsv`) | Playable (Win64 x64 & Win32 x86 via 64-bit-safe `qwprogs.dat` QuakeC VM, CRC `54730`). Live-verified `qw/` over `id1/` VFS layering, launcher companion card discovery & `"QW"` emblem, Protocol `28` UDP `27500` & loopback (`QW_BlockSequenceCRCByte`, `qw_netchan`, delta `svc_packetentities`/`svc_playerinfo`, `svc_nails`, `QW_PlayerMove` prediction, `pmodel`/`emodel` CRC-16 `33168`/`6967`), OpenGL & native Vulkan parity (`dm4`/`dm6`, QW Rankings scoreboard `ping`/`pl`/`time`/`frags`/`team`/`name`), `.qwd` recording/playback + corrupt `.qwd` rejection, and **bidirectional Protocol `28` peer interop** against both **FTEQW64** and **ezQuake**; real tournament `.mvd` playback, major QW mods (`fortress`/`ktx`/`arena`), retail 1998 `qwsv`/`glqwcl` interop, and physical audio/input checks remain `PARTIAL`. |
| Hexen II (retail `data1` + *Portal of Praevus* `portals` & demo) | `hexen2` (`hx2`, `hexen-2`, `hexenii`, `hexen-ii`) | Fixture-verified (Win64 x64 & Win32 x86 via architecture-neutral HexenC VM). Immutable `hexen2` profile (`data1`, Steam App `9060`), 8-hull BSP29, `RAPO` v50 MDL + T7G1/T4A4/HOLEY alpha, `IDSP` v2 SPR, HexenC VM (CRCs `38488`/`26905`/`14046`, `CALL1H..8H`, `FETCH_GBL_*`, `CSTATE`/`CWSTATE`, 118 builtins), 6-hull physics & `movechain`, Protocol `18`/`19` (UDP `26900`, `"HEXENII"`, `svc_update_inv`/`svc_reference`), `H2_CE_*` effects, hub saves, HUD/RPG sheet/objectives, and gothic native menus verified via `hexen2_compat_tests` and live OpenGL/Vulkan synthetic fixture captures; retail `data1/pak0.pak`/`pak1.pak`/`portals/pak3.pak` and retail peer interop gates await user-supplied retail files. |
| HexenWorld (`hw` / Protocol `24`–`26` + Huffman + Siege) | `hw` (`hexenworld`, `h2w`, `hwcl`, `hwsv`) | Fixture-verified (Win64 x64 & Win32 x86 via 64-bit-safe `hwprogs.dat` HexenC VM, CRCs `25203`/`61593`/`40218`/`48691`/`27922`). Immutable `hw` profile (`hw/` + optional `portals/` over `data1/`), launcher companion card & `"HW"` gothic globe emblem, Raven Software static Huffman compression on UDP `26950`, 8-byte `hw_netchan_t`, 6-hull `HW_PlayerMove`, 121-entry `hw_pr_builtins[]` + Siege globals/fields, 6th class *Dwarf* + authentic AC, Siege top HUD + Rankings scoreboard, OpenGL & native Vulkan parity, live UDP `26950` multiplayer + chat, and `.qwd` (28-byte usercmd) record/playback + corrupt rejection verified via `hw_compat_tests` and live synthetic fixture captures; retail `data1`/`hw/pak4.pak`/`hwprogs.dat` and retail `hwsv`/`hwcl` peer interop await user-supplied retail files. |
| Quake II (retail `3.05`–`3.20`/`3.21` + mission packs & expansions) | `q2` (`quake2`) | Playable (Win32 x86 retail `3.20` `baseq2`, `xatrix`, `rogue`, `ctf`, full retail *Zaero* 20/20 maps + VFS `.cin` + Protocol `31` demos, and full retail 1998 *Juggernaut* 25/25 maps + Yamagi `jug13@7ed4.ent`/`jug19@a903.ent` + Protocol `26` demos on OpenGL & Vulkan; exhaustive **109 / 109** retail map sweep, bidirectional retail 1998 `quake2.exe` classic saves on **both OpenGL and Vulkan** after Win32 preferred base reservation + `-448.76 MiB` `.bss` reduction, hub transitions, `idlog.cin+base1`, demos `26`–`34` + MVD/GTV, 25+ classic community mods including *Rocket Arena 2*, 1998 *JailBreak*, *Eraser Bot*, *WOD Xtreme*, and opt-in `fs_allow_pk3` HD packs, bidirectional proto `34` interop with retail `quake2.exe`, and Linux `libcurl` HTTP downloads); standalone `3.05`–`3.19` DLL probes, full manual campaign playthroughs, and physical audio/input checks remain `PARTIAL`. |
| Quake II Demo (all official shareware/demo versions) | `q2-demo` (`q2demo`) | Playable on `3.20` demo subset (Win32 x86, `auto` marker detection, OpenGL & Vulkan, classic saves, proto `26`–`34` demos, pre-3.20 root-dir `gamex86.dll` fallback); standalone `3.05`–`3.20` shareware installer probes remain `PARTIAL`. |
| Quake II Test (October 1997 pre-release `q2test`) | `q2-test` (`q2test`) | **Supported (Win32 x86)** — all four `q2-test` gates `PASS` against October 1997 `E:\Games\Q2TEST` (root-dir `gamex86.dll`, `demo1`–`demo3`, classic saves + Oct 1997 `save0`, Protocol `25` `demos/demo1.dm2`, OpenGL & Vulkan). |
| Quake II Rerelease (2023 Nightdive / id Software) | `q2re` (`quake2re`) | **Playable (Win64 x64, 7 / 8 gates `PASS`)** — live-verified with stock retail `game_x64.dll` across `Q2Game.kpf`/`mapdb.json`/`.nav`, all 5 campaigns (Base, *The Reckoning*, *Ground Zero*, *Call of the Machine* up to `35.6 MB` `QBSP`, *Quake II 64*) on Vulkan & OpenGL, 20-weapon radial wheel + DOF, cross-process `SSV2` saves, KEX `2022`/`2023` + Q2REPRO `1038` + `.mvd2` demos (`#22`), bidirectional Protocol `1038` `Q2REPRO` interop, and cross-platform optional online-services boundary (`ONL-02` closed); physical controller hardware sign-off (`INP-01`) remains `PARTIAL`. |
| KMQuake2 / Lazarus (Extended Quake II 0.20–0.21 Campaigns & Mods) | `kmq2` (`kmquake2`, `lazarus`, `kmq2-lazarus`) | **Playable (Win64 x64 & Win32 x86, `Q2CL-03` closed)** — isolated `kmq2` profile + launcher companion card discovery, generalized 32/64-bit `kmq2_proxy` (`11 / 11` real KMQuake2/Lazarus DLLs live-verified), `.pk3` + `basegame`..`basegame3` mounting, cross-process bounds-checked zlib `.savz` save/load (Win64 & Win32), `scripts/*.arena` + `levelshots/` previews in Classic & RmlUi menus, and generalized OpenGL & Vulkan world + model `.script` material shaders (`animmap`, `scroll`, `turb`, `envmap`, `glow`, `detail` mod2x, `alphatest`, `twosided`, `noshadow`, translucent glass, planar `mirror`/`func_reflect`) pixel-verified; full multi-campaign playthroughs and physical audio/controller sign-off remain `PARTIAL`. |
| Gravity Bone (2008 Blendo Games / KMQuake2) | `gravitybone` (`gb`) | Playable (Win32 x86 native retail `kmq2gamex86.dll`). Live-verified on OpenGL & Vulkan across `parlo1` and `hof1` (full entity/TE/EF/RF/EV/MZ/decal/textured-particle support, `TE_EXPLOSION1_NP` waterfall, `EF_GRENADE` contrails, `TE_FREONHIT` frost decals, `win_32x64` scrolling rain & spherical `envmap` reflections, `SVF`/`RDF_BLOOM` isolation, `b01.roq+hof1`, `music/elena.ogg`, `menu_main`, HUD, camera viewfinder, save/load across restarts). Full manual end-to-end playthrough & audio balance gates remain `PARTIAL`. |
| Thirty Flights of Loving (2012 Blendo Games / KMQuake2) | `tfol` (`thirtyflightsofloving`) | Windows x86 retail module, both menus, commentary selection and OpenGL/Vulkan reloads [live-tested](2026-12-18-tfol-menus-and-reloads.md). Windows x64 evidence uses the 59-import probe. Full campaign and audio checks remain open. |
| AQtion (Action Quake 2 Standalone / Steam App `1978800`) | `aqtion` (`aq2`, `action`) | Playable (Win64 `gamex86_64.dll` & Win32 `gamex86.dll` via AQ2-TNG ABI). Live-verified standalone `action/` `base_game` on Win64 & Win32 OpenGL, `action/win64/` subfolder lookup, `teamplay 1` menu, `aq2rtx.pkz` MD3 viewmodels, and Win64 Protocol `36` MP; Steam AQtion content pack & Vulkan re-check remain `PARTIAL`. |
| D-Day: Normandy (Standalone WWII Q2PRO FPS) | `dday` (`dday-normandy`, `normandy`) | Playable (Win64 `gamex86_64.dll` / `.real.dll` & Win32 `gamex86.dll` via `InFerYes/dday` ABI). Live-verified standalone `dday/` `base_game` on Win64 OpenGL & native Vulkan and Win32 OpenGL, `dday/ents/*.ent` & `dday/motd.txt` scoped CWD loading, Team & Class menus, and Win64 Protocol `36` MP; full upstream `DDaynormandyFPS` asset pack & public servers remain `PARTIAL`. |
| Digital Paint: Paintball 2 (Standalone Q2 FPS) | `paintball2` (`pb2`, `pball`, `dpball`) | Playable (Win32 x86 official Build 48 `pball\gamex86.dll` + `dp_botlib.dll`). Live-verified standalone `pball/` `base_game` on OpenGL & native Vulkan (`arenaball`, `castle1`, `pb2dm1`, 6-map ded sweep), SKM1+SKP multi-mesh skeletal players & weapons, `hr4/` textures & HD skyboxes, native Paintball 2 HUD, Protocol `34` `.dm2` demos, and live Protocol `34` retail server interop (Direction A); retail graphical client Direction B & custom `.txt` menus/scoreboard UI remain `PARTIAL`. |
| Kingpin: Life of Crime (1999 Xatrix / Interplay) | `kingpin` (`kp`, `kpin`, `kingpin-life-of-crime`) | Playable on 1999 Kingpin Demo (Win32 x86 `main\gamex86.dll`). Live-verified standalone `main/` `base_game` (`auto` detection, 7-map ded sweep `sr1`–`bike`), clean-room `IDPX` v4 MDX multi-subobject actors/viewmodels, embedded-palette PCX & `.tga` textures, OpenGL & native Vulkan pixel-parity (`pawn_sr`, `sr1`, `sewer`, `bar_sr`, `sr2`, `bike`), Kingpin HUD, cross-process `save`/`load`, Protocol `31` `.dm2` record/playback, live UDP `31510` MP (`fntech2.exe` ↔ `fntech2.ded.exe`), and launcher discovery/emblem; full retail `v1.00`–`v1.21` campaign playthroughs and retail `kingpin.exe` bidirectional interop remain `PARTIAL` awaiting a user-supplied full retail install. |
| SiN / SiN Gold (1998 Ritual Entertainment / Steam App `1313`) | `sin` (`sin1`, `singold`, `sin-gold`, `sin_gold`) | Assets & ABI verified (Win64 x64 & Win32 x86). Live-verified standalone `base/` `base_game` (`com_gameProfile auto`, `2015`/`ctf` mod discovery), `SRPK` `pak0.sin` (`3,954` files) & `SPAK` archive parsers, `RBSP` v1 (`silo` `8,018` surfs, `museum` `3,520` surfs, `BSPX` `DECOUPLED_LM`/`FACENORMALS`), `.swl` 256-slot magenta color-key transparency, `SDEF`+`SBM`+`SAM` multi-frame animated characters & viewmodels on OpenGL & native Vulkan, `.mus` OpenAL playback, SiN HUD, save/load round-trip, `.dm2` (`3436`) demo playback + live GL -> VK switch, and 90-slot `GetGameApi` v14 `sin_proxy` + `Sin_Pmove` + `fulltrace` via clean-room probe DLL (`base/gamex86.dll` & root-dir fallback); live retail 1998/Gold 32-bit `gamex86.dll`, retail `SPAK` `pak0.sin`, *Wages of Sin* (`2015/`), and retail Protocol `41` interop remain `OPEN`/`PARTIAL`. |
| Heretic II (1998 Raven Software / Activision) | `heretic2` (`htic2`, `heretic-ii`, `heretic-2`, `hereticii`) | Playable (Win32 x86 retail `base/gamex86.dll` + `Player.dll` + `H2Common.dll` via clean-room `quake2.dll` shim & 77-slot proxy; Win64 honest arch boundary + 64-bit probe verified). Live-verified `base/` + `Htic2-*.pak` precedence, OpenGL & Vulkan parity (`.m8`, `.m32`, 16-node `.fm` Corvus mesh hiding, `.sp2`, `.fnt`, `.bk`, `pics/Skies/`, `H2_NormalizeSurfFlags`), FFmpeg `.smk` video/audio, OGG music, third-person camera, Client Effects, native `CS_STATUSBAR` HUD, `.dm2` record/playback, cross-process retail saves (`123,136 B` `.sv2`) + retail `save0`, and UDP `28910` `fntech2.ded` ↔ `fntech2` MP (`0` failed downloads); bidirectional retail `Heretic2.exe` Protocol `51` interop, retail Protocol `51` `.dm2` playback, full campaign playthrough, and custom Heretic II menus remain `PARTIAL`. |
| John Romero's Daikatana (2000 Ion Storm / Steam App `242980`) | `daikatana` (`dk`, `dk1`, `john-romeros-daikatana`) | Playable (Win64 x64 & Win32 x86 via architecture-neutral clean-room GPL runtime). Live-verified on official April 2000 Daikatana Demo (`data/pak1..3.pak`, 9-map sweep `e1m1a`–`e3dm2`), 72-byte compressed PAK, IBSP v41 (`21` lumps), WAL v3, BMP (8/24/32-bit + magenta chroma-key), DKF, VSC (`CVSC` XOR `0x96`), DKM v1 & v2 (11-10-11), Microsoft IMA ADPCM (`0x0011`) WAV + MP3 soundtrack, OpenGL & native Vulkan parity (`e1m1a`, `e2m2a`, `e3m2a`, `e1dm1`) with live GL ↔ VK ↔ GL switching, native Daikatana HUD & Superfly/Mikiko sidekicks, cross-process JSON saves, `.dm2` demos, and live UDP `27992` MP; full 4-episode retail campaign data & closed-source retail `dlls/physics.dll` / `daikatana.exe` interop remain `OPEN`/`PARTIAL`. |
| Anachronox (2001 Ion Storm / id Tech 2 RPG) | `anachronox` (`anox`, `anoxdata`) | Playable (Win64 x64 & Win32 x86 via architecture-neutral clean-room built-in RPG runtime). Live-verified on full 2-CD retail (`11` `ADAT` v9 archives / `18,645` files / `98` BSP maps) and July 2001 Demo across OpenGL & Vulkan (`whitendon`, `bricksb`, `hephaestus`, `levant`, `rowdys`, `baltown`, `senderss`, `demo_levant`), multi-surface `MD2` v15 (`ver_hi=0/1/2`) & `MDA1` models, `ATD1`/`BMP` textures, alpha-tested world grates & two-sided foliage, native `GRAPHICS.dat` HUD, live GL ↔ VK switching, cross-process JSON saves, and `.dm2` demos; full binary `.ape` bytecode VM quest scripts, `.s` cutscenes, and full 98-map campaign playthrough remain `PARTIAL`. |
| UFO: Alien Invasion 2.5 (Standalone Tactical Strategy) | `ufoai` (`ufo`, `ufo-ai`, `ufoalieninvasion`) | Playable (Win32 x86 official 32-bit `base/game.dll` API v10). Live-verified standalone `base/` (`11` `0*.pk3` / `8,092` files), BSP v78 multi-tile RMA, Main Menu, 3D Earth Geoscape & 2D flat map, PHALANX Base, Equipment, cross-process gzipped XML `.savx` saves, 3D Battlescape (`+africa` with bilinear lightmaps, soldiers, and Ortnok), live OpenGL ↔ Vulkan switching, FreeType 2 fonts + GNU `.mo` i18n, launcher discovery/emblem, Win64 honest PE mismatch diagnostic, and bidirectional TCP Protocol `18` interop against official `ufoded.exe` & `ufo.exe`; full campaign playthrough, Equipment soldier portrait clip offset, and physical audio/controller checks remain `PARTIAL`. |
| Soldier of Fortune (2000 Raven Software / Activision) | `sof` (`soldieroffortune`, `sof1`, `sof-platinum`, `sof-gold`) | Playable (Win64 x64 & Win32 x86 via clean-room built-in `GetSoFGameAPI`). Live-verified standalone `base/` `base_game` on OpenGL & native Vulkan across all 52 retail maps (dedicated sweep), `IBSP` v46 decoupled lightmaps & `SOF_SURF_ALPHA_TEXTURE`, `.m32`/`.ifl`/`.adp`/`pics/sky/*.txt`/`.sp`/`.fnt`/`.rof`, full uncompressed & compressed multi-frame `.ghb` GHOUL models (`477 / 477`, including all 12 animated first-person `ghoul/weapon/inview/*` viewmodels with per-frame part visibility), native `pics/interface2` HUD, cross-process JSON saves, `.dm2` demos, Protocol `36` UDP MP, and launcher discovery; retail `gamex86.dll`/Protocol `3434`–`3436` interop, `.rmf`/`.os`/`.dms`, and Demo `tut1` GL timeout remain `PARTIAL`. |

**Full unified compatibility across both the `1.0` core milestone (`q2`,
`q2-demo`, `q2-test`, `q2re`) and the complete twenty-two-profile catalog is not
yet complete** (`q2-test` has closed all four of its Windows x86 gates and
`q2re` has passed `7 / 8` Windows x64 gates, while every other profile still
carries open or partial gates). Inheriting code from `q2repro` or compiling
cleanly does not close any runtime or interoperability gate.

## Evidence levels and gate sign-off

Each compatibility gate requires explicit recorded evidence at its target level:

- **Source** — static inspection of source code, headers, or retail binary
  contracts pinned to a commit or installation hash.
- **Unit** — automated C or Python unit tests (`meson test` / `pytest`)
  covering happy paths and malformed/boundary inputs.
- **Build** — clean build on the target platform and CPU architecture matching
  the profile's native module ABI.
- **Fixture** — deterministic probe against synthetic or read-only local retail
  assets/archives/demos without live peer interaction.
- **Live** — windowed client or headless server execution against a legitimate
  retail installation with isolated `homedir`, verified via console logs and
  engine `screenshot` captures.
- **Interop** — bidirectional client/server, demo, and savegame exchange with
  the game's own retail executable or official server/client where applicable.

A gate moves from `OPEN` to `PARTIAL` when bounded evidence exists, and to
`PASS` only when evidence meets its required level across the gate's full
scope (including damaged-input checks) with committed identities and no
unresolved regressions.

## Status

- **2026-12-22** — [Settings, theme changes and Windows OpenGL startup](2026-12-22-settings-theme-and-wgl.md).
  Both Windows builds met the menu timing budgets in the paired runs and
  final check. Some theme and contrast changes still took several frames.
  The updated OpenGL code completed 12 starts and 36 forced restarts. The
  original x86 invalid-handle exit did not recur on either build. No gate changed.

- **2026-12-22** — [Menu performance and ambient sound recovery](2026-12-22-menu-performance-and-ambient-audio.md).
  Both Windows builds passed all 47 tests. The x86 `q2` and x64 `q2re`
  clients recovered evicted loops with both OpenAL modes and the software
  mixer. The x64 rerelease client also passed an alternate-spawn regression
  check on OpenGL and Vulkan. Title opening and settings clicks took fewer
  CPU cycles. Some menu timings still exceeded budget. No gate changed.

- **2026-12-22** — [Robustness and performance checks](2026-12-22-robustness-and-performance.md).
  Both Windows builds passed all 47 tests. The x86 `q2` and x64 `q2re`
  clients exercised 3D sky lookup and fallback on OpenGL and Vulkan. Dedicated
  servers loaded `q2`, `q2-test` and `q2re`. The OpenAL check used a silent
  output device. The HUD met its timing targets, but the title and settings
  menus exceeded some budgets. No compatibility gate changed.

- **2026-12-21 (Compatibility gap resolutions, renderer hardening, and optimizations — Round 8)**.
  Fixed negative `SEEK_END` handling, shared pack `fclose` safety, POSIX
  `FS_LoadFileMallocParallelEx` link/directory handling, and KMQuake2 `basegame*`
  `fs_gamedir` clobbering; eliminated `Jobs_Shutdown()` dependent-list deadlock,
  dropped oversize relay packets, replaced fatal BSP lump assertions with
  overflow-safe errors, guarded `Cmd_ArgsRange()` and `IF_CharEvent()` overstrike
  NUL preservation, and added `PolySpatialGrid::Build()` span scaling and 64-bit
  overflow bounds; fixed server `MAX_SOUND_PACKET`/`write_reliables_old`/
  `SV_UpdateUserinfo`/`PF_LocalSound`, savegame configstring clearing & hash-index
  invalidation, `.savz` embedded-NUL & 64-entry cap preservation, zero-stack
  `SV_PointContents` & `bridge_in_vis`, and `game3`/`q2test`/`kmq2`/`kingpin`/
  `sin` proxy edict-owner/bounds/temp-save/areaportal/`wrap_fulltrace` bugs;
  fixed deterministic `servers.c` UAF, added `menuFrameWork_t::char_event` with
  direct-connect sanitization and cached in-memory demo filtering, added Kingpin
  demo resume & `CL_GetDemoInfo`, fixed Hexen II `makestatic`/`ambientsound`/
  `StartSound`/static-entity/clientdata framing, raised QW/HW signon pools to 64
  with non-fatal saturation, finalized HW downloads, fixed SoF ADP resample
  sizing, WAV/OGG header checks, SoF per-frame event clear, Anachronox spawn
  angles & MDA/MD2 stack usage, SKM duplicate-shader `.skin` overrides, RLIT
  dlight eviction, and 13 KiB shadowlight parsing stack; fixed Wayland clipboard
  MIME check, Vulkan volumetrics LRU switching & raw-pic GPU wait, OpenGL PBR
  toggle metadata preservation, KTX2 BC5 `B=0` parity, subdivision worker OOM
  propagation, render-graph WAW/alias/re-compile barriers, LightPoint frame
  cache invalidation, GL envmap/POT-picmip/Mesh3D caches, light-cookie negative
  caching, glTF pose stack reduction & no-skins guard, Win32 DBCS lead-byte
  handling, and launcher asset-folder ZIP extraction / reserved-name rejection /
  dual-stack server queries. Verified with zero-warning Win64 & Win32
  `RelWithDebInfo` builds, `45 / 45` non-RmlUi Meson unit tests on both
  architectures (including 8 new Round 8 regression suites), `188 / 190` pytest
  tests, and `15 / 15` live windowed Vulkan/Hardware OpenGL client & Win32
  dedicated-server probes (`11` visually verified `1280x720` PNG captures).
  See [2026-12-21-compatibility-and-optimization-round8.md](2026-12-21-compatibility-and-optimization-round8.md).

- **2026-12-21 (Compatibility gap resolutions, renderer hardening, and optimizations — Round 7)**.
  Capped `Netchan_TransmitNextFragment` payload length against 11-byte fragment
  headers, preserved upper 32 bits of 64-bit `entity_state_t.effects` on
  `U_EFFECTS*` deltas, hardened `Cvar_FullSet` `CVAR_INFOMASK`/`CVAR_ROM` rules
  and `modified_count` initialization, zero-initialized `game3_pmove` on
  spectator/freeze paths, and restored `CM_ClipBoxToBrush` secondary
  `plane2`/`surface2`; fixed server reconnect eviction before `ClientChooseSlot`,
  `AC_CheckTimeouts` state ordering, `MSG_PS_IGNORE_GUNFRAMES` `gunrate`
  preservation, MVD dummy-connect cleanup, per-channel `sventities` isolation
  with `solid32` packing, `mvd_unicast` framing and multi-slot `CS_STATUSBAR`
  preservation, geometric `mvd->snapshots` and `Prompt_AddMatch` growth, and
  replaced recursive `fs_index.c` stack scanning with an iterative heap worklist;
  fixed Blendo `Q_rand()` underflows, entity alpha/rgba/mesh-mask reset, and
  TFOL left-arm offset, SoF and Daikatana `delta_angles` / respawn / beam /
  splash-origin / DKM validation, OGG fade/async `LOOPEND` sample-accurate
  trimming, MIDI `INT_MAX` gap UB and hoisted block pan/pitch math, `cin.c`
  packet-queue backpressure and full `formats[]` extension dispatch, DKM O(1)
  vertex hash deduplication and 128 MiB baked-buffer cap, SiN `.sam` pre-validation
  and multi-attribute `!mood` scripts, profile-aware gamepad lightbar health,
  Heretic II nested HUD `if`/`endif` skipping and `.bk` cleanup, and full
  14-preset coverage of `gl_bilerp_pics`/`gl_bilerp_chars`/`gl_partstyle`/`s_dialogueDucking`;
  restored Vulkan `dual_cube_split` shadow viewport/scissor state, aligned
  `r_portal_make_tangent_frame` handedness with `AngleVectors`, added
  `R_UI_BLEND_REPLACE` compositing across OpenGL and Vulkan, mirrored
  `IF_TRANSPARENT` and `r_lerpmodels` in OpenGL instanced meshes while moving
  MD5 outline/shadow joint scratch buffers off the stack, cleaned up
  `temp_hunk[0..1]` on OpenGL prefetch/GLTF failures, fixed `R_Decals_AddImpact`
  post-resize slot indexing, replaced `r_mip_hash` tombstones with backward-shift
  deletion, hardened Q1 BSP vis-hunk sizing and world-model `firstface`/`numfaces`,
  Hexen II `Q1_SList_BuildServerInfoRequest`, QW connectionless sender checks and
  `QW_PM_NudgePosition` quantization, launcher Edit-dialog mod preset loading,
  and X11 `EnterNotify`/`LeaveNotify` cursor state. Verified with zero-warning
  Win64 & Win32 `RelWithDebInfo` builds, `46 / 46` Meson C/C++ tests on both
  architectures, `190 / 190` `pytest` tests, `10` windowed `1280×720` Vulkan &
  Hardware OpenGL (`RTX 4060`) client probes, and `5` Win32 dedicated-server
  probes; no open gate status changed. See
  [2026-12-21-compatibility-and-optimization-round7.md](2026-12-21-compatibility-and-optimization-round7.md)
  ([JSON](2026-12-21-compatibility-and-optimization-round7.json)).
- **2026-12-21 (Compatibility gap resolutions, renderer hardening, and optimizations — Round 6)**.
  Fixed Kingpin usercmd `ANGLE2SHORT` encoding and idle-prediction angle clobber;
  hardened UFO:AI TCP/UDP networking (`WSAEWOULDBLOCK`, stream length bounds,
  IPv6 broadcast, datagram address copy), moved 384 KiB of VFS stack buffers to
  `std::vector`, added exception-safe BSP/MD2/MDX bounds checks and server
  shutdown locking; added temp-save abort/error cleanup and edict-count clamps
  across `kmq2_proxy`, `sin_proxy`, `kingpin_proxy`, and `save.c` (`Com_AbortFunc`),
  made `.savz` replacement atomic in `save_kmq2.c`, fixed double-scaled `sin_proxy`
  `fulltrace` bounds, hardened Heretic II `h2_shim_host` `FILE*` tracking,
  Anachronox BMP/BED/party-table ordering and companion animation rescanning,
  SKM parallel-bake OOM cancellation, and SoF GHB cleanup; wired
  `CL_GetLiveInputState()` into CGaz Strafe HUD/Freecam/Showkeys, preserved
  in-interval bot `losFresh` and clamped `FormatStatus`, fixed RmlUi DIP
  hit-testing, classic menu spin-control/timer/status safety, demo pruning and
  beam animation flags, Linux launcher async-signal-safe `fork()` fd closing and
  server-ping cancellation, Wayland clipboard/pointer hotplug, and Windows Xbox
  Game Pass discovery + minidump thread safety; hardened `vk_ui.c` MRT/single-sample
  pipelines, OpenGL `GL_ForgetTexture` teardown tracking, parallel WAL
  `IMG_Unpack8` transparency and sky split bounds, sidecar spotlight dlight
  fields, `relight.c` face luxel span bounds, and `bsp.c` lightgrid/BSPX guards;
  fixed CSQC `CS_PF_sprintf` conversion-flag sanitization and `INT32_MIN / -1`,
  Hexen II/HW `abslight` scaling and builtin sync (`94`/`95`/`107`–`115`), RMQ
  999 wire purity, `H2_PF_whiteflash` `SVC_STUFFTEXT`, QW/HW `Q1_MAX_ENT_LEAFS`
  PVS fallbacks, `HW_SV_ClientReliableCheckBlock`, `HW_CL_RecordDemo` path
  guards, and `Q1_SV_LoadGame` abort cleanup + physics state reset. Verified with
  zero-warning Win64 & Win32 `RelWithDebInfo` builds, `46 / 46` Meson C/C++
  tests on both architectures, `189 / 189` `pytest` tests, `10` windowed
  `1280×720` Vulkan & Hardware OpenGL (`RTX 4060`) client probes, and `5` Win32
  dedicated-server probes; no open gate status changed. See
  [2026-12-21-compatibility-and-optimization-round6.md](2026-12-21-compatibility-and-optimization-round6.md)
  ([JSON](2026-12-21-compatibility-and-optimization-round6.json)).
- **2026-12-20 (Compatibility gap resolutions, renderer hardening, and optimizations — Round 5)**.
  Fixed `CL_ParsePlayerSkin` uninitialized stack parsing, bounds-checked wheel
  configstring/icon loaders, added `ref_epoch` rebuild tracking to the classic
  weapon bar, hardened POI/damage-indicator/SiN crosshair drawing and PB2 color
  negative caching, deferred blood-impact gore callbacks in `CL_EnhancedFX_Tick`,
  clamped console cursor/height bounds, and fixed GTV gamestate/playerstate
  packing and overflow guards; eliminated an infinite hash-table probe loop in
  `FS_ListFiles` (`FS_SEARCH_DIRSONLY`), reduced ZIP stack buffers by 312+ KiB,
  preserved sidecar `.azb` audio-zone loading, guarded active `sfx_t` eviction
  and entity sound origins, invalidated cached liquid-splash handles on sound
  restarts, preserved empty quoted `.arena` values, and freed `mapdb` JSON
  parser state on error; fixed inverted MVD multicast reliable/unreliable
  routing and sound flags, removed stale `MSG_ReadString` on throttled userinfo,
  fixed symmetric `[-89, +89]` pitch clamping and signed `int16_t` wrapping
  across KMQ2/Kingpin/SiN/Heretic II `pmove`, clamped Heretic II sound params
  with world-edict fallback, cleared stale Q2Test unused entity fields, safely
  translated `game3_proxy` owner edicts, and cleared all matching entries in
  `Nav_UnRegisterEdict`; aligned Hexen II/HexenWorld `SVC_PARTICLE3`/`PARTICLE4`
  and `H2_CE_*_SMOKE` wire layouts to retail, enabled `allowoverflow` in
  `HW_SV_SendClientMessages`, fixed `Q1_OP_MULSTORE_VF`/`Q1_OP_MULSTOREP_VF`
  operand widths, copied `cmd.angles` before `AngleVectors` in `HW_PlayerMove`,
  and applied Hexen II viewmodel drawflags/tint cleanly; hardened Vulkan shadow
  dynamic viewport/scissor, MD5 descriptor invalidation, ripple-resize fallback,
  enhanced-FX reflection descriptor dirtying, PBR failure latches, and Mesh3D
  `independentBlend` fallback, rewrote OpenGL mipmaps to be NPOT-safe, restored
  GL VAO/UBO/sampler state cleanly, switched MD5 indices to `calloc`, wired
  Khronos BC7 decoding and bounds validation into `ktx2.c`, rejected `NaN`/`Inf`
  in `material.c`, moved ~208 KiB of renderer scratch off stack (`md5_loader`,
  `map_lights`, `gltf_loader`), and upgraded glTF pose evaluation to O(N)
  topological traversal. Verified cleanly on Windows x64 & x86 (`45/45` Meson
  tests each, `188/188` `pytest`, `7/7` Vulkan client probes + `5/5` Win32
  dedicated-server probes) in
  [2026-12-20-compatibility-and-optimization-round5.md](2026-12-20-compatibility-and-optimization-round5.md)
  ([JSON](2026-12-20-compatibility-and-optimization-round5.json)). No gate status
  changed.

- **2026-12-20 (Compatibility gap resolutions, renderer fixes, and performance optimizations — Round 4)**.
  Hardened client protocol/frame/gunindex/viewheight parsing and demo-seek
  `Q2P_SVC_SETTING` handling, fixed `NETCHAN_NEW` fragmented reliable delivery
  and per-socket relay routing (`relay_queues[2]`), fixed HTTP failure cleanup,
  made `SV_AreaEdicts` reentrant via stack-local query state, preserved full
  24-slot `CS_STATUSBAR` across classic `.sv2` save/load headers, reduced
  `save.c` `copy_file` stack buffer to 8 KiB, fixed `status d` shadowing and
  `gamemap` newline, and aligned bot `trigger_push` launch velocity; hardened
  BSPX `FACENORMALS` 32-bit overflow checks, UFO:AI BSP/lump/RLE/entity bounds
  and `Com_Error` leak cleanup, SoF `.ghb` 128 MiB vertex-frame cap, 24-bit WAV
  read & FFmpeg `sz_seek`, `OGG_IsPlaying`/`OGG_Pause_f`, cinematic `align=1`
  RGBA stride, and Win32 cursor/display-cache/ANSI `WM_CHAR` handling; added
  thread-safe `FS_LoadFileMallocParallel` async VFS prefetch for RmlUi, fixed
  `r_colorPipeline` spurious `snd_restart`, added profile-aware
  `CL_GetLayoutFlags()` (fixing SiN/Heretic II/Anachronox HUD/ESC collisions),
  and fixed classic menu list leaks, start-server preview epoch invalidation,
  and monotonic display-confirm countdown; implemented HexenWorld native
  `HW_PF_lightstylestatic` (#5) and `HW_PF_particle` (#48), fixed Q1 unvised
  and `visofs == -1` BSP vis fallbacks, prevented Q1 fullbright extraction from
  corrupting Hexen II T4A4/T7G1 skins, and cached MD5/LMP player skin probes;
  added Vulkan Tier 1 volumetric `TRANSFER_DST`, pre-`vkDeviceWaitIdle` UI batch
  flush & `vk_img_miss_cache` reset, non-`DEVICE_LOCAL`/non-exhausted-heap OOM
  fallback, `vk_pbr.ext_mats_gen` reset, menu-blur descriptor preservation,
  OpenGL GPU lightmap build-attempt latch, `GL_BindSampler(TMU_LIGHTMAP, ...)`,
  OpenGL volumetric UBO/FBO restoration, -56 KiB liquid stack reductions, and
  perspective-correct security camera portal `fov_y`. Clean Win64 & Win32
  `RelWithDebInfo` builds (`45 / 45` Meson tests each), `188 / 188` Python
  tests, and 12 Vulkan client & Win32 dedicated-server probes verified (host
  OpenGL still `GDI Generic`). See
  [2026-12-20-compatibility-and-optimization-round4.md](2026-12-20-compatibility-and-optimization-round4.md)
  and its
  [machine-readable record](2026-12-20-compatibility-and-optimization-round4.json).
- **2026-12-19 (Compatibility gap resolutions, renderer fixes, and performance optimizations — Round 3)**.
  Fixed classic vs KEX `G3PM_*` pmove state mismatches in `kmq2_proxy` and
  `heretic2_proxy` (plus Heretic II `pm_flags`/`pm_time` conversion,
  `h2_pf_BoxEdicts` >256 support, and `h2_shim_host` temp-file cleanup),
  fixed SiN ladder/waterjump ordering and `wrap_fulltrace` `SOLID_BSP` door
  clipping, hardened `sin_proxy`/`kmq2_proxy`/`q2test_proxy`/`kingpin_proxy`,
  completed SoF/Daikatana/Anachronox save/teleport/viewmodel fidelity and
  UFO:AI multi-mesh + procedural GL↔VK image backups; fixed Q1 lossless `%.9g`
  float saves, Hexen II `cos`/`sin` degree conversion & hub `spawn_parms`,
  QW/HW delta-ring validation, HW reliable stat/inventory delivery,
  `QW_PM_PlayerMove` `startsolid` ties, CSQC safety, and -135 KB Q1 stack
  usage; fixed `Jobs_Shutdown` inline race, atomic parallel ZIP coherency,
  server antilag teleport/corpse preservation, `S_RegisterPCM` CompMP audio +
  command sanitization + zoom sensitivity, RmlUi ping, Unix `Hunk_End(0)`, and
  launcher IPv6/`poll()`; fixed OpenGL `MOD_EnsureMD2Loaded` Unix `munmap`
  safety, optional dynamic-light sampler bindings, soft `r_reload` PBR
  teardown, and Vulkan raymarch ordering, fresh volumetric target init, and RT
  layout tracking; and optimized GL alias uniforms, smoke lighting, skyline
  atlas packing, Vulkan RT descriptor sets/MRU caches/BVH scratch, `vk_shadow`
  & `vk_entity` stack/scratch buffers, in-place mip streaming, nav A* binary
  min-heap + generational stamps, O(1) sidecar duplicate hashing, audio
  position caching, RmlUi notify/HUD allocations, and launcher command wrapping.
  Verified with clean Win64 (`45 / 45`) and Win32 (`45 / 45`) `RelWithDebInfo`
  builds, `188` passing `pytest` checks, and live Vulkan + Win32 dedicated
  probes across `q2re` (volumetrics + compute SAH BVH `rt_hybrid`), `q1`, `qw`,
  `q2`, `tfol`, `paintball2`, `heretic2`, and `q2-test`
  ([report](2026-12-19-compatibility-and-optimization-round3.md),
  [JSON](2026-12-19-compatibility-and-optimization-round3.json)); hardware OpenGL
  GLSL live re-probes await an unlocked desktop session. No open profile gate
  changed status.
- **2026-12-19 (Compatibility gap resolutions, renderer fixes, and performance optimizations — Round 2)**.
  Fixed the Round 1 OpenGL volumetrics UBO binding regression (restoring clean
  zero-error froxel `r_volumetrics 2` and raymarch `r_volumetrics 1` rendering),
  corrected `SV_PackSolid32` classic vs extended solid encoding (`r1q2` vs
  `q2pro_v2`), enabled `PRINT_CENTER`/`PRINT_TYPEWRITER` on extended
  `PF_Loc_Print` broadcasts, hardened `SVC_DirectConnect`/`SV_CheckTimeouts`,
  upgraded MVD/GTV (4 KB unicast string buffer, per-player fog tracking across
  `MVD_FollowStart`/`Stop`, protocol-accurate solid unpacking, per-client
  `q2proto_server_write` reliable sounds), fixed demo recording rollback/zlib
  lifecycle, isolated save loading with `FS_LoadFileEx(..., SAVE_LOOKUP_FLAGS)`,
  hardened `game3_proxy`/`kmq2_proxy`/`q2test_proxy`/`sin_proxy` (temp paths,
  `wrap_error` cleanup, `wrap_CanSave` null checks, `sin_proxy` `wrap_fulltrace`
  world clamp/owner/deadmonster checks), fixed `CL_TranslatePlayerNameTokens`
  overflow and `HW_CL_RecordDemo` protocol-gated chunk capping, preserved
  Soldier of Fortune player state across save/load, wired Q1-family FOV into
  `m_autosens`, made classic gamepad haptics profile-aware (`sin`, `kingpin`,
  `paintball2`), fixed OGG EOF tail draining and async reopen races, improved
  FFmpeg cinematic PTS fallback, and eliminated Q1-family `NOW PLAYING:` /
  top-right telemetry HUD overlaps and missing HUD pic spam (`damage_indicator`,
  `paintball2`/`sin`/`kingpin`, cached Blendo HUD pics). Optimized OpenGL state
  tracking (`current_program`, light cookies, shadow-page SSBO, `GL_IsLinearPipeline`
  cache, triple-buffered GPU lightmap SSBOs, Win32 `check_oom` threshold,
  decal `drawframe` culling/sorting, per-frame relight lightstyle cache), Vulkan
  nested PBR upload batching, large stack frames (`MOD_LoadMD2` -144 KB,
  `draw_alias_skeleton`, `SV_BuildClientFrame`, `CM_FatPVS`), single-pass
  `RLIT_SampleReflectionProbes`, `Q1_SV_AreaSolidEdicts` spatial queries for
  `qw`/`hw`, OpenAL spatialize caching and voice-steal early-out, RmlUi server
  browser burst coalescing, and bot snapshot work. Verified clean Win64
  (`44 / 44`), Win32 `fntech2.ded.exe` + tests (`44 / 44`), `pytest`
  (`188 / 188`), 8 live windowed Win64 OpenGL/Vulkan probes (`q2re`, `qw`, `q1`,
  `q2` with SP save/load), and 4 live Win32 retail-DLL `fntech2.ded.exe` probes
  (`q2`, `paintball2`, `tfol`, `q2-test`). No gate status changes
  ([record](2026-12-19-compatibility-and-optimization-round2.md),
  [JSON](2026-12-19-compatibility-and-optimization-round2.json)).
- **2026-12-19 (Compatibility gap resolutions, renderer fixes, and performance optimizations)**.
  Resolved compatibility gaps across `q2re` (re-entrant UTF-8-safe scoped
  `basedir` CWD across server/cgame callbacks, `usercmd_t.lightlevel` server
  wiring across all five proxies, KFont/cgame drawing and chat-input
  suppression, `CM_ClipBoxToBrush` `surface2`, KEX interpolation guards),
  `tfol`/`gravitybone` (eliminated missing generic Q2 HUD pic warnings), `qw`
  and `hw` (77/72 Hz `cl_maxfps` + decoupled `cl_physfps`, high-Hz entity and
  player interpolation, FTE/MVD `svc_serverdata` extension parsing, binary QW
  master queries, `spec_track` fix, demo playback controls, triggers/locs,
  profile default ports), `ufoai` (`R_Transform` scaling, alias frame translate
  offset, `ui_node_model` lifetime), `paintball2` (`CS_SKY` `fog`/`fogd` and
  `char_colors.tga` inline color rendering), and `sof` (OpenGL cubemap face
  normalization, `.ghb` fallback scan cache, symmetric GL/VK `.ifl` world
  resolution). Fixed OpenGL instanced alias O(K²) duplicate drawing and
  same-frame SSBO collisions (pixel-identical `0.0000` MAE parity on `q2re`
  `q2dm1`), removed synchronous GL state readbacks, eliminated Vulkan O(N²)
  bmodel scans, 10 hot-path `FS_RefreshDirtyDirIndices()` calls, and per-frame
  PBR table copies, and optimized QuakeC/CSQC VMs, RmlUi notify/HUD/career
  updates, VFS `FS_SEARCH_DIRSONLY` dedup, retro colormap hashing, and launcher
  archive scanning. Verified clean Win64 (`44 / 44`), Win32 (`44 / 44`),
  `pytest` (`187 / 187`), and 10 live windowed OpenGL/Vulkan probes (`q2re`,
  `paintball2`, `tfol`, `qw`, `q2`). No gate status changes
  ([record](2026-12-19-compatibility-and-optimization-round.md),
  [JSON](2026-12-19-compatibility-and-optimization-round.json)).
- **2026-12-16 (Subsurface flow)**. High and Ultra completed 228 paired
  OpenGL and Vulkan motion samples on Windows x64 `q2re` across `cool1`,
  `waste2` and `fact1`. Eight paused Classic round trips were pixel-identical.
  Windows x86 `q2` completed three paired still views on `cool1`. No gate changes
  ([record](2026-12-16-liquid-volume.md),
  [JSON](2026-12-16-liquid-volume.json)).
- **2026-12-16 (Shallow water)**. Windows x64 `q2re` ran motion sequences
  on `cool1`, `waste2` and `fact1` with OpenGL and Vulkan. Windows x86
  `q2` ran a static `cool1` comparison. All eight paused Classic round trips
  were pixel-identical. No gate changes
  ([record](2026-12-16-shallow-water.md),
  [JSON](2026-12-16-shallow-water.json)).
- **2026-12-16 (Enhanced liquids)**. Windows x64 `q2re` and x86 `q2`
  completed 57 paired OpenGL and Vulkan views. Switching back to Classic
  restored all pixels in eight paused comparisons. The record includes
  remaining color differences and map-return checks. No gate changes
  ([record](2026-12-16-liquid-scene.md),
  [JSON](2026-12-16-liquid-scene.json)).
- **2026-12-16 (Local map transitions and `cool1` sky)**. Windows x86
  `q2` and x64 `q2re` completed four-map scripts on OpenGL and Vulkan.
  In the sampled `q2re` sky region, mean channel differences fell below one
  level out of 255 across linear and legacy color modes with fog on and off.
  This adds bounded live evidence with no gate status changes
  ([record](2026-12-16-map-transitions-and-sky.md),
  [JSON](2026-12-16-map-transitions-and-sky.json)).
- **2026-12-15 (Cross-platform qualification, Linux x64/ARM64 & native POSIX companion modules — `PLAT-01`, `PLAT-02`)**:
  Verified clean `-Dwerror=true` builds and full automated test suites across
  **five configurations**: Windows x64 MSVC (`40 / 40`), Windows x86 MSVC
  (`40 / 40`), Linux x64 GCC 13 (`39 / 39`, all features enabled), Linux x64
  Clang 18 (`36 / 36`), and Linux ARM64 `aarch64-linux-gnu-gcc 13` cross-build
  (`.ci/aarch64-linux-gnu.txt`, `285 / 285` targets, `35 / 35` unit tests +
  live `q2re` `fntech2.ded` under `qemu-aarch64`), plus `163 / 163` `pytest`
  and Linux `/usr/bin/spirv-val` across all `99` embedded SPIR-V modules (`10`
  headers). Fixed four real Linux/cross-platform defects uncovered during live
  qualification: native X11 & Wayland `is_headless()` mutual infinite recursion
  with `Com_HeadlessMode()`, Mesa GL/Vulkan CPU-driver startup stalls
  (`lavapipe` RSS `>11.4 GB` → `1.26 GB`), `fntech2-launcher` per-frame disk
  scan stutter & missing automatic POSIX Companion GPL fallback, and
  `hw_pmove.c` `VectorCopy(..., planes[numplanes++])` macro UB (`127 / 127`
  `MALLOC_PERTURB_` clean). Shipped opt-in `scripts/build_companion_games.py`,
  aligned engine+launcher XDG/Flatpak/macOS/multiarch/strict-classic-only
  Yamagi discovery, Steam Deck microSD discovery & DMI checks, hardened
  `.github/workflows/build.yml`, and published `docs/PLATFORMS.md`. Live-verified
  native Linux 64-bit `gamex86_64.so` (`q2`) and `game_x86_64.so` (`q2re`)
  without Windows DLLs across `fntech2.ded`, graphical `1280×720` OpenGL &
  Vulkan (`x11`, `wayland`, `sdl`), `fntech2-launcher` (`x64 GPL` ready), and
  SteamOS Gaming Mode fail-closed guards; `PLAT-01` and `PLAT-02` stay
  `Partial` honestly awaiting hosted GitHub Actions CI green runs and physical
  bare-metal Linux GPU, Steam Deck, macOS Apple Silicon, and Linux ARM64
  hardware verification
  ([record](2026-12-15-plat01-plat02-cross-platform-qualification.md),
  [JSON](2026-12-15-plat01-plat02-cross-platform-qualification.json)).
- **2026-12-14 (Audio gates closure — `AUD-01`, `AUD-02`, `AUD-03`, `AUD-04`)**:
  Closed all four audio roadmap gates across Windows x64 (`36 / 36` Meson
  tests), Windows x86 (`36 / 36`, `-Dwerror=true`), and WSL2 Linux x64 (GCC 13,
  system OpenAL Soft `1.23.1`, `audio_hotplug_tests`, `audio_dsp_loopback_tests`,
  `presets_tests`, `rmlui_core_tests`, `core_features_tests`, plus
  `openal_source_tests.py` `7 / 7`). Added clean-room spatial acoustic realism
  (`acoustics.{h,c}`: surface-escape ray-traced wall/door/liquid occlusion
  `s_alOcclusion`/`s_alOcclusionStrength` across Q2 & Q1 hulls, per-source air
  absorption `s_alAirAbsorption`, frame-1 Doppler `s_alDopplerFactor`/`s_alDopplerSpeed`,
  strict `SND_BUS_UI_DRY` isolation across OpenAL Soft & Software DMA), explicit
  speaker output modes (`s_alOutputMode`), named HRTF selection (`s_alHrtfId`/
  `s_alListHrtfs`), standalone offline BSP Acoustic Zone Compiler
  (`tools/audiozones/fntech2_audiozonesc.c`, `fntech2-audiozonesc`) & `FQAZ`
  v1/v2/v3 `.azb` runtime sidecars (`audio_zones.{h,c}`, `s_alAudioZones`,
  `s_alZoneInfo`, ray-probe fallback), bounded LRU audio budgets
  (`budget.{h,c}`, `s_memoryBudgetMB`, `listSounds`, `snd_trim`,
  `SDL_EVENT_LOW_MEMORY` trimming preserving active voices), worker-thread async
  Ogg/Vorbis stream decoding (`stream_async.{h,c}`, `s_asyncStreamDecode`), and
  universal playback-driven dialogue subtitles (`subtitles.{h,c}`,
  `cl_subtitles`, `captions/<profile>.json`, Heretic II `levelmsg.txt` 46-entry
  hook, Classic & Modern HUDs) with independent `s_dialogueVolume`. Also fixed
  stale `QAL_GetSampleRate()` on hotplug reopen, added OpenAL Soft `1.23.x`
  device-list hotplug polling fallback, and added Linux SDL3 PipeWire-absent
  audio driver retry. Verified quantitatively via `ALC_SOFT_loopback` PCM DSP
  waveforms on Windows (`1.24.3`) & Linux (`1.23.1`) plus live Windows WASAPI
  (`q2re` GL/VK, `q2` x86, `q1`, `heretic2`) and live Linux PulseAudio hotplug
  unplug/fallback/replug/restore + SDL3 DMA probes (`q2`, `q2re`, `q1`)
  ([record](2026-12-14-audio-gates-closure.md),
  [JSON](2026-12-14-audio-gates-closure.json)).
- **2026-12-14 (HexenWorld `hw` clean-room profile, Huffman Protocol `24`/`25`/`26`, Siege & 6-hull runtime)**:
  Added **HexenWorld** (`hw`, aliases `hexenworld`/`h2w`/`hwcl`/`hwsv`) as
  fnTech2's 22nd registered immutable startup profile (`22` profiles across `19`
  titles / `20` title entries) with LIFO `hw/` (and optional `portals/`) over
  `data1/` VFS mounting, launcher companion card discovery & procedural `"HW"`
  gothic globe emblem, Raven Software's static Huffman compression codec on
  every UDP `26950` and loopback packet, 8-byte `hw_netchan_t` (no qport),
  direct OOB `connect <portals> "<userinfo>"` handshake, 3-byte `U_*` entity
  deltas, 16-bit `PF_*` playerinfo, 40-bit `svc_packmissile`, `svc_update_inv`
  (`SC1_*`/`SC2_*`), 6-hull `HW_PlayerMove` prediction, 64-bit-safe
  `hwprogs.dat` HexenC VM (all five official CRCs `25203`/`61593`/`40218`/
  `48691`/`27922`, Siege globals/fields, 121 builtins), 6th class *Dwarf* +
  authentic AC calculation, Siege top HUD banner, HexenWorld Rankings
  scoreboard (`PING | TIME | FRAGS | CLASS | TEAM | NAME`), Huffman-aware
  `slist`, and self-contained `.qwd` (28-byte usercmd) recording/playback +
  corrupt rejection. Also fixed `Q1_CL_EnsureEntity()` to keep
  `q1_cl.num_entities` synchronized for dynamic `hw`/`qw` packet entities.
  Passed `35 / 35` Meson tests on both Win64 and Win32 (including new
  `hw_compat_tests`) and verified Win64 OpenGL, Win64 Native Vulkan, Win32
  OpenGL, live UDP `26950` Vulkan ↔ `fntech2.ded.exe` Huffman multiplayer +
  chat, cross-process `.qwd` record/playback (`6,280 B`), corrupt `.qwd`
  rejection, and `qw`/`q1`/`hexen2`/`q2`/`q2re` non-regression against a
  clean-room synthetic fixture; retail `data1`/`hw/pak4.pak`/`hwprogs.dat` and
  retail `hwsv`/`hwcl` peer interop gates remain open awaiting user-supplied
  retail files ([record](2026-12-14-hexenworld-support.md),
  [JSON](2026-12-14-hexenworld-support.json)).
- **2026-12-14 (QuakeWorld `qw` clean-room profile, Protocol `28` runtime & bidirectional peer interoperability)**:
  Added **QuakeWorld** (`qw`, aliases `quakeworld`/`qworld`/`qwcl`/`qwsv`) as
  fnTech2's 21st registered immutable startup profile (`21` profiles across `18`
  titles / `19` title entries) with LIFO `qw/`-over-`id1/` VFS mounting,
  launcher companion card discovery & procedural `"QW"` emblem, exact
  Protocol `28` wire codec (`QW_BlockSequenceCRCByte` 1028-byte table isolated
  from Q2, `qw_netchan_t`, OOB `getchallenge`/`connect`/`status`/`ping`/`rcon`,
  delta `svc_packetentities`/`svc_playerinfo`, 48-bit `svc_nails`, `sv_mapcheck`
  MD4 `qw_checksum`/`qw_checksum2`, 16-bit `pmodel`/`emodel` CRCs `33168`/`6967`,
  sandboxed `svc_download`), shared `QW_PlayerMove` client/server physics,
  64-bit-safe `qwprogs.dat` (`CRC 54730`) QuakeC VM with dynamic field remapping
  and builtins `#0..#82`, QW Rankings scoreboard (`ping`/`pl`/`time`/`frags`/
  `team`/`name`), `slist` UDP `27500` `status` queries, and `.qwd`/`.mvd` demo
  tooling. Passed `34 / 34` Meson tests on both Win64 and Win32 (including new
  `qw_compat_tests`), live Win64 OpenGL & Vulkan + Win32 OpenGL rendering on
  `dm4`/`dm6`, live UDP `27500` `fntech2.exe` ↔ `fntech2.ded.exe` teamplay,
  `.qwd` record/playback round-trip (`9,350 B`) + corrupt `.qwd` rejection,
  **bidirectional Protocol `28` peer interoperability** against both
  **FTEQW64** (fnTech2 Vulkan client → FTEQW server with `0` warnings; FTEQW
  client → `fntech2.ded.exe`) and **ezQuake** (`ezquake.exe` →
  `fntech2.ded.exe`), and `q1`/`q2`/`q2-test`/`q2re` non-regression
  ([record](2026-12-14-quakeworld-support.md),
  [JSON](2026-12-14-quakeworld-support.json)).
- **2026-12-14 (Q2CL-01 Vulkan classic save interop & 109-map sweep, Q2CL-02 classic mod/HD pack breadth, and Q2CL-03 general KMQuake2 / Lazarus `kmq2` profile closure)**:
  Resolved the Win32 Vulkan classic savegame DLL base-relocation blocker by
  reserving the preferred Win32 DLL base (`0x20000000`/`0x10000000`) in
  `gamedll.c`/`common.c` prior to Vulkan ICD initialization and lazy-allocating
  `vk_md2_t::script_assets` in `vk_entity.c` (`-448.76 MiB` `.bss`, `556.89` →
  `109.90 MiB`), enabling bidirectional 1998 DRM-free retail `quake2.exe` ↔
  fnTech2 classic savegame exchange on **both OpenGL and Vulkan** (`Game
  library base address: 20000000`), alongside an exhaustive **109 / 109**
  retail map sweep (`baseq2` 47, `xatrix` 25, `rogue` 32, `ctf` 5), hub
  transitions (`base1 -> base2 -> base1`), and `idlog.cin+base1` (`Q2CL-01`
  remains `PARTIAL` awaiting standalone `3.05`–`3.19` DLLs and manual/physical
  sign-off). Extended `game3_needs_basedir_cwd()` to all classic `q2`/`q2-demo`
  mods and hardened `game3_proxy` edict bounds (`max_edicts` + `NULL` guards),
  qualifying **15 / 15** additional local classic mods (*Rocket Arena 2* live
  UDP `27988` GL/VK, 1998 *JailBreak v2.3a*, *Eraser Bot v1.010*, *WOD Xtreme*,
  *Awakening 2*, *Generations*, *Q2-25*, *Lazarus Classic*, *Unseen*, *Plasma*,
  *StroggQ2*, *Detain v3*, *YSPQ*, *Gladiator Recon* x86+x64) and neural-upscale
  2.0.1 HD packs with opt-in `fs_allow_pk3` (`Q2CL-02` remains `PARTIAL`
  awaiting external *Chaos DM*/*LMCTF*/*Weapons Factory*/classic *Freeze Tag*).
  Closed **`Q2CL-03`** with the isolated `kmq2` startup profile (expanding the
  catalog to **20 profiles across 17 titles**) + launcher companion card
  discovery, generalized 32/64-bit `kmq2_proxy` (`11 / 11` real Win64/Win32
  KMQuake2/Lazarus DLLs live-verified), `.pk3` + `basegame`..`basegame3`
  mounting, bounds-checked zlib `.savz` cross-process save/load (Win64 & Win32),
  `scripts/*.arena` + `levelshots/` previews in Classic & Modern RmlUi menus,
  generalized OpenGL & Vulkan world + model `.script` material shaders
  (including planar `mirror` reflection of envmap ceiling beams and `detail`
  mod2x), `33 / 33` Meson tests passing on both Win64 & Win32, and verified
  `q2re`/`q2-test`/`gravitybone` non-regression
  ([record](2026-12-14-q2cl01-q2cl02-q2cl03-completion.md),
  [JSON](2026-12-14-q2cl01-q2cl02-q2cl03-completion.json)).
- **2026-12-14 (`q2re` fog model parity — q2dm1 intermission vs Q2REX)**:
  Black-box screenshot comparison of `q2dm1` at the deathmatch intermission
  point (default settings, 1024×768) against Q2REX 0.18.0-dev. Baked lighting
  matched once fog was off in both engines (0.999–1.027× luminance per
  region). The fog-on difference came from the fog model: Q2RE attenuates fog
  by Euclidean eye distance (fit MAE 0.0042, scale exactly 1.0) and also fogs
  in-place sky brush faces when `skyfactor` is 0. Both behaviours are now
  implemented for `q2re` only (`refdef_t::fog_radial`, OpenGL
  `GLS_FOG_RADIAL`, Vulkan `VK_FOG_RADIAL`). Every other profile keeps
  planar-depth fog. OpenGL after the fix: region luminance 0.999–1.026×.
  Open issue found: Q2RE native modules do not run with the install directory
  as the working directory, so MMREX `.ent` overrides are skipped when
  `fntech2.exe` lives outside the install
  ([record](2026-12-14-q2re-fog-model-parity.md)).
- **2026-12-18 (Thirty Flights of Loving)** — [Steam x86 checks](2026-12-18-tfol-menus-and-reloads.md)
  compared the printed menu, in-game card, both Career branches and console
  to retail. Both renderers restored six slots twice, preserving the selected
  story and commentary mode.
- **2026-12-17 (Gravity Bone save relocation)** — The [Win32 x86 proxy fix](2026-12-17-gravitybone-save-relocation.md)
  restores the map's effect callbacks after loading. The slot from the Vulkan
  menu failure now loads on both Vulkan and OpenGL after DLL relocation.
- **2026-12-17 (Gravity Bone menus)** — Compared Classic and retained
  Modern with the standalone retail menus at the title and in both missions.
  Compared the console over the title, pause menu and gameplay. Verified
  the Career entry point, item bindings, separate save and load lists and in-session slot 19 load
  with the Windows x86 client on OpenGL and Vulkan. See the [menu comparison](2026-12-17-gravitybone-menus.md)
  for the controls tested by inspection, the intentional additions and the open checks.
- **2026-12-13 (Gravity Bone full entity, temp-entity, decal, and OpenGL/Vulkan effect parity)**:
  Completed an exhaustive audit and implementation of every Gravity Bone
  entity, `TE_*`, `EF_*`, `RF_*`, `EV_*`, `MZ_*`/`MZ2_*`, `SVF_*`/`RDF_*`,
  textured particle, surface decal, beam, and `.script` shader contract across
  both OpenGL and Vulkan: isolated `KMQ2_SVF_ENGINE_MASK` and Gravity Bone
  `KMQ2_RDF_BLOOM` in `kmq2_proxy.c` and `screen.c`; added zero-default
  textured/world-scaled/rotated/additive/`PART_FLAG_DECAL` particles across
  OpenGL (`tess.c`) and Vulkan (`vk_entity.c`); implemented OpenGL MD2
  `GLS_SCROLL_ENABLE` (`tcmod scroll`), view-space `GLSEXT_MESH_ENVMAP`
  spherical reflections matching Vulkan, Vulkan non-`twosided` scripted
  translucent backface culling, `RF_MIRRORMODEL`, and zero-size `.sp2` elision;
  and wired `TE_EXPLOSION1_NP` waterfall, `TE_FLECHETTE` lava plumes,
  `TE_FREONHIT` frost decals, `models/objects/laser/tris.md2` Freon trails,
  7-frame `r_explod_1..7.tga` particle explosions, `TE_STEAM`, `TE_BURPGAS`/
  `TE_CIGSMOKE`/`TE_CIGBIGSMOKE`, `TE_WINEGLASSBREAK` shards, blood/bullet
  decals, `EF_GRENADE` airplane contrails, `KMQ2_EV_*` event audio, and
  `CL_MuzzleFlash2` silence. Verified clean `win32-dev` (`23/23`, `/W2 /WX`)
  and `win64-dev` (`23/23`) builds, `113/113` Python tests, live windowed
  retail `parlo1` and `hof1` screenshots on both OpenGL and Vulkan (visual
  parity confirmed on waterfall, contrails, Freon decals, camera viewfinder,
  and scrolling rain windows), plus `q2` Win32 and `q2re` Win64 dedicated
  non-regression ([record](2026-12-13-gravitybone-entities-and-effects.md)).
- **2026-12-13 (Zaero and Juggernaut commercial expansion support — `Q2CL-02`)**:
  Implemented first-class *Zaero* (`zaero`/`zaereo`) and *Juggernaut: The New Story*
  (`juggernaut`/`jugfull`/`jugg`/`jug`/`canopy`) expansion support under the `q2`
  profile without weakening `com_gameProfile=auto` isolation: streaming VFS `.cin`
  playback from `.pak` archives (`src/client/cin.c`, fixing `elogo.cin`/`zlogo.cin`
  and `idlog.cin` while keeping `.ogv`/`.mkv`/`.mp4` real-FS only), Yamagi-compatible
  `sv_entfile` (`maps/<map>@<crc>.ent` with strict syntax and inline `*N` submodel
  validation in `src/common/cmodel.c` & `src/common/q2_expansions.c`, with
  `FS_PATH_GAME` scoping on unhashed `<map>.ent` fallback so `baseq2/maps/base1.ent`
  cannot bleed onto `jugfull/maps/base1.bsp`), classic Zaero
  256-sound table overflow resilience (`sv_allow_index_overflow`, `src/server/game.c`),
  mod-aware co-op `victory.pcx`/`jugend.pcx` restart (`src/server/init.c`), client-scoped
  `gl_polyblend` userinfo for Zaero (`src/client/main.c`), CD track `1` silence on
  `q2` (`src/client/sound/ogg.c`, fixing `zdm6`), base-config fallback after mod
  `default.cfg` during live `mod_switch` (`src/common/files.c`), honest `kmq2 ABI`
  detection and diagnostics under classic `q2` (`src/common/files.c`,
  `src/common/gamedll.c`), CLI shortcuts (`-zaero`, `-juggernaut`/`-jugfull`/
  `-jugg`/`-jug`), curated Zaero/Juggernaut `MapDB` fallbacks with bounded BSP
  `worldspawn` title extraction (`src/common/mapdb.c`), 9 Zaero weapon/item menu
  bindings (`src/client/ui/q2pro.menu`), dynamic `FS_ListMods` + `mod_switch` in
  Modern RmlUi (`src/client/ui_rmlui/`), and launcher expansion discovery, climb-out,
  and campaign map ordering (`src/launcher/launcher_catalog.cpp`). Verified clean
  `win64-dev` (`18/18`) and `win32-dev` (`18/18`) `-Dwerror=true` builds, `86/86`
  `pytest` checks, full live Win32 retail *Zaero* verification (20/20 maps, VFS
  `elogo.cin`+`zlogo.cin` chain, OpenGL & Vulkan screenshots including `zdef1` Visor
  HUD, all 4 Protocol `31` demos, cross-process classic save/load, live Vulkan
  `mod_switch`, Protocol `34`/`36` MP, Classic & Modern RmlUi screenshots), and
  full live Win32 retail 1998 *Juggernaut* CD verification (`JUGFULL/`: 25/25 maps
  `base1`–`jug21` + `jdm1`/`2`/`4`/`5`, real Yamagi `jug13@7ed4.ent` &
  `jug19@a903.ent` CRC mapfixes + unhashed `base1.ent` isolation, `baseq2/gamex86.dll`
  inheritance, `ntro.cin` + 2 Protocol `26` demos `demo1.dm2`/`demo2.dm2`, OpenGL &
  Vulkan custom monsters/Blender/Bauth renders, co-op `jugend.pcx`, cross-process
  save/load, Modern RmlUi 25-map Campaigns, and Protocol `34`/`36` MP)
  ([record](2026-12-13-zaero-and-juggernaut-support.md)).
- **2026-12-13 (Kingpin: Life of Crime `kingpin` standalone support & 1999 Demo runtime/visual verification)**:
  Registered the immutable `kingpin` profile (`base_game = "main"`, aliases
  `kp`/`kpin`/`kingpin-life-of-crime`, Steam App `38430` / GOG / Interplay /
  local discovery, `fntech2_kingpin.cfg`, `fntech2_kingpin_server.cfg`,
  Kingpin key aliases `U_ARROW`..`R_ARROW`/`ESC`, `+activate`, fallback MapDB,
  and launcher art-deco crown emblem). Implemented the clean-room `IDPX` v4
  MDX multi-subobject baker (`inc/format/mdx.h`, `src/common/mdx.c`) with
  per-subobject skin & hide-mask rendering, embedded-palette PCX decoding,
  `.tga` wall/HUD/actor textures, and conflict-free `SURF_ALPHA` →
  `SURF_ALPHATEST` `draw_flags` across both OpenGL and native Vulkan (also
  fixing a pre-existing `surface_v3` population omission in
  `src/common/bsp_template.c`). Implemented frozen Retail & 1999 Demo ABI POD
  types (`inc/shared/kingpin_game.h`), upstream-clean Protocol `31`/`32` wire &
  `.dm2` demo codec (`inc/common/kingpin_proto.h`, `src/common/kingpin_proto.c`,
  default UDP `31510`, `3104` configstrings), isolated `kingpin_proxy`
  (`src/server/kingpin_proxy/`) with automatic Retail/Demo ABI detection,
  `SV_SkinIndex`, `MDX_GetObjectBounds`, `longjmp`-safe scoped `basedir` CWD
  guard (`"."` shadow `basedir` preventing stack buffer overflow in
  `gamex86.dll`), `Kingpin_Pmove`, Base85 savegame wrappers, and the full
  Kingpin client (`src/client/kingpin_client.{h,c}`, OpenAL `voice_pitch` &
  sexed sounds, fog, lightflares, `CS_JUNIORS`, all Kingpin TEs/muzzleflashes/
  footsteps, and HUD/layout engine). Verified clean `-Dwerror=true` builds and
  `18/18` Meson C/C++ suites (including `kingpin_compat_tests`) on both
  `win32-dev` and `win64-dev`, plus live 1999 Kingpin Demo verification on
  Win32 x86: 7-map dedicated sweep, pixel-accurate OpenGL & Vulkan parity on
  `pawn_sr`/`sr1`/`sewer`, cross-process `save`/`load`, Protocol `31` `.dm2`
  record/playback, live UDP `31510` client↔server MP, launcher screenshot, and
  non-regression probes (`q2`, `q2-test`, `q2re`). Full retail `v1.00`–`v1.21`
  campaign & retail `kingpin.exe` bidirectional interop remain open awaiting a
  full retail install.
  ([2026-12-13 Kingpin support](2026-12-13-kingpin-support.md),
  [JSON](2026-12-13-kingpin-support.json))
- **2026-12-13 (SiN / SiN Gold `sin` profile, asset pipeline & v13/v14 ABI proxy)**:
  Registered the immutable `sin` profile (`base_game = "base"`, aliases
  `sin1`/`singold`/`sin-gold`/`sin_gold`, Steam App `1313`, `2015` *Wages of
  Sin* & `ctf` mod labels, `fntech2_sin.cfg`, root-dir `gamex86.dll` fallback,
  protocols `1038` / `.dm2` `3436` / retail `41`, launcher `EmblemKind::SiN` &
  `.sin` map scanning). Implemented clean-room GPL-2.0-or-later SiN formats and
  subsystems: bounds-checked `SPAK` & `SRPK` `.sin` archive loaders (`files.c`),
  `RBSP` v1 (`180 B` texinfo, `36 B` faces, `16` lightmap styles, `8 B`
  brushsides, `20`-lump `BSPX` `DECOUPLED_LM`/`FACENORMALS` support in
  `bsp_template.c`/`bsp.c`), `.swl` mipmapped paletted texture decoder with full
  256-entry magenta `(255, 0, 255)` color-key transparency + neighbor RGB bleed
  and DX10 `.dds` fallback into `.swl` across OpenGL & Vulkan (`sin_assets.c`,
  `images.c`, `surf.c`, `vk_ui.c`, `vk_world.c`, `vk_entity.c`), `SDEF` (`.def`)
  + `SBM` + `SAM` animated model baker (with frame-header-relative `fh_ofs +
  ofs_verts` multi-frame decoding, bones, frame commands, and weighted aliases)
  and `SPRT` (`.spr`) sprites across OpenGL & Vulkan (`sin_model.c`, `models.c`,
  `vk_entity.c`), `.mus` interactive soundtracks (`ogg.c`), SiN HUD
  (`HUD_DrawSiN()` in `screen.c`), and the isolated 90-slot `GetGameApi` v13/v14
  server proxy (`inc/shared/sin_game.h`, `src/server/sin_proxy/`, `Sin_Pmove`,
  Möller–Trumbore `fulltrace` hit-location raycasting, `Surf_*`, `CalcCRC`,
  `SoundLength`, and ASCII85/JSON savegame bridging). Verified clean `win64-dev`
  and `win32-dev` builds (`17/17` Meson tests each including `sin_compat_tests`),
  real SiN `SRPK` `pak0.sin` (`3,954` files) `silo` & `museum` live OpenGL &
  native Vulkan parity (animated `tech_guard_museum.def` & `grunt_ass.def`,
  `view_asrifle.def`, razor-wire `.swl` alpha cutouts, `silonorm.wav` `.mus`
  audio, SiN HUD), save/load round-trip, `.dm2` (`3436`) demo playback + live
  GL -> VK switch, `com_gameProfile auto`, Win32 `base/gamex86.dll` & root-dir
  fallback via clean-room v14 probe DLL (`fulltrace=1`), and `q2re`/`q2`/
  `q2-test`/`q1` non-regression ([record](2026-12-13-sin-support.md)). Live
  verification against a retail 1998 *SiN* / *SiN Gold* 32-bit `gamex86.dll`,
  retail `SPAK` `pak0.sin`, *Wages of Sin* (`2015/`), and retail Protocol `41`
  multiplayer interop remain open.
- **2026-12-13 (Heretic II `heretic2` support, clean-room `quake2.dll` shim, `.m8`/`.m32`/`.fm`/`.fnt`/`.bk`/`.smk` pipeline & OpenGL/Vulkan parity)**:
  Registered the immutable `heretic2` profile (`base_game = "base"`, aliases
  `htic2`/`heretic-ii`/`heretic-2`/`hereticii`, `Htic2-*.pak` precedence, `fntech2_heretic2.cfg`, 41-map
  fallback `mapdb`, UDP `28910`, Protocol `51` codec + internal `1038`
  transport, demo protocols `51`/`3436`, and `fntech2-launcher` auto-discovery
  + emblem with automatic Win32 dispatch). Implemented the full Heretic II asset
  pipeline with OpenGL and Vulkan parity (`inc/format/heretic2.h`,
  `src/common/heretic2_assets.c`: `.m8` palettized & `.m32` RGBA textures,
  16-node `.fm` Flex Models with `hidden_mesh_mask`, `.sp2`, `.fnt`, `.bk`
  tiled book backgrounds, `pics/Skies/<sky>*.m8`, `H2_NormalizeSurfFlags`
  preventing material bit 25 from colliding with `SURF_ALPHATEST`, FFmpeg
  `smackvideo`/`smackaudio` `.smk`, `Music/track%02d.ogg`, `gamemsg.txt`/
  `levelmsg.txt`, and `CS_MODELS`/`CS_SOUNDS` token decompression). Built the
  frozen Heretic II ABI (`inc/shared/heretic2_game.h`), clean-room Win32 x86
  9-export `quake2.dll` bridge (`src/common/h2_quake2_shim.c`,
  `src/common/h2_shim_host.c`, `H2_ReserveNativeModuleBase()`), isolated
  77-slot server proxy (`src/server/heretic2_proxy/` with `h2_pf_trace_box`,
  `PersistantEffects`, `Heretic2_Pmove`), retail Heretic II savegames
  (`server.ssv`, `123,136 B` `<map>.sv2` with full 24-slot contiguous
  `CS_STATUSBAR`, `game.ssv`, `<map>.sav`), Protocol `51` codec
  (`src/common/heretic2_proto.c`, keeping `q2proto/` upstream-clean), and
  Heretic II client (`src/client/heretic2_client.c`: damped third-person
  camera, clean-room Client Effects, native `CS_STATUSBAR` HUD interpreter,
  `.bk` Tome of Power console background, and zero-spurious-download checks).
  Verified clean `win32-dev` and `win64-dev` (`-Dwerror=true`) builds (`18/18`
  Meson tests each + `88/88` Python tests), live Win32 retail `E:\Games\Heretic II`
  6-map dedicated sweep + coop, visually verified OpenGL & Vulkan parity
  (`ssdocks`, `dmandoria`, console, live `VK -> GL` `vid_restart force`), OGG
  music & `.smk` decoding, `.dm2` record/playback, cross-process `save`/`load`
  (`ssdocks` & `sswarehouse`) + retail `save0`, live UDP `28910` `fntech2.ded`
  ↔ `fntech2` Vulkan multiplayer (`0` failed downloads), Win64 honest x86
  rejection + 64-bit `heretic2_probe_game.dll` live boot, and `q2`/`q2re`/
  `q2-test`/`q1` non-regression ([record](2026-12-13-heretic2-support.md)).
  Bidirectional live multiplayer interop against retail `Heretic2.exe` on
  Protocol `51`, retail Protocol `51` `.dm2` demo playback, full campaign
  playthrough, and custom Heretic II `.cfg`/book menus remain open.
- **2026-12-13 (John Romero's Daikatana `daikatana` clean-room support & OpenGL/Vulkan parity)**:
  Registered the immutable `daikatana` startup profile (`base_game = "data"`,
  aliases `dk`/`dk1`/`john-romeros-daikatana`, Steam App `242980`,
  `fntech2_daikatana.cfg`, default UDP port `27992`, launcher Steam/GOG/local
  discovery with 72-byte PAK map scanning and katana emblem). Implemented
  bounds-checked clean-room codecs (`inc/format/daikatana.h`,
  `src/common/daikatana_assets.c`, `inc/format/dkm.h`, `src/common/dkm.c`):
  72-byte Daikatana `.pak` archives with RLE/back-reference decompression
  (`FS_DKMEM`), `IBSP` v41 (`21` lumps, `32 B` `dleaf_t`, surface/content flag
  remapping avoiding `DK_SURF_SAND` ↔ `SURF_ALPHATEST` and `DK_SURF_FULLBRIGHT`
  ↔ `SURF_SLICK` collisions), WAL v3 (`892 B` header + `768 B` embedded RGB
  palette), 8/24/32-bit BMP (with index `255` and magenta `RGB(255,0,255)`
  chroma-key transparency + `pics/colormap.bmp` palette), DKF fonts, `CVSC` XOR
  `0x96` `.vsc` tables, Microsoft IMA ADPCM (`0x0011`) 4-bit mono/stereo WAV
  decoding (`src/client/sound/mem.c`, unlocking all `1,441` ADPCM sounds in
  `pak1.pak`), and the DKM v1/v2 (`DKMD`, full 11-10-11 packed precision,
  hardpoint surface stripping) multi-surface model baker wired into both OpenGL
  and Vulkan alongside `env/32bit/` skyboxes, worldspawn fog, and plural
  `sounds/` path resolution (client audio, MP downloader, and server download
  policy). Implemented the architecture-neutral clean-room built-in Daikatana
  server runtime (`inc/daikatana/dk_game.h`, `src/daikatana/`) driven by
  `weapons.vsc`/`aidata.vsc`/`monstersounds.vsc`/`mapnames.vsc`/`e*decoinfo.csv`
  (all E1–E4 + Daikatana weapons, XP/Boost progression, Superfly/Mikiko
  sidekicks, movers/triggers/healthtree/pickups/AI, JSON cross-process saves)
  and native statusbar HUD (`src/client/daikatana_hud.c`, `dkchars`, `dkqcon`).
  Verified clean `win64-dev` and `win32-dev` builds (`-Dwerror=true`, `18/18`
  Meson tests each including `daikatana_compat_tests`), live official Daikatana
  Demo 9-map sweep (`e1m1a`–`e3dm2`), OpenGL & native Vulkan visual parity
  (`e1m1a` + Daikatana + Superfly/Mikiko, `e2m2a`, `e3m2a`, `e1dm1`), live
  GL ↔ VK ↔ GL switching, cross-process `save`/`load`, `.dm2` demo
  record/playback, live UDP `27992` MP (`0` download failures), and `q2re` /
  classic non-regression ([record](2026-12-13-daikatana-support.md)). Closed-source
  retail `dlls/physics.dll`/`world.dll`/`weapons.dll`/`gce.dll` loading,
  closed-source retail `daikatana.exe` wire/save interoperability, and full
  4-episode retail campaign verification remain honestly recorded as open.
- **2026-12-13 (Anachronox `anachronox` standalone profile, clean-room asset codecs, built-in RPG runtime & full retail 2-CD verification)**:
  Added immutable startup profile `anachronox` (aliases `anox`, `anoxdata`;
  standalone `base_game = "anoxdata"`, Steam App `242940`, launcher discovery +
  `MAPS.dat` scanning + emblem), bounds-checked `ADAT` v9 archive mounting (all
  11 retail `.dat` archives including `SPRITES.dat`, `18,645` files), `IBSP` v38
  surface flag sanitization, `ATD1` & 8/24/32-bit `BMP` textures, shared
  multi-surface `MD2` v15 (`ver_hi=0/1/2`) & `MDA1` model baker, two-sided
  alpha-tested alias foliage & world grates on both OpenGL and Vulkan, VFS MP3
  music, `entity.dat`/`.gdb`/`textureinfo.dat`/`.ape`/`.bed` loaders, an
  architecture-neutral built-in clean-room RPG server runtime (party companions,
  combat/MysTech, FatStat, doors, dialogue, cross-process JSON saves), and the
  native `GRAPHICS.dat` HUD. Verified clean `win64-dev` and `win32-dev` builds
  (`/W2 /WX`, `18/18` Meson tests each), full retail 2-CD & July 2001 Demo
  OpenGL/Vulkan visual parity (`whitendon`, `bricksb`, `hephaestus`, `levant`,
  `rowdys`, `baltown`, `senderss`, `demo_levant`), live GL ↔ VK ↔ GL switching,
  cross-process JSON save/load, `.dm2` record/playback, Win32 x86 runtime, and
  sibling non-regression (`q2re`, `q2`, `q2-test`)
  ([record](2026-12-13-anachronox-support.md)). Full binary `.ape` bytecode VM
  quest scripts, Cinemachronox `.s` cutscenes, and full campaign playthrough
  remain `PARTIAL`.
- **2026-12-13 (UFO: Alien Invasion 2.5 `ufoai` full support, unified OpenGL/Vulkan `R_Mesh3D` parity & bidirectional TCP Protocol `18` interop)**:
  Registered the immutable `ufoai` startup profile (`base_game = "base"`,
  aliases `ufo`/`ufo-ai`/`ufoalieninvasion`, `fntech2_ufoai.cfg`, `base/0*.pk3`
  probing/mounting, launcher discovery + emerald saucer emblem), implemented
  symmetric OpenGL (`src/refresh/mesh3d.c`) and Vulkan
  (`src/rend_vk/vk_mesh3d.{h,c}`, `75` validated SPIR-V modules) `R_Mesh3D`
  bridges with live `r_renderer` switching and zero direct OpenGL calls in
  `src/ufoai/`, and adapted the complete GPL-2.0-or-later UFO:AI 2.5 runtime
  (`ufoaiorg/ufoai` `59e97870`) onto fnTech2's shared OpenGL/Vulkan, OpenAL
  Soft + FFmpeg, FreeType 2, SDL3/native input, self-contained XML DOM
  (`src/ufoai/common/xml.cpp`), and self-contained GNU `.mo` i18n
  (`src/ufoai/client/cl_i18n.cpp`) subsystems (zero `SDL 1.2`, `SDL_mixer`,
  `SDL_ttf`, `mxml`, or `libintl`). Verified clean `win32-dev` and `win64-dev`
  builds (`18/18` Meson tests each including `ufoai_compat_tests`, `86/86`
  pytest), Win32 dedicated RMA (`+village2`, `26` tiles, `8,092` files, `58`
  scripts, official 32-bit `base/game.dll`), OpenGL ↔ Vulkan visual parity and
  live switching across Main Menu, 3D Earth Geoscape, 2D flat map, PHALANX Base,
  Equipment, cross-process `.savx` (`slot0.savx`, `21` subsystems), and 3D
  Battlescape (`+africa`, `16,706` tris, bilinear lightmaps, soldiers +
  Ortnok), bidirectional TCP Protocol `18` interop against official `ufoded.exe`
  (Direction A, Vulkan client) and `ufo.exe` (Direction B, `fntech2.ded.exe`),
  Win64 honest PE mismatch diagnostic, `fntech2-launcher` discovery, and
  `q2re`/`q2`/`q2-test`/`q1` non-regression
  ([record](2026-12-13-ufoai-support.md)). Full end-to-end campaign playthrough,
  Equipment soldier portrait clip alignment, and physical audio/controller
  sign-off remain open.
- **2026-12-13 (Soldier of Fortune `sof` clean-room support & retail verification)**:
  Registered the immutable `sof` startup profile (`base_game = "base"`,
  `fntech2_sof.cfg`, `FNTECH2_MODULE_ABI_SOF`, `FNTECH2_MARKER_SOF`, procedural
  brass dog-tag/reticle launcher emblem, architecture-neutral `"Built-in"`
  badge), implemented `IBSP` v46 (`44 B` faces with decoupled lightmaps, `32 B`
  leaves, `SOF_SURF_ALPHA_TEXTURE` → `SURF_ALPHATEST`), clean-room `.m32` v4 /
  `.ifl` / `.adp` 4-bit IMA ADPCM / `pics/sky/*.txt` / `.fnt` / `.rof` / `.sp` /
  `.ghb` GHOUL codecs across both OpenGL (`GL_UploadSoFSkyFace`) and Vulkan,
  the architecture-neutral `GetSoFGameAPI` runtime (12 weapons, 5 equipment
  items, 7 hit zones, 52-map `mapdb`, JSON saves), native `pics/interface2`
  HUD, and `SVC_DirectConnect` quoted-userinfo space preservation. Verified
  clean `win64-dev` and `win32-dev` builds (`-Dwerror=true`, `21/21` Meson
  tests each), all `52 / 52` retail maps on `fntech2.ded`, OpenGL & native
  Vulkan parity (`irq1a`, `jpn1`, `ger1`, `tsr1`, `kos1`, `sib1`, `tut1`), live
  GL ↔ VK switching, cross-process JSON saves, `.dm2` demos, Protocol `36` UDP
  MP (`dm/nycdm1`), `.adp` OpenAL Soft/DirectSound playback, official 2000 Demo
  (`tsr1` GL/VK & `tut1` ded), and launcher discovery
  ([record](2026-12-13-sof-support.md)). Retail `gamex86.dll`/Protocol
  `3434`–`3436` interop, `.rmf`/`.os`/`.dms`,
  and Demo `tut1` GL timeout remain honestly open.
- **2026-12-13 (Hexen II `hexen2` full profile, HexenC VM, 8-hull BSP29, RAPO v50, Protocol 18/19 & OpenGL/Vulkan verification)**:
  Registered the immutable startup profile `hexen2` (`base_game = "data1"`,
  aliases `hx2`/`hexen-2`/`hexenii`/`hexen-ii`, Steam App `9060`,
  `fntech2_hexen2.cfg`, launcher `data1` discovery, `"HexenC"`
  architecture-neutral module resolution, `portals`/*Portal of Praevus* mod
  naming, and procedural gothic `"H2"` crest emblem). Implemented clean-room
  Hexen II support behind `Com_GameIsHexen2()` and `Com_GameUsesQ1Runtime()`:
  8-hull BSP29 (`80 B` `dmodel_t`, base vs. `portals` hull 4 bounds,
  `"MIDI"`/`"CD"` worldspawn keys), `RAPO` v50 MDL (separate `num_st`, 16-byte
  `dnewtriangle_t`, `H2_MF_HOLEY`/T7G1/T4A4 skin transparency) and `IDSP` v2 SPR
  across OpenGL & Vulkan, HexenC v6 VM (CRCs `38488`/`26905`/`14046`, dynamic
  field remapping, `CALL1H..8H`, `FETCH_GBL_*`, `CSTATE`/`CWSTATE` 20 Hz,
  `OP_RAND*`, 118-slot builtin table), 6-hull collision/`H2_SOLID_PHASE`/
  movetypes/`movechain`, Protocol `18`/`19` (UDP `26900`, `"HEXENII"`,
  `svc_spawnbaseline`, `svc_clientdata`, `svc_update_inv`, `svc_reference` +
  `H2_U_*` + `svc_clear_edicts`, `H2_TE_STREAM_*`, `clc_move` + `light_level`,
  `H2_CLC_*`), `H2_CE_*` client effects, hub level transition persistence
  (`H2_Hub_*`), `strings.txt`/`puzzles.txt`/`infolist.txt`/`maplist.txt`
  (`progs2.dat`), `gfx/menu/conchars.lmp` font fallback with quiet `gfx.wad`
  absence, Hexen II HUD (`+showinfo`, `+infoplaque`, `invleft`/`invright`/
  `invuse`), and native class/difficulty menus. Verified clean `win64-dev` and
  `win32-dev` builds (`hexen2_compat_tests`), headless `fntech2.ded.exe` (UDP
  `26900`, Protocol `19`), and windowed OpenGL + Vulkan visual parity captures
  against a clean-room synthetic `data1/` fixture
  ([record](2026-12-13-hexen2-support.md)). Live retail
  `data1/pak0.pak`/`pak1.pak`/`portals/pak3.pak` and retail peer interop gates
  remain open awaiting user-supplied retail files.
- **2026-12-12 (Quake II Rerelease `q2re`, classic `q2`, community mods & MVD/HTTP verification)**:
  Fixed `cgame` session lifecycle tracking (`CG_InitSession`/`CG_ShutdownSession`,
  `cl.attractloop` in `CG_CL_InAutoDemoLoop`), `cgame.c` KFont `scale` metrics
  (`#23` partial), `CL_CleanupDemos()` zlib leak, and the upstream `q2repro`
  KEX Protocol `2023` multiplayer demo seek bug (`emit_delta_frame()`
  `features.playerstate_clientnum` guard + `CL_EmitDemoSnapshot()` return-code
  checks), resolving GitHub `#22`. Fixed upstream `q2repro` MVD `.mvd2` wire
  codec and spectator bugs across `src/common/msg.c` (flag-aware
  `MSG_WriteCoordP`/`MSG_WriteCoordE`/`MSG_WritePos`, `PPS_REMOVE`/`PPS_MOREBITS`,
  `MSG_PS_RERELEASE` field parity), `src/server/mvd.c` (`extrabits << SVCMD_BITS`),
  `src/server/mvd/parse.c` (`PROTOCOL_VERSION_MVD_RERELEASE` header &
  `svs.server_info.game_api` sync), `src/server/mvd/client.c` (`MSG_WriteShort`),
  `src/server/mvd/game.c` (`MVD_FollowStop` float `delta_angles` & rerelease
  `Waiting Room`), and `src/client/gtv.c`. Verified clean `win64-dev` (`14/14`),
  `win32-dev` (`14/14`), and WSL2 Linux GCC 13.3.0 (`-Dwerror=true`, `12/12`)
  builds; verified stock retail `game_x64.dll` across `Q2Game.kpf`/`mapdb.json`/
  `.nav`/natural-sort precedence, all 5 `q2re` campaigns (Base, *The Reckoning*,
  *Ground Zero*, *Call of the Machine* up to `35.6 MB` `QBSP`, *Quake II 64*)
  with 20-weapon radial wheel + DOF on Vulkan & OpenGL, cross-process `SSV2`
  saves, KEX `2022`/`2023` + Q2REPRO `1038` + `.mvd2` demos, bidirectional
  Protocol `1038` `Q2REPRO` interop, and honest offline service failure
  (advancing `q2re` to `6 / 8` gates `PASS`, with Rendering/Audio/Input and
  `ONL-02` remaining `PARTIAL`). Also verified classic `q2` 17-map multi-unit
  sweep + bidirectional 1998 retail `quake2.exe` classic saves, 8/8 classic
  community mods + community `BSPX` (`LIGHTGRID_OCTREE`/`FACENORMALS`) maps,
  live GTV relay & classic/rerelease `.mvd2` round-trips, and live Linux
  `libcurl 8.5.0` HTTP asset downloads ([record](2026-12-12-q2re-and-q2-full-compatibility-verification.md)).
- **2026-12-12 (Quake 1 `q1`/`q1re` ecosystem, 2021 Remaster, CSQC & tooling — `Q1-05`, `Q1-06`, `Q1-07`)**:
  Implemented DarkPlaces/FTE `effectinfo.txt` (`FTE_PART_NAMESPACE_EFFECTINFO`,
  `132` effects / `355` stages on Arcane Dimensions 1.80), live non-latched
  `game <mod>` switching, multi-mod `-game` stacking, `.pk3`/`.zip` Q1 archives,
  `maps [filter]` with BSP worldspawn titles & tab completion, in-game Mods &
  Maps Browsers (`menu_mods`, `menu_maps`), `scr_sbarstyle 1` transparent
  widescreen HUD & `scr_sbarscale`/`scr_menuscale`/`scr_conscale`, expanded
  launcher Q1 community catalog, 2021 Quake Remaster content (`Q1_Loc` `1,646`
  `$qc_*` entries, `dopa` `e5m1`, `mg1` `start`, `Q1_DecodeLmpSkin` + glowmaps,
  live-toggleable `r_q1_md5` GPU-skinned MD5 overrides on both OpenGL and Vulkan,
  `Q1_SVC_ACHIEVEMENT` → `Q1_Online_NotifyAchievement`), clean-room isolated
  Client-Side QuakeC (`csprogs.dat` / `EXT_CSQC` + server `#232 addstat` with
  `256` stats), speedrun demo tooling (`demo_setspeed`/`pause`/`seek`/`rewind` +
  timer/speedo), and non-blocking UDP `slist` + deduplicated `Q1_M_JOIN` Server
  Browser. Verified clean `win64-dev` and `win32-dev` builds (`15/15` Meson
  tests each) and live OpenGL & Vulkan probes across Arcane Dimensions 1.80
  (`csprogs.dat` `335` funcs / `6456` stmts, `0` faults), retail `id1`, live
  `fntech2.ded` UDP `26000` discovery, and Steam 2021 Remaster (`auto` → `q1re`,
  `QuakeEX.kpf`, `dopa`, `mg1`, pixel-verified MD5 ↔ MDL switching)
  ([record](2026-12-12-q1-ecosystem-complete.md)). Direct 1997 `Winquake.exe`
  interop, full campaign playthroughs, and physical audio/controller sign-off
  remain open under `Q1-01`.
- **2026-12-12 (Clean-room optional online-services boundary & `q1re` profile — `ONL-01`)**:
  Registered the immutable `q1re` startup profile (`base_game = "id1"`, Steam
  App `2310`, `rerelease/`, `QuakeEX.kpf` probing/mounting, `fntech2_q1re.cfg`,
  `Com_GameIsQ1RE()`, and launcher dual-install discovery), implemented the
  versioned clean-room dual-slot C provider ABI (`inc/common/online_provider_api.h`)
  and hardened quiet optional loader (`src/common/online.c`) scoped strictly to
  `q1re` and `q2re`, wired `NA_RELAY` (`src/common/net/net.c`), `Q1_NET` relay
  transport (`src/q1/q1_net.c`, `src/q1/q1_online.c`), and `q2re` hooks
  (`Q2P_SVC_ACHIEVEMENT`, verified `social_id` / `lobby_usernum` into
  `ClientChooseSlot` / `ClientConnect`, `PF_ReportMatchDetails_Multicast`,
  presence, and lobby chat). Verified clean `win64-dev` and `win32-dev` builds
  (`15/15` Meson tests each including dynamic fake-provider DLL tests), `75/75`
  Python compliance/roadmap/doc tests (enforcing zero proprietary SDK artifacts
  and user-doc silence on external bridge libs), and isolated live `q2re`,
  `q1re`, and classic `q1` probes with zero online console noise
  ([record](2026-12-12-online-services-provider-boundary.md)). Live `q1re`
  retail Remaster (`Q1-06`) and cross-platform sign-off remain tracked in
  `ONL-02`.
- **2026-12-12 (Quake 1 `q1` extended QuakeC VM & community builtins — `Q1-04`, plus shared WAV/GL fixes)**:
  Resolved the two shared issues from the prior round: raised WAV/OGG sample-rate
  bounds to `4000..192000 Hz` (`src/client/sound/mem.c`) with 64-bit fixed-point
  DMA resampling (`src/client/sound/dma.c`), and added `shader_normalize_bits()`
  (`src/refresh/shader.c`) to eliminate `Texture u_shadowmap_cmp not found` on
  OpenGL non-lightmapped shaders. Implemented `Q1-04`: FTE v7 16/32-bit
  `progs.dat` (`PR_EXT_QC_32BIT`) + extended FTEQCC opcodes, `pr_checkextension = 1`
  + strictly truthful `#99 checkextension`, `DP_SV_ROTATINGBMODEL`, $O(\log N)$
  BSP branch-and-bound `DP_QC_GETSURFACE`/`GETSURFACEPOINTATTRIBUTE`/
  `GETSURFACETRIANGLE` (client & dedicated), RMQ `EFFECTS2`/`COLORMOD`/`GLOW` +
  weather/particle temp-entities (`DP_TE_PARTICLERAIN`/`SNOW`/`CUSTOMFLASH`/
  `DP_SV_POINTPARTICLES` + `r_part_rain`), string/`sprintf`/tokenizer/math/
  entity/reflection/console builtins, `KRIMZON_SV_PARSECLIENTCOMMAND`,
  `EXT_BITSHIFT`, strictly `homedir/data/`-sandboxed `FRIK_FILE`, and bounded
  mega-map PVS tables for 35k+ leaf maps (`ad_azad`). Verified in expanded
  `q1_compat_tests` (Win64 & Win32), `71/71` Python tests, live Arcane
  Dimensions 1.80 (`start`, `ad_sepulcher`, `ad_azad`, `ad_tears` on OpenGL,
  Vulkan, Win32, and `fntech2.ded` with `[ENGINE] Advanced Engine`,
  `+ Weather System enabled`, `0` sample-rate warnings, and `0` QuakeC errors),
  `id1` `r_scale 2` OpenGL (`0` `u_shadowmap_cmp` warnings), and `q2`/`q2-test`/
  `q2re` non-regression ([record](2026-12-12-q1-quakec-extensions.md)).
- **2026-12-12 (Digital Paint: Paintball 2 `paintball2` standalone support)**:
  Registered the `paintball2` profile (`base_game = "pball"`, aliases
  `pb2`/`pball`/`dpball`, Win32 x86 official Build 48 `pball\gamex86.dll` +
  `dp_botlib.dll`, Protocol `34` preferred with `36` supported, `10 Hz`
  default `sv_fps`, `configs/default.cfg`, `fntech2_paintball2.cfg`, and
  launcher discovery + paintball splat emblem). Implemented the shared
  bounds-checked SKM1+SKP skeletal model baker (`inc/format/skm.h`,
  `src/common/skm.c`, `tests/skm_tests.c`) with multi-mesh `pb2{r,b,p,y}.skin`
  team skins and `.skinlist` support, Paintball 2 `hr4/` 4× texture lookup and
  logical dimension overrides, OpenGL + Vulkan SKM & skybox parity (including
  stripping Paintball 2's `CS_SKY` fog suffix and honoring `SURF_SKY | SURF_NODRAW`
  sky portals in Vulkan `vk_world.c`), `game3_proxy` scoped `basedir` CWD
  guard, `build = "48"` userinfo, upstream-clean `TE_PAINT_GRENADE` (`123`) /
  `TE_DEBUG_LINE` (`124`) interception, Paintball 2 format-code stripping &
  binary print handling, zero-spurious-download remote asset checks, and the
  native Paintball 2 HUD (`HUD_DrawPaintball2()`). Verified clean `win32-dev`
  (`-Dwerror=true`) and `win64-dev` builds (`14/14` Meson tests each), 6-map
  Win32 dedicated sweep, OpenGL & Vulkan parity against official Build 48
  `E:\Games\Paintball2`, Protocol `34` `.dm2` demo round-trip, live Interop
  Direction A (fnTech2 Vulkan → retail `paintball2.exe` Build 48 dedicated
  server, `0` spurious downloads), `fntech2.exe` ↔ `fntech2.ded.exe` UDP
  Protocol `34`, and `q2`/`q2-test`/`q2re`/`q1` non-regression
  ([record](2026-12-12-paintball2-support.md)). Interop Direction B (retail
  graphical `paintball2.exe` client blocked on this host inside `ref_pbgl.dll`)
  and Paintball 2 custom `.txt` menus/scoreboard UI remain open.
- **2026-12-12 (Quake 1 `q1` mega-map limits, `BSPX`/`LIT2`/`.ent`, and visual/audio/`72 Hz` parity — `Q1-02`, `Q1-03`)**:
  Lifted Q1 mega-map caps with on-demand dynamic allocation (`max_edicts` up to
  `32768`, PVS-culled static entities up to `16384`, `4096` model/sound
  precaches, chunked 32 KB signon buffers), added auto-promoting `sv_protocol`
  (`15 → 666 → 999` RMQ while keeping strict `15` for retail BSP29/explicit
  `sv_protocol 15`), `scale`/`weaponalpha` wire + render plumbing, thin-submodel
  `-1/+1` bounds spread (`ad_tears`), bounds-checked `BSPX` (`RGBLIGHTING`,
  `LIGHTING_E5BGR9`, `DECOUPLED_LM`, `LMSHIFT`, `LIGHTGRID_OCTREE`, `BRUSHLIST`),
  HDR `LIT2` (`E5B9G9R9`), external `.ent` and `textures/` (+ `_glow`/`_luma`)
  overrides. Added OpenGL & Vulkan parity for `gl_overbright` (`2x` default /
  `1x` toggle), pixel-art filtering default, EXP2 fog (`worldspawn`,
  `Q1_SVC_FOG`, `fog`, `r_skyfog`), 6-face custom skyboxes (`gfx/env/*`),
  per-map/cvar liquid translucency, Vulkan Q1 inline-bmodel miptex/glowmap/
  `SURF_ALPHATEST`, portable `r_dither`/`r_scale`, `r_waterwarp`,
  `q1_r_dlight_shadows`, `scr_sbaralpha`, VFS/loose OGG soundtrack
  (`OGG_PlayTrackByName`, `cd`/`music`), BSP `leaf_ambients[4]` + underwater
  OpenAL EFX low-pass, and decoupled fixed `72 Hz` (`sv_ticrate`) physics.
  Verified on Win64 & Win32 (`14/14` Meson tests each, `71/71` Python tests),
  live Arcane Dimensions 1.80 (`start`, `ad_sepulcher`, `ad_tears`) on OpenGL &
  Vulkan with live VK ↔ GL ↔ VK switching, retail `id1` visual features &
  `demo1`, and `q2`/`q2-test`/`q2re` non-regression
  ([record](2026-12-12-q1-megamap-and-visual-parity.md)).
- **2026-12-12 (Retail Quake 1 `q1` full support & OpenGL/Vulkan parity)**:
  Registered the `q1` profile (`base_game = "id1"`, aliases
  `quake`/`quake1`/`id1`, Steam App `2310`, `fntech2_q1.cfg`, QuakeC v6
  bytecode ABI supporting both Win64 x64 and Win32 x86, `-hipnotic`/`-rogue`/
  `-game`/`-basedir`/`-listen`/`-dedicated` CLI compatibility, and launcher
  discovery + emblem). Implemented the complete Quake 1 subsystem under
  `inc/q1/` and `src/q1/`: `gfx/palette.lmp` & WAD2 (`gfx.wad`) / QPIC `.lmp` /
  `CONCHARS` decoders with fullbright extraction (`224..254`) and player
  shirt/pants translation; BSP29/`2PSB`/`BSP2` loader with embedded miptex,
  `.lit` RGB lightmaps, `+0..+9`/`+a..+j` texture animation, scrolling sky +
  Vulkan sky cubemap, liquids, fences, and 4 collision hulls; MDL (`IDPO` v6)
  with `onseam` doubling and frame/skin groups, SPR (`IDSP` v1), and
  standalone item `.bsp` (`maps/b_*.bsp`) baking across both OpenGL and Vulkan;
  64-bit-safe QuakeC v6 VM (`progs.dat`, all 67 opcodes, 78 builtins +
  `checkextension`), hull collision, monster AI/physics, and retail
  `SAVEGAME_VERSION = 5` `.sav` savegames; NetQuake Protocol `15` / FitzQuake
  `666` / RMQ `999` over loopback and UDP `26000`; `.dem` playback/recording,
  authentic `gfx.wad` Status Bar (stock/`hipnotic`/`rogue`), and retail
  `gfx/*.lmp` Menus with live OpenGL ↔ Vulkan switching. Verified clean
  `win64-dev` and `win32-dev` builds (`14/14` Meson tests each including
  `q1_compat_tests`, `71/71` Python tests), live retail `id1`/`hipnotic`/
  `rogue`/`E:\Games\Quake` PAKs across OpenGL & Vulkan, live GL ↔ VK ↔ GL
  switching, `.dem` record/playback, bidirectional UDP Protocol `15` & `.sav`
  interop with `QuakeSpasm-Spiked` 0.93.2, and `q2re`/`q2`/`q2-test`
  non-regression ([record](2026-12-12-q1-retail-support.md)). Direct
  interactive desktop interop against 1997 `Winquake.exe` and full campaign
  playthroughs remain open.
- **2026-12-12 (D-Day: Normandy standalone support)**: Registered the `dday`
  profile (`base_game = "dday"`, aliases `dday-normandy`/`ddaynormandy`/
  `normandy`, x64/x86/Linux/macOS classic API v3 modules with upstream
  `game<arch>.real.<ext>` and `dday/<platform>/` fallback, Protocol `36` Q2PRO),
  added `ClassifyDDayDir()` standalone probing (preserving classic Q2+`dday/`
  installs as `q2` and flagging mixed `action/`+`dday/` as ambiguous),
  extended `game3_proxy` `longjmp`-safe scoped `basedir` CWD handling across
  all D-Day lifecycle hooks (`dday/motd.txt`, `dday/ents/*.ent`, `campaigns/`,
  `navigation/`), generalized dynamic `maps/*.bsp` `mapdb` fallback, and added
  the WWII Allied star launcher emblem (`EmblemKind::DDay`). Verified clean
  `win32-dev` (`-Dwerror=true`) and `win64-dev` builds (`12/12` Meson tests
  each + `71/71` Python tests), live Win64 & Win32 dedicated (`gamex86_64.dll`,
  `gamex86_64.real.dll`, `gamex86.dll`), Win64 OpenGL & native Vulkan Team/Class
  menus and `dday/motd.txt`, Win32 OpenGL `base1` + bots, live Win64 Protocol
  `36` client/server play (`0` redundant `FS_Restart`), and `aqtion`/`q2`/`q2re`
  non-regression ([record](2026-12-12-dday-support.md)). Full upstream
  `DDaynormandyFPS` asset pack and public D-Day server interop remain open.
- **2026-12-12 (AQtion / Action Quake 2 standalone support & generalized
  non-`baseq2` base-game architecture)**: Registered the `aqtion` profile
  (`base_game = "action"`, aliases `aq2`/`action`/`actionquake2`, Steam App
  `1978800`, x64/x86/Linux/macOS native classic API v3 modules, Protocol `36`
  Q2PRO), generalized hardcoded `BASEGAME` / `"baseq2"` assumptions across
  `files.c`, `http.c`, `ui/servers.c`, `refresh/images.c`, `client/parse.c`,
  `server/main.c`, and `server/bot_bridge.c` via `FS_BaseGame()` /
  `FS_ServerGameDir()`, added `action/<platform>/` module search in
  `gamedll.c`, dynamic `maps/*.bsp` `mapdb` fallback, `10 Hz` default `sv_fps`,
  `longjmp`-safe scoped `basedir` CWD handling in `game3_proxy.c` for
  `aq2-tng`'s `fopen("action/action.ini")`, and launcher emblem/discovery
  support. Verified clean `win32-dev` (`-Dwerror=true`) and `win64-dev` builds
  (`12/12` Meson tests each), live Win64 & Win32 dedicated + OpenGL runs
  against compiled GPL `aq2-tng` `gamex86_64.dll` / `gamex86.dll` (`teamplay 1`
  menu, `base1`/`q2dm1`, `aq2rtx.pkz` MD3 viewmodels, `action/win64/` lookup,
  Win64 Protocol `36` client/server live chat), and `q2`/`q2re` non-regression
  ([record](2026-12-12-aqtion-support.md)). Steam AQtion asset pack and Vulkan
  visual verification remain open.
- **2026-12-12 (Classic Quake II `q2`, `q2-demo`, and October 1997 `q2-test`
  compatibility)**: Implemented the isolated `q2-test` pre-retail API v1 server
  proxy (`inc/shared/q2test_game.h`, `src/server/q2test_proxy/`), bounds-checked
  Protocol `25` demo decoder (`src/client/demo_q2test.{h,c}`), pure retail
  classic savegame codec (`src/server/save_classic.{h,c}`, `137,216 B` `.sv2` &
  `server.ssv`, keeping `q2re` `SSV2` untouched), classic API v1/v2/v3 dispatch
  with upstream `ReadLevel -> linkentity` crash fix and pre-3.20 root-dir
  `gamex86.dll` fallback, `Q2PROTO_ParseChallenge` plain retail `3.20`
  challenge fallback (keeping `q2proto/` upstream-clean), upstream protocol `34`
  16-bit `qport` server fix (`src/server/main.c`), protocol `26`–`33` mid-demo
  context reset, classic `mapdb` fallbacks, and `cgame_classic.c` `string2`
  fix. Verified clean `win32-dev` (`-Dwerror=true`) and `win64-dev` builds
  (`12/12` Meson tests each + Python suites), live Win32 x86 `q2-test` across
  `demo1`–`demo3`, Oct 1997 `save0`, and 582-frame Protocol `25` demo (closing
  all four `q2-test` gates and `Q2DT-01`), live Win32 x86 `q2` across `baseq2`,
  `xatrix`, `rogue`, and `ctf` on OpenGL & Vulkan, multi-protocol demos
  (`26`, `32`, `33`, `34` + record + malformed), bidirectional Protocol `34`
  multiplayer interop against retail `quake2.exe`, `q2-demo` 3.20 subset +
  root-dir DLL fallback, and `q2re` Win64 non-regression
  ([record](2026-12-12-q2-classic-demo-test-compatibility.md)). Standalone
  `3.05`–`3.19` retail/shareware binary installers and full retail campaign
  playthroughs remain open.
- **2026-12-12 (fnTech3-aligned input system rework & SDL3 gamepad framework)**:
  Centralized pointer ownership, presentation, overflow-safe pointer projection,
  multi-style mouse acceleration/CPI/view-angle filtering, checked command
  parsing, modifier-pair aggregation, and UTF-8/UTF-16 decoding in
  `inc/client/input_policy.h` / `src/client/input_policy.c`; added reserved
  `cmd_buffer` input headroom (`Cbuf_AddInputText`), per-key binding
  generations, `cl_consoleKeys`, layout-aware `Key_CharEvent`, retail `q2re`
  `default.cfg` controller key aliases, cross-backend SDL3 gamepad support
  (`src/client/gamepad.c`), menu/weapon-wheel gamepad controls, `inputstatus`
  and gated `in_synthesize`, and aligned Win32/SDL3/X11/Wayland backends.
  Verified clean `win64-dev` and `win32-dev` builds (`11/11` Meson tests each,
  `64/64` Python tests) and windowed `q2`/`q2re` probes on `win32wgl` and `sdl`
  ([record](2026-12-12-input-system-rework.md)). Physical controller hardware
  and Linux X11/Wayland runtime verification remain open.
- **2026-12-11 (Game management system, native launcher & Blendo Games support)**:
  Implemented the unified game management system (`inc/common/game_manager.h`,
  `src/common/game_profile.cpp` deterministic marker prober, profile-scoped
  archive/module/config/protocol contracts), built the native SDL3 + Dear ImGui
  `fntech2-launcher` (Steam/GOG/Xbox/local/manual discovery, dark & light
  themes, architecture badges, `launcher_core_tests`), and implemented full
  support for Blendo Games' **Gravity Bone** (`gravitybone`) and **Thirty
  Flights of Loving** (`tfol`) via an isolated KMQuake2 server proxy
  (`src/server/kmq2_proxy/`, 59 `game_import_t` entries, `LARGE_MAP_SIZE`
  `Kmq2_Pmove`), `.pk3` mounting, VFS-backed OGG music + `.roq`/`.cin`
  cinematics, Blendo HUD/menus/effects, and shared KMQuake2 `.script` material
  rendering across both OpenGL and Vulkan. Fixed two upstream `q2repro`
  extended-configstring client crashes (`MAX_MAX_CONFIGSTRINGS`/`MAX_IMAGES_EX`
  sizing and `cl.csr.max_wheelitems` guard). Verified clean `win64-dev` and
  `win32-dev` (`-Dwerror=true`) builds (10/10 Meson tests on each), live
  windowed Gravity Bone on OpenGL and Vulkan (`parlo1`, `hof1`, `b01.roq+hof1`,
  `music/elena.ogg`, `menu_main`, in-session save/load), live 64-bit TFoL
  59-import ABI probe, and `q2`/`q2re` non-regression
  ([record](2026-12-11-game-management-and-blendo-verification.md)).
- **2026-12-11 (`q2re` dynamic lighting & shadowmapping)**: Completed and
  hardened the end-to-end `q2re` dlight/shadowmapping pipeline across BSP
  2-hop `pvs2_matrix` server shadow-caster replication, client shadowlight
  parsing (`CS_SHADOWLIGHTS` bounds + retail `pak0.pak` ranges), torso-mounted
  `EF_FLASHLIGHT` with `owner_weapon_spot` parity, stable-key priority/sticky
  hysteresis dlight allocation, shared 6-plane frustum culling and wide-cone
  (`>= 85°`) cubemap promotion, top-down BSP+PVS shadow traversal, lean
  20-byte Vulkan shadow vertices (`vk_shadow.vert`), Vulkan active-pool fix,
  12-tap IGN PCF/PCSS, and depth-scaled FP16 EVSM variance across OpenGL and
  Vulkan, verified on retail `q2re` (`base1`, `mine1`, `mgu2m2`, `0` Vulkan
  validation VUIDs) with classic `q2` Win32 non-regression
  ([record](2026-12-11-q2re-dlight-shadowmapping.md)).
- **2026-12-11 (Vulkan & OpenGL renderer parity)**: Implemented modular
  in-process `refexport_t` renderer dispatch (`r_renderer` = `opengl` /
  `vulkan`) with dynamic `VK_NO_PROTOTYPES` Vulkan loading on both Windows x64
  and Windows x86, adapted WORR (`cae4f51b`, GPL-2.0-or-later) Vulkan and
  OpenGL parity improvements, added MD3/planar-shadow/cvar-sync/screenshot
  parity, and verified windowed visual parity and zero-leak live GL ↔ VK
  switching across `q2re` (Win64) and classic `q2` (Win32)
  ([record](2026-12-11-vulkan-renderer-parity.md)). Rendering gates for `q2`
  and `q2re` move to `PARTIAL` (audio/input and full-campaign coverage remain
  open).
- **2026-12-11 (Bootstrap)**: Initial fnTech2 `0.1.0` bootstrap from pinned
  `Paril/q2repro` (`d9b75971`) and `res2k/q2proto` (`17cdce41`), adding the
  immutable `com_gameProfile` catalog (`q2`, `q2-demo`, `q2-test`, `q2re`),
  `gameList` command, `homedir` isolation fix, generated docs, and automated
  C/Python tests ([record](2026-12-11-bootstrap-baseline.md)). All profile
  compatibility gates remain `OPEN`.

## Quake (`q1`) gate matrix

| Gate | Required level | Status | Evidence / blockers |
| --- | --- | --- | --- |
| Identity, `id1/` marker probing & startup profile isolation | Unit + Fixture + Live | `PASS` | `q1` profile catalog, aliases, immutability, `id1/pak0.pak` and loose `id1/gfx.wad`+`progs.dat` marker probing, mixed `id1/`+`baseq2/` ambiguity rejection, `fntech2_q1.cfg` isolation, and `fntech2-launcher` Steam App `2310` discovery + emblem verified in `game_profile_tests`, `launcher_core_tests`, and [2026-12-12 Q1 retail support](2026-12-12-q1-retail-support.md). |
| Filesystem, `.pak` & WAD2/BSP29/MDL/SPR assets | Unit + Fixture + Live | `PASS` | Retail `id1`, `hipnotic`, `rogue`, `E:\Games\Quake` `PAK0.PAK`/`PAK1.PAK`, Arcane Dimensions 1.80 (`ad/pak0..2.pak`), 2021 Remaster (`QuakeEX.kpf`, `dopa`, `mg1`), `.pk3`/`.zip`, multi-mod `-game` stacking, and live `game <mod>` switching; `gfx/palette.lmp`, `gfx.wad`, `.lmp`, BSP29/`2PSB`/`BSP2`, `BSPX`, `.lit` & HDR `LIT2`, external `.ent` and `textures/` (`_glow`/`_luma`), `effectinfo.txt`, `localization/loc_english.txt`, MDL `IDPO` v6, Remaster `.md5mesh`/`.md5anim` + `*_XX_00.lmp`, SPR `IDSP` v1, and standalone `maps/b_*.bsp` items verified in `q1_compat_tests`, [2026-12-12 Q1 retail support](2026-12-12-q1-retail-support.md), [2026-12-12 Q1 mega-map & visual parity](2026-12-12-q1-megamap-and-visual-parity.md), and [2026-12-12 Q1 ecosystem](2026-12-12-q1-ecosystem-complete.md). |
| QuakeC v6/v7 VM (`progs.dat` + `csprogs.dat`) & mission packs (`hipnotic`, `rogue`, `dopa`, `mg1`) | Build (x64/x86) + Unit + Live | `PASS` | 64-bit-safe QuakeC v6 and FTE v7 16/32-bit VM (`PR_EXT_QC_32BIT`, extended FTEQCC opcodes, community `DP_*`/`FTE_*`/`KRIMZON_*`/`EXT_BITSHIFT`/sandboxed `FRIK_FILE` builtins, `#232 addstat`, `DP_SV_ROTATINGBMODEL`, $O(\log N)$ `DP_QC_GETSURFACE`, `pr_checkextension = 1`, runaway-loop abort, fixed `72 Hz` physics) plus isolated Client-Side QuakeC (`csprogs.dat` / `EXT_CSQC`) verified on both `win64-dev` and `win32-dev` in `q1_compat_tests` and live against retail `id1`, `hipnotic` (`hip1m1`), `rogue` (`r1m1`), 2021 Remaster `dopa` (`e5m1`) & `mg1` (`start`), and Arcane Dimensions 1.80 (`start`, `ad_sepulcher`, `ad_azad`, `ad_tears` with live AD CSQC HUD and `0` faults) in [2026-12-12 Q1 retail support](2026-12-12-q1-retail-support.md), [2026-12-12 Q1 mega-map & visual parity](2026-12-12-q1-megamap-and-visual-parity.md), [2026-12-12 Q1 QuakeC extensions](2026-12-12-q1-quakec-extensions.md), and [2026-12-12 Q1 ecosystem](2026-12-12-q1-ecosystem-complete.md). |
| Wire protocol (`15`/`666`/`999`) & multiplayer interop | Unit + Live + Interop | `PARTIAL` | NetQuake `15`/`666`/`999` codecs, auto-promoting local `15 → 666 → 999` (RMQ) with chunked signon buffers & `scale`/`weaponalpha`, non-blocking UDP LAN/master `slist` + `Q1_M_JOIN` Server Browser, loopback, `fntech2.ded` ↔ `fntech2` UDP `26000`/`26015`, and bidirectional Protocol `15` live interop with `QuakeSpasm-Spiked` 0.93.2 verified in [2026-12-12 Q1 retail support](2026-12-12-q1-retail-support.md), [2026-12-12 Q1 mega-map & visual parity](2026-12-12-q1-megamap-and-visual-parity.md), and [2026-12-12 Q1 ecosystem](2026-12-12-q1-ecosystem-complete.md). Interactive desktop interop directly against 1997 `Winquake.exe` remains open. |
| Demo playback & recording (`.dem`) | Fixture + Live | `PASS` | Retail `demo1.dem` (`the Necropolis`) on OpenGL & Vulkan, `record` → `stop` → `playdemo` round-trip (`testrec.dem`), and speedrun demo tooling (`demo_setspeed`, `demo_pause`, `demo_seek`, `demo_rewind`, `scr_showtimer`, `scr_showspeed`) verified in [2026-12-12 Q1 retail support](2026-12-12-q1-retail-support.md) and [2026-12-12 Q1 ecosystem](2026-12-12-q1-ecosystem-complete.md). |
| Savegames (`.sav`, `SAVEGAME_VERSION = 5`) & campaign | Live + Interop | `PARTIAL` | Cross-process `save`/`load` round-trip and bidirectional `.sav` exchange with `QuakeSpasm-Spiked` 0.93.2 verified in [2026-12-12 Q1 retail support](2026-12-12-q1-retail-support.md). Full 4-episode + mission-pack playthroughs remain open. |
| Rendering (OpenGL & Vulkan), HUD, menus & audio | Live | `PARTIAL` | Visual OpenGL & Vulkan parity on retail `id1`/`hipnotic`/`rogue`, 2021 Remaster `id1`/`dopa`/`mg1` (with live-toggleable `r_q1_md5` MD5 models + glowmaps), and Arcane Dimensions 1.80 (`start`, `ad_sepulcher`, `ad_azad`, `ad_tears` with CSQC HUD & `effectinfo.txt`), `2x` `gl_overbright`, pixel-art preset, EXP2 fog, 6-face custom skyboxes, liquid alpha, Vulkan Q1 inline-bmodel miptex/glowmap/`SURF_ALPHATEST`, portable `r_dither`/`r_scale`, Mods/Maps/Server Browsers, `scr_sbarstyle 1` widescreen HUD & scaling, live GL ↔ VK ↔ GL switching, VFS/loose OGG music, `leaf_ambients`, underwater EFX, Q1 hull-0 occlusion, `start.azb` BSP acoustic zones, and `cl_subtitles` HUD captions verified on Windows & Linux in [2026-12-12 Q1 retail support](2026-12-12-q1-retail-support.md), [2026-12-12 Q1 mega-map & visual parity](2026-12-12-q1-megamap-and-visual-parity.md), [2026-12-12 Q1 ecosystem](2026-12-12-q1-ecosystem-complete.md), and [2026-12-14 audio gates closure](2026-12-14-audio-gates-closure.md). Physical controller hardware sign-off (`INP-01`) remains open. |

## Quake Rerelease (`q1re`) gate matrix

| Gate | Required level | Status | Evidence / blockers |
| --- | --- | --- | --- |
| Identity, `QuakeEX.kpf` + `id1/` probing & startup profile isolation | Unit + Fixture + Live | `PASS` | Immutable `q1re` profile (`Com_GameIsQ1RE()`, aliases `quake1re`/`q1-rerelease`/`quake-rerelease`, Steam App `2310` `rerelease/`), deterministic `auto` → `q1re` detection separating 2021 Remaster from classic `q1`, `fntech2_q1re.cfg` isolation, and `fntech2-launcher` dual-install discovery verified in `game_profile_tests`, `launcher_core_tests`, [2026-12-12 online services boundary](2026-12-12-online-services-provider-boundary.md), and [2026-12-12 Q1 ecosystem](2026-12-12-q1-ecosystem-complete.md). |
| Filesystem (`QuakeEX.kpf`, `dopa`, `mg1`), localization & MD5 assets | Unit + Fixture + Live | `PASS` | LIFO mounting of `id1/` above `QuakeEX.kpf` (`612` files), `localization/loc_english.txt` (`1,646` `$qc_*` entries + `{0}`..`{7}` expansion), `dopa` (*Dimension of the Past* `e5m1`), `mg1` (*Dimension of the Machine* `start`), Nine Inch Nails `id1/music/track*.ogg` streaming, and `Q1_DecodeLmpSkin` + live-toggleable GPU-skinned `.md5mesh`/`.md5anim` overrides (`r_q1_md5 1|0`) verified on OpenGL & Vulkan in [2026-12-12 Q1 ecosystem](2026-12-12-q1-ecosystem-complete.md). |
| QuakeC VM (`progs.dat`), campaign, saves & `.dem` demos | Build (x64/x86) + Live | `PARTIAL` | Architecture-neutral 64-bit-safe QuakeC VM running retail `id1`/`dopa`/`mg1` and `Q1_SVC_ACHIEVEMENT` (`52`) verified on Win64 & Win32 in [2026-12-12 Q1 ecosystem](2026-12-12-q1-ecosystem-complete.md). Full Remaster campaign playthroughs across `id1`, `dopa`, `mg1`, and official Add-Ons remain open. |
| Rendering (OpenGL & Vulkan MD5 ↔ MDL parity), audio & input | Live | `PARTIAL` | Pixel-verified OpenGL & Vulkan parity and live `r_q1_md5` MD5 ↔ MDL switching (`e1m1`, `dopa` `e5m1`, `mg1` `start`) plus OGG music verified in [2026-12-12 Q1 ecosystem](2026-12-12-q1-ecosystem-complete.md). Subjective physical audio listening and physical controller sign-off remain open. |
| Optional online services boundary | Unit + Live | `PASS` | Clean-room dual-slot C provider ABI, quiet absence loader (`0` console noise, `0` synthesized state), `Q1_NET` relay transport, and `Q1_Online_NotifyAchievement` hooks verified via `online_provider_tests` (Win64, Win32, Linux x64), `5/5` `online_provider_source_tests.py`, live cross-platform `q1re` (`id1`/`dopa`/`mg1`) & classic `q1` non-regression probes, and audited engine-only Windows/Linux release packages in [2026-12-12 online services boundary](2026-12-12-online-services-provider-boundary.md) and [2026-12-15 ONL-02 qualification](2026-12-15-onl02-online-services-qualification.md). |

## Quake II (`q2`) gate matrix

| Gate | Required level | Status | Evidence / blockers |
| --- | --- | --- | --- |
| Identity & startup profile isolation | Unit + Fixture | `PASS` | Catalog selection, aliases, immutability, `gameList`, deterministic `pak0.pak` marker probing, PE/ELF architecture diagnostics, and strict `34`/`35`/`36` protocol isolation verified in [bootstrap](2026-12-11-bootstrap-baseline.md) and [profile isolation & pacing](2026-12-11-profile-isolation-and-core-pacing.md). |
| Filesystem & archive precedence (`.pak`, `.pkz`, mission packs) | Fixture + Live | `PASS` | Retail `baseq2`, `xatrix`, `rogue`, and `ctf` mounting, `.pak` numeric precedence (`pak6 > pak5`), `.pkz > .pak`, opt-in `fs_allow_pk3` (default `0` preserves retail `.pak`/`.pkz` isolation; `1` mounts `.pk3` HD packs cleanly), and corrupt `.pak` rejection verified in [2026-12-12 classic/demo/test](2026-12-12-q2-classic-demo-test-compatibility.md) and [2026-12-14 Q2CL-01..03](2026-12-14-q2cl01-q2cl02-q2cl03-completion.md). |
| Native module ABI (`gamex86.dll`, API v3 / `game3_proxy`) | Build (x86) + Live | `PARTIAL` | Win32 x86 retail `3.20` `baseq2`, `xatrix`, `rogue`, and `ctf` `gamex86.dll` (plus API v1/v2 dispatch, `ReadLevel -> linkentity` crash fix, pre-3.20 root-dir DLL fallback, scoped `basedir` CWD across all classic mods, and `max_edicts` bounds hardening qualifying 25+ classic mods/expansions) verified in [2026-12-12 classic/demo/test](2026-12-12-q2-classic-demo-test-compatibility.md) and [2026-12-14 Q2CL-01..03](2026-12-14-q2cl01-q2cl02-q2cl03-completion.md). Standalone retail `3.05`–`3.19` DLL binaries not locally present. |
| Wire protocol & bidirectional multiplayer interop | Live + Interop | `PASS` | Bidirectional Protocol `34` client/server interop against retail `quake2.exe` + Steam Oct 1998 `gamex86.dll` (plain `challenge <num>` fallback, live chat exchange, 16-bit `qport` server fix) verified in [2026-12-12 classic/demo/test](2026-12-12-q2-classic-demo-test-compatibility.md). |
| Demo playback & recording (`26`–`34`, Q2PRO) | Fixture + Interop | `PASS` | Retail demos across protocols `26` (`baseq2` `demo1`/`demo2`), `32` (`xatrix` `xdemo1`), `33` (`mkuh-dm5tricks`), and `34` (`rogue` `demo1`), `record` → `demo` round-trip, and malformed-demo rejection verified in [2026-12-12 classic/demo/test](2026-12-12-q2-classic-demo-test-compatibility.md). |
| Campaign, savegames & load/save round-trip | Live + Interop | `PARTIAL` | Retail classic savegame codec (`137,216 B` `.sv2`, retail `server.ssv`), exhaustive **109 / 109** retail map sweep (`baseq2` 47, `xatrix` 25, `rogue` 32, `ctf` 5), hub transitions (`base1 -> base2 -> base1`), `idlog.cin+base1`, bidirectional 1998 retail `quake2.exe` ↔ `fnTech2` classic savegame exchange on **both OpenGL and Vulkan** (`0x20000000` DLL base reservation + `-448.76 MiB` `.bss` reduction), and malformed save rejection verified in [2026-12-12 classic/demo/test](2026-12-12-q2-classic-demo-test-compatibility.md), [2026-12-12 `q2re`/`q2` full compatibility](2026-12-12-q2re-and-q2-full-compatibility-verification.md), and [2026-12-14 Q2CL-01..03](2026-12-14-q2cl01-q2cl02-q2cl03-completion.md). Full manual end-to-end retail campaign playthroughs remain open. |
| Rendering, audio, input & UI | Live | `PARTIAL` | Windowed OpenGL & Vulkan parity verified across `baseq2` (`base1`), `xatrix` (`xswamp`), `rogue` (`rmine1`), and `ctf` (`q2ctf1` with green `string2` team menu fix), plus OpenAL Soft spatial DSP (`ALC_SOFT_loopback`), HRTF, EFX reverb, occlusion, `.azb` zones (`base1.azb`), LRU memory trim, DirectSound/SDL3 DMA fallback, and live Windows WASAPI & Linux PulseAudio hotplug verified in [2026-12-11 Vulkan parity](2026-12-11-vulkan-renderer-parity.md), [2026-12-12 classic/demo/test](2026-12-12-q2-classic-demo-test-compatibility.md), and [2026-12-14 audio gates closure](2026-12-14-audio-gates-closure.md) (`AUD-01`–`AUD-04` closed). Full manual campaign rendering and physical controller hardware sign-off (`INP-01`) remain open. |

## Quake II Demo (`q2-demo`) gate matrix

| Gate | Required level | Status | Evidence / blockers |
| --- | --- | --- | --- |
| Identity & startup profile isolation | Unit + Fixture | `PASS` | Profile catalog, explicit `basedir` policy, `auto` demo-subset marker probing (with/without `q2dm1`), and `q2-demo` `mapdb` fallback verified in [bootstrap](2026-12-11-bootstrap-baseline.md), `game_profile_tests`, and [2026-12-12 classic/demo/test](2026-12-12-q2-classic-demo-test-compatibility.md). |
| Demo archives & asset formats | Fixture + Live | `PARTIAL` | 3.20 demo-subset fixture (`base1`–`base3`, `q2dm1`, `demo1.dm2`) and corrupt `.pak` rejection verified in [2026-12-12 classic/demo/test](2026-12-12-q2-classic-demo-test-compatibility.md). Standalone official `3.05`–`3.20` shareware `pak0.pak` installers not locally present. |
| Native demo module ABI (`gamex86.dll`) | Build (x86) + Live | `PARTIAL` | Win32 x86 API v1/v2/v3 dispatch and pre-3.20 root-dir `<basedir>/gamex86.dll` fallback verified on 3.20 demo subset in [2026-12-12 classic/demo/test](2026-12-12-q2-classic-demo-test-compatibility.md). Standalone `3.05`–`3.19` shareware DLL binaries not locally present. |
| Demo protocols (`26`–`34`) & demo playback | Fixture + Live | `PASS` | Protocol `26`–`34` demo context init and mid-demo map-change resets, real retail demos across `26`/`32`/`33`/`34` (including proto `26` `demo1.dm2` 687 frames), and malformed-demo rejection verified in [2026-12-12 classic/demo/test](2026-12-12-q2-classic-demo-test-compatibility.md). |
| Campaign, saves, rendering & audio | Live | `PARTIAL` | Windowed OpenGL & Vulkan (`base1`/`base2`), cross-process classic save/load, and OpenAL Soft init verified on 3.20 demo subset in [2026-12-12 classic/demo/test](2026-12-12-q2-classic-demo-test-compatibility.md). End-to-end playthrough on standalone shareware installers remains open. |

## Quake II Test (`q2-test`) gate matrix

| Gate | Required level | Status | Evidence / blockers |
| --- | --- | --- | --- |
| Identity & startup profile isolation | Unit + Fixture | `PASS` | Profile catalog, deterministic `demo1..3.bsp` `pak0.pak` marker probing on `E:\Games\Q2TEST`, `com_gameProfile auto`, and protocol/ABI isolation verified in [bootstrap](2026-12-11-bootstrap-baseline.md), [profile isolation & pacing](2026-12-11-profile-isolation-and-core-pacing.md), and [2026-12-12 classic/demo/test](2026-12-12-q2-classic-demo-test-compatibility.md). |
| Pre-release contract audit (`q2test.exe`, `gamex86.dll`, `pak0.pak`) | Source + Fixture | `PASS` | Black-box measurements of October 1997 `E:\Games\Q2TEST` frozen in `inc/shared/q2test_game.h` (42-slot `game_import_t`, 20-field `game_export_t`, `80 B` `entity_state_t`, `168 B` `player_state_t`, `24 B` `usercmd_t`, `256 B` `edict_t`, merged `FL_*`/`SVF_*` `svflags`, `Q2T_TE_SPLASH = 22`, Protocol `25` wire format, `1440 B` `save0/server.ssv`) and covered by `q2_classic_compat_tests` ([record](2026-12-12-q2-classic-demo-test-compatibility.md)). |
| Native module boundary & single-player runtime | Build (x86) + Live | `PASS` | Win32 x86 `q2test_proxy` loading real October 1997 `E:\Games\Q2TEST\gamex86.dll`, playing `demo1`–`demo3` (client & `fntech2.ded`), weapons/inventory, cross-process classic `save`/`load`, and direct loading of Oct 1997 `save0` verified in [2026-12-12 classic/demo/test](2026-12-12-q2-classic-demo-test-compatibility.md). |
| Rendering, audio, input & demos | Live | `PASS` | Windowed OpenGL (`demo1`–`demo3`, zero visible orange `Trigger` brushes) and native Vulkan (`demo1`) screenshots, OpenAL Soft WASAPI audio init, and 582-frame Protocol `25` `demos/demo1.dm2` playback verified in [2026-12-12 classic/demo/test](2026-12-12-q2-classic-demo-test-compatibility.md) (networking was disabled in retail `q2test`). |

## Quake II Rerelease (`q2re`) gate matrix

| Gate | Required level | Status | Evidence / blockers |
| --- | --- | --- | --- |
| Identity & startup profile isolation | Unit + Fixture | `PASS` | Profile catalog, `com_rerelease` bridge, `homedir` isolation, `Q2Game.kpf` + `pak0.pak` marker probing on retail Steam install, PE/ELF diagnostics, and `1038`/`2022`/`2023` protocol isolation verified in [bootstrap](2026-12-11-bootstrap-baseline.md) and [profile isolation & pacing](2026-12-11-profile-isolation-and-core-pacing.md). |
| Filesystem, `Q2Game.kpf`, `mapdb.json` & `.nav` | Fixture + Live | `PASS` | Retail Steam `Q2Game.kpf` (`534` files) + `pak0.pak` (`14,663` files, `222` BSPs including `12` `QBSP` up to `35.6 MB`, `179` `BSPX`, `174` `.nav`), `2,308` localization strings, `mapdb.json` (`5` episodes / `258` maps), natural-sorted `pak10.pak > pak2.pak` precedence, and corrupt `.pak`/`.pkz` rejection verified in [2026-12-12 `q2re`/`q2` full compatibility](2026-12-12-q2re-and-q2-full-compatibility-verification.md) alongside Steam/GOG/Xbox probing in `game_profile_tests` and `launcher_core_tests`. |
| Native module ABI (`game_x64.dll` `GetGameAPI` + `GetCGameAPI`) | Build (x64) + Live | `PASS` | Stock retail Nightdive `game_x64.dll` (`6,896,128 B`, `sha256=EC0C576BFC3AB070...`) `GetGameAPI` + `GetCGameAPI` lifecycle (`CG_InitSession`/`CG_ShutdownSession`, `CG_CL_InAutoDemoLoop`, KFont `scale` fix, zero unload leaks) and clean x86-as-x64 architecture mismatch rejection verified in [2026-12-12 `q2re`/`q2` full compatibility](2026-12-12-q2re-and-q2-full-compatibility-verification.md). |
| Wire protocol & bidirectional KEX / Q2REPRO interop | Live + Interop | `PASS` | `fntech2.exe` ↔ `fntech2.ded.exe` Protocol `1038` MP (`q2dm1`), bidirectional Protocol `1038` interop against upstream `Q2REPRO` (`r1~c8ab33b`) in both directions, and `.mvd2` (`PROTOCOL_VERSION_MVD_RERELEASE = 3038`) record/playback verified in [2026-12-12 `q2re`/`q2` full compatibility](2026-12-12-q2re-and-q2-full-compatibility-verification.md). Accepted non-goal (`AGENTS.md` invariants 10 & 12): retail `quake2ex_steam.exe` multiplayer uses proprietary PlayFab Party / Steam Networking Sockets rather than raw UDP Q2 netchan. |
| Demo playback & recording (`2022`, `2023`, `1038`) | Fixture + Interop | `PASS` | Retail KEX `2022` (`demo1`, `xdemo1`, `rdemo1`) & retail KEX `2023` MP (`dm1.dm2`, zero errors after `features.playerstate_clientnum` fix) interactive scrubbing, live `record` → `demo` → `seek 50%` round-trips for both KEX `2023` (`7,961 B`) and Q2REPRO `1038` (`7,242 B`), `.mvd2` (`13,222 B`), and corrupt `.dm2` rejection verified (resolving `#22`) in [2026-12-12 `q2re`/`q2` full compatibility](2026-12-12-q2re-and-q2-full-compatibility-verification.md). |
| Campaign, expansions, savegames & weapon wheel | Live | `PASS` | All 5 retail campaigns (Base `base1`, *The Reckoning* `xswamp`, *Ground Zero* `rmine1`, *Call of the Machine* `mguhub`/`mgu1m1`/`mgu4m2` `35.6 MB` `QBSP`, *Quake II 64* `q64/outpost`), 20-weapon radial weapon wheel + DOF bokeh on Vulkan & OpenGL, cross-process `SSV2` savegame (`VK -> GL -> VK`), and corrupt save rejection verified in [2026-12-12 `q2re`/`q2` full compatibility](2026-12-12-q2re-and-q2-full-compatibility-verification.md). |
| Rendering (MD5, KFont, per-pixel lighting), audio & input | Live | `PARTIAL` | Windowed OpenGL vs. Vulkan visual parity across all 5 campaigns, `QBSP`/`BSPX`, weapon wheel DOF, Video Setup, live GL ↔ VK switching, MD5, KFont scaling, bloom, celshading sync, dynamic lighting & shadowmapping (`0` Vulkan VUIDs), plus OpenAL Soft spatial DSP (`ALC_SOFT_loopback`), HRTF, EFX reverb, occlusion, air absorption, Doppler, speaker modes, `.azb` zones, async OGG streaming, LRU memory trim, Classic/Modern HUD subtitles, DirectSound/SDL3 DMA fallback, and live Windows WASAPI & Linux PulseAudio hotplug verified in [2026-12-11 Vulkan parity](2026-12-11-vulkan-renderer-parity.md), [2026-12-11 q2re shadowmapping](2026-12-11-q2re-dlight-shadowmapping.md), [2026-12-12 `q2re`/`q2` full compatibility](2026-12-12-q2re-and-q2-full-compatibility-verification.md), and [2026-12-14 audio gates closure](2026-12-14-audio-gates-closure.md) (`AUD-01`–`AUD-04` closed). Physical controller hardware sign-off (`INP-01`) remains open. |
| Optional online services (Steam / PlayFab) | Unit + Live | `PASS` | Clean-room dual-slot C provider ABI, quiet absence loader (`0` console noise, `0` synthesized state), `NA_RELAY`, `Q2P_SVC_ACHIEVEMENT`, verified `social_id`/`lobby_usernum`, and `PF_ReportMatchDetails_Multicast` verified via dynamic fake-provider tests (Win64, Win32, Linux x64), `5/5` `online_provider_source_tests.py`, live Win64 GL/VK + Win32/Linux quiet-boundary probes, classic `q2` non-regression, and audited engine-only release packages in [2026-12-12 online services boundary](2026-12-12-online-services-provider-boundary.md) and [2026-12-15 ONL-02 qualification](2026-12-15-onl02-online-services-qualification.md). |

## KMQuake2 / Lazarus (`kmq2`) gate matrix

| Gate | Required level | Status | Evidence / blockers |
| --- | --- | --- | --- |
| Identity, startup profile isolation & launcher companion discovery | Unit + Fixture + Live | `PASS` | Immutable `kmq2` profile (`kmquake2`/`lazarus`/`kmq2-lazarus`), `fntech2_kmq2.cfg` isolation, zero collision with `q2`/`q2re` `auto` detection, and `fntech2-launcher` companion card discovery verified in `game_profile_tests`, `launcher_core_tests`, `q2_defacto_gates_tests.py`, and [2026-12-14 Q2CL-01..03](2026-12-14-q2cl01-q2cl02-q2cl03-completion.md). |
| Filesystem (`.pk3`/`.pkz`/`.pak`, `basegame`..`basegame3`), `.arena` & `levelshots/` | Unit + Fixture + Live | `PASS` | Native `.pk3` mounting (`LostWorld_kmq2 version.pk3`, `kmq2_pak01.pk3`), multi-mod `basegame`/`basegame2`/`basegame3` search paths, `scripts/*.arena` metadata parsing (`core_features_tests`), and `levelshots/<map>.{png,jpg,tga,pcx}` previews in Classic (`maps`, `startserver`) & Modern RmlUi (`campaigns`, `startserver`) verified on OpenGL & Vulkan in [2026-12-14 Q2CL-01..03](2026-12-14-q2cl01-q2cl02-q2cl03-completion.md). |
| Native module ABI (`kmq2gamex64.dll` / `kmq2gamex86.dll` via generalized `kmq2_proxy`) | Build (x64/x86) + Unit + Live | `PASS` | Standard 100-byte `kmq2_std_entity_state_t`, extended limits (`8192` edicts/models, `2048` images, `+/-32768` coords), custom TEs, `svc_fog`/`svc_sky`, loop attenuation, high stats, HUD conditionals, and `SAVEGAME_USE_FUNCTION_TABLE` verified via `kmq2_abi_tests` (`win64-dev` & `win32-dev`) and `11 / 11` real Win64 & Win32 KMQuake2/Lazarus DLLs (`baseq2`, `missionpack`, `zaero`, `rogue`, `awaken2`, `3zb2`, `xatrix`) in [2026-12-14 Q2CL-01..03](2026-12-14-q2cl01-q2cl02-q2cl03-completion.md). |
| Savegames (bounds-checked zlib `.savz`) & cross-process round-trip | Unit + Live | `PASS` | `src/server/save_kmq2.c` + `OpenCompressedFile` zip-bomb/traversal checks verified in `kmq2_abi_tests` and live cross-process `VK save -> fresh GL load` on both Win64 (`47,300 B`, `base1.sav` + `base1.sv2`) and Win32 (`44,474 B`, `base1.sav` + `base1.sv2`) in [2026-12-14 Q2CL-01..03](2026-12-14-q2cl01-q2cl02-q2cl03-completion.md). |
| Rendering (OpenGL & Vulkan world/model `.script` shader parity), UI & campaigns | Live | `PARTIAL` | Pixel-verified OpenGL & Vulkan symmetry on real `.pk3` map `q2_q3dm13` and world + model `.script` showcase (`animmap`, `scroll`, `turb`/`warp`, `rotate`/`scale`/`stretch`, spherical `envmap`, animated `glow`, `detail` mod2x, `alphatest`, `twosided`, `noshadow`, lightmapped translucent glass, planar `mirror`/`func_reflect`, glowing `kmq2_pak01.pk3` blaster) plus Classic/RmlUi levelshot previews verified in [2026-12-14 Q2CL-01..03](2026-12-14-q2cl01-q2cl02-q2cl03-completion.md). Full multi-campaign playthroughs and physical audio/controller sign-off remain open. |

## Gravity Bone (`gravitybone`) gate matrix

| Gate | Required level | Status | Evidence / blockers |
| --- | --- | --- | --- |
| Identity, marker probing & startup profile isolation | Unit + Fixture + Live | `PASS` | Deterministic `pak0.pk3` marker probing, `com_gameProfile=gravitybone`/auto selection, `single_player_only` enforcement, and `fntech2-launcher` Steam discovery verified in [2026-12-11 Blendo verification](2026-12-11-game-management-and-blendo-verification.md). |
| Filesystem & `.pk3` archive precedence | Fixture + Live | `PASS` | Retail `baseq2/pak0.pk3` (544 files), `default.cfg`, `maps.lst`, VFS music (`music/elena.ogg`), and VFS cinematics (`video/b01.roq`) mounted and verified read-only. |
| Native module ABI (`kmq2gamex86.dll`, 47 imports, `LARGE_MAP_SIZE`) | Build (x86) + Unit + Live | `PASS` | `kmq2_abi_tests` (`win32-dev` & `win64-dev`, including `KMQ2_SVF_ENGINE_MASK`, `KMQ2_EV_*`, `KMQ2_MZ_*`, and `KMQ2_RDF_BLOOM` isolation) + retail `kmq2gamex86.dll` live execution across headless `fntech2.ded.exe` and windowed `fntech2.exe` (`parlo1`, `hof1`, `b01.roq+hof1`) ([2026-12-13 record](2026-12-13-gravitybone-entities-and-effects.md)). |
| Savegames & load/save round-trip | Unit + Live | `PARTIAL` | [Win32 x86 reload tests](2026-12-17-gravitybone-save-relocation.md) reproduced an execute fault at the saved `target_effect.play` address and verified the fix with different DLL addresses. Vulkan repeated 13 loads of manual and quick saves. Fresh processes loaded `parlo1` on both renderers and `hof1` from OpenGL on Vulkan. Full campaign progression through saved checkpoints remains open. |
| Rendering (OpenGL & Vulkan `.script` materials), entities, effects, HUD, menus, cinematics & audio | Live | `PARTIAL` | [Retail lighting comparisons](2026-12-18-blendo-lighting.md) cover both missions, first-person items and two window shapes on Windows x86. OpenGL and Vulkan visual parity verified across `parlo1` and `hof1` (`TE_EXPLOSION1_NP` waterfall, `EF_GRENADE` airplane contrails, `TE_FREONHIT` frost decals, `win_32x64` scrolling rain + spherical `envmap`, chrome doorknobs, `RF_MIRRORMODEL`, zero-size `.sp2` elision, `r_explod_1..7` explosions, `TE_STEAM`/lava/glass/blood/bullet effects, `EV_*` event audio, `menu_main`, `b01.roq+hof1`, SLR camera viewfinder, `STAT_HINTTITLE`, `STAT_WEAPBOX`, `ch1.tga` crosshair, vignette, and VFS `music/elena.ogg`) ([2026-12-13 record](2026-12-13-gravitybone-entities-and-effects.md)). Full manual end-to-end playthrough & subjective audio balance check remain open. |

## Thirty Flights of Loving (`tfol`) gate matrix

| Gate | Required level | Status | Evidence / blockers |
| --- | --- | --- | --- |
| Identity, marker probing & startup profile isolation | Unit + Fixture | `PASS` | Deterministic TFoL `.pk3` exclusive-marker probing (`music/barsong.ogg`, `models/objects/commentary/tris.md2`, etc.), `com_gameProfile=auto` selection, `fntech2_tfol.cfg` isolation, and launcher Steam App `214700` discovery verified in `game_profile_tests`, `launcher_core_tests`, and live 64-bit probe. |
| Filesystem & `.pk3` archive precedence | Unit + Fixture | `PARTIAL` | `.pk3` VFS reading, `ListPak`, `LoadFile`, `OpenFile`, `FRead`/`FWrite`, `FSeek(CUR/SET/END)`, and `FTell` verified via live 64-bit probe; [Steam x86 client](2026-12-18-tfol-menus-and-reloads.md) read the mounted title art and maps from the supplied installation. Other releases and complete archive precedence remain open. |
| Native module ABI (`kmq2gamex86.dll` / `kmq2gamex64.{dll,so}`, 59 imports) | Build (x86/x64) + Unit + Live | `PARTIAL` | `kmq2_abi_tests` + live Win64 `fntech2.ded.exe` execution against a 59-import `kmq2gamex64.dll` compiled directly against upstream GPL TFoL headers (`commentary 1`, `cvar_t` tail, `LARGE_MAP_SIZE` + 4× fly `Pmove`, `svc_fog`, custom TEs). [Steam x86 client](2026-12-18-tfol-menus-and-reloads.md) loaded the shipped `kmq2gamex86.dll` on both renderers. No matching retail x64 module in this installation. |
| Campaign, commentary mode, rendering, cinematics, audio & saves | Unit + Live | `PARTIAL` | [OpenGL and Vulkan captures](2026-12-18-blendo-lighting.md) cover lighting, first-person models and the bundled club sky on Windows x86. [Steam x86](2026-12-18-tfol-menus-and-reloads.md) covered Classic and Modern, the console, `bar1`, `lob1`, bundled `parlo1`, commentary on/off and 12 reloads per renderer. Full campaign, event and cinematic coverage, audio, hands-on input and retail save exchange remain open. |

## AQtion (`aqtion`) gate matrix

| Gate | Required level | Status | Evidence / blockers |
| --- | --- | --- | --- |
| Identity, `action/` marker probing & startup profile isolation | Unit + Fixture + Live | `PASS` | `aqtion` profile catalog, `action/` loose & `.pak`/`.pkz` probing without colliding with classic Q2+`action/` installs, `fntech2_aqtion.cfg` isolation, `fntech2-launcher` Steam App `1978800` discovery & emblem verified in `game_profile_tests`, `launcher_core_tests`, and [2026-12-12 AQtion support](2026-12-12-aqtion-support.md). |
| Standalone `action/` filesystem & archive precedence (`.pak`, `.pkz`) | Fixture + Live | `PASS` | `FS_BaseGame()` / `FS_ServerGameDir()` mounting standalone `action/` (zero `baseq2/` folder), `pak0.pak`/`pak1.pak`/`aq2rtx.pkz`, and dynamic `maps/*.bsp` `mapdb` fallback verified on Win64 & Win32 in [2026-12-12 AQtion support](2026-12-12-aqtion-support.md). |
| Native module ABI (`gamex86_64.dll` / `gamex86.dll` via `game3_proxy`) | Build (x64/x86) + Live | `PASS` | Real compiled GPL `aq2-tng` v2.81 `gamex86_64.dll` (Win64), `action/win64/gamex86_64.dll`, and `gamex86.dll` (Win32) executed cleanly with `GMF_CLIENTNUM`, `10 Hz` default `sv_fps`, and scoped `basedir` CWD for `action/action.ini` in [2026-12-12 AQtion support](2026-12-12-aqtion-support.md). |
| Wire protocol (`36` Q2PRO / `35` / `34`) & multiplayer interop | Live + Interop | `PARTIAL` | Live Win64 dedicated server (`UDP 27996`, `gamedir = action`, Protocol `36`) ↔ Win64 client connection, live chat, and zero redundant `FS_Restart` verified in [2026-12-12 AQtion support](2026-12-12-aqtion-support.md). Public Steam AQtion server interop remains open. |
| Rendering, HUD, menus & audio | Live | `PARTIAL` | Win64 & Win32 OpenGL (`base1`, `q2dm1`, AQ2-TNG v2.81 Team Selection Menu, `aq2rtx.pkz` MD3 viewmodels, AQ2 HUD, OpenAL Soft WASAPI) verified in [2026-12-12 AQtion support](2026-12-12-aqtion-support.md). Official Steam AQtion asset pack and Vulkan screenshot verification remain open. |

## D-Day: Normandy (`dday`) gate matrix

| Gate | Required level | Status | Evidence / blockers |
| --- | --- | --- | --- |
| Identity, `dday/` marker probing & startup profile isolation | Unit + Fixture + Live | `PASS` | `dday` profile catalog, `dday/` loose & `.pak`/`.pkz` probing without colliding with classic Q2+`dday/` installs, `action/`+`dday/` ambiguity rejection, `fntech2_dday.cfg` isolation, and `fntech2-launcher` local discovery & WWII star emblem verified in `game_profile_tests`, `launcher_core_tests`, and [2026-12-12 D-Day support](2026-12-12-dday-support.md). |
| Standalone `dday/` filesystem & archive precedence (`.pak`, `.pkz`) | Fixture + Live | `PASS` | `FS_BaseGame()` / `FS_ServerGameDir()` mounting standalone `dday/` (zero `baseq2/` folder), `.pak`/`.pkz` admission, corrupt `.pak` rejection, and dynamic `maps/*.bsp` `mapdb` fallback verified on Win64 & Win32 in [2026-12-12 D-Day support](2026-12-12-dday-support.md). |
| Native module ABI (`gamex86_64.dll` / `.real.dll` / `gamex86.dll` via `game3_proxy`) | Build (x64/x86) + Live | `PASS` | Real compiled GPL `InFerYes/dday` `gamex86_64.dll` (Win64), `gamex86_64.real.dll` fallback, and `gamex86.dll` (Win32) executed cleanly with `10 Hz` default `sv_fps` and scoped `basedir` CWD (`dday/ents/*.ent`, `dday/motd.txt`) in [2026-12-12 D-Day support](2026-12-12-dday-support.md). |
| Wire protocol (`36` Q2PRO / `35` / `34`) & multiplayer interop | Live + Interop | `PARTIAL` | Live Win64 dedicated server (`UDP 27988`, `gamedir = dday`, Protocol `36`) ↔ Win64 client connection, Axis Infantry join, live chat, and `0` redundant `FS_Restart` verified in [2026-12-12 D-Day support](2026-12-12-dday-support.md). Public D-Day server interop remains open. |
| Rendering (OpenGL & Vulkan), HUD, menus & audio | Live | `PARTIAL` | Win64 OpenGL & native Vulkan parity (`q2dm1`, `D-DAY: NORMANDY` Team & Class menus, `dday/motd.txt`, live HUD), Win32 OpenGL (`base1` + `bots 2`), and OpenAL Soft WASAPI verified in [2026-12-12 D-Day support](2026-12-12-dday-support.md). Full upstream standalone `DDaynormandyFPS` WWII asset pack verification remains open. |

## Digital Paint: Paintball 2 (`paintball2`) gate matrix

| Gate | Required level | Status | Evidence / blockers |
| --- | --- | --- | --- |
| Identity, `pball/` marker probing & startup profile isolation | Unit + Fixture + Live | `PASS` | `paintball2` profile catalog, loose & `.pak`/`.pkz` `pball/` probing without colliding with classic Q2+`pball/` installs, mixed standalone ambiguity rejection, `fntech2_paintball2.cfg` isolation, and `fntech2-launcher` discovery & emblem verified in `game_profile_tests`, `launcher_core_tests`, and [2026-12-12 Paintball 2 support](2026-12-12-paintball2-support.md). |
| Standalone `pball/` filesystem, `hr4/` textures & SKM1+SKP assets | Unit + Fixture + Live | `PASS` | `configs/default.cfg`, dynamic `maps/*.bsp` `mapdb` fallback, bounds-checked SKM1+SKP baker (`skm_tests` including truncated/cyclic/bad-magic rejection), `pb2{r,b,p,y}.skin`, `.skinlist`, and `hr4/` 4× logical dimension scaling verified on official Build 48 `E:\Games\Paintball2` in [2026-12-12 Paintball 2 support](2026-12-12-paintball2-support.md). |
| Native module ABI (`pball\gamex86.dll` + `dp_botlib.dll` via `game3_proxy`) | Build (x86) + Live | `PASS` | Official Build 48 32-bit x86 `gamex86.dll` + `dp_botlib.dll` (`54` CMDlist entries, `13` rotation maps, `.ent` overrides, scoped `basedir` CWD, `10 Hz` default `sv_fps`, `build=48`) verified across a 6-map dedicated sweep and live play with `DPBot01..04` in [2026-12-12 Paintball 2 support](2026-12-12-paintball2-support.md). |
| Wire protocol (`34` PB2 extensions) & retail multiplayer interop | Live + Interop | `PARTIAL` | Interop Direction A (fnTech2 Win32 Vulkan → retail `paintball2.exe` Build 48 dedicated server on UDP `27922`, Protocol `34`, `0` spurious downloads) and `fntech2.exe` ↔ `fntech2.ded.exe` UDP `27923` Protocol `34` verified in [2026-12-12 Paintball 2 support](2026-12-12-paintball2-support.md). Interop Direction B (retail graphical `paintball2.exe` client → `fntech2.ded`) blocked on this host inside retail `ref_pbgl.dll` startup. |
| Demo playback & recording (`.dm2`, Protocol `34`) | Fixture + Live | `PASS` | Protocol `34` `record` → `stop` → `demo` round-trip (`8,727 B` `pb2_test.dm2`) verified on `arenaball` in [2026-12-12 Paintball 2 support](2026-12-12-paintball2-support.md). |
| Rendering (OpenGL & Vulkan SKM/skybox parity), HUD, menus & audio | Live | `PARTIAL` | OpenGL & native Vulkan visual parity (`arenaball`, `castle1`, `pb2dm1`, `1024×1024` `env/hr4/*.jpg` skyboxes with `CS_SKY` fog-suffix stripping and Vulkan `SURF_SKY \| SURF_NODRAW` portal fix, 7-mesh SKM1+SKP team players & weapons, native Paintball 2 HUD, OpenAL Soft WASAPI) verified in [2026-12-12 Paintball 2 support](2026-12-12-paintball2-support.md). Custom Paintball 2 `.txt` menus, scoreboard/vote UI, 3D world flag indicators, `char_colors.tga` colored text, and `CS_SKY` fog activation remain open. |

## Kingpin: Life of Crime (`kingpin`) gate matrix

| Gate | Required level | Status | Evidence / blockers |
| --- | --- | --- | --- |
| Identity, `main/` marker probing & startup profile isolation | Unit + Fixture + Live | `PASS` | `kingpin` profile catalog (`kp`/`kpin`/`kingpin-life-of-crime`), standalone `main/` archive/loose marker probing without colliding with other profiles, mixed-root ambiguity rejection, Steam App `38430` / GOG / Interplay discovery, `fntech2_kingpin.cfg` isolation, and `fntech2-launcher` discovery & crown emblem verified in `game_profile_tests`, `launcher_core_tests`, and [2026-12-13 Kingpin support](2026-12-13-kingpin-support.md). |
| Standalone `main/` filesystem, MDX (`IDPX` v4) & embedded-palette PCX/TGA assets | Unit + Fixture + Live | `PASS` | Bounds-checked `IDPX` v4 multi-subobject MDX baker + bbox loader (`kingpin_compat_tests` including 10 malformed/fuzz rejections), `main/Pak0.pak` mounting, `.tga` wall/HUD/actor skins with family/`_001.tga` fallbacks, embedded-palette Kingpin `.pcx` decoding (Pawn-O-Matic panels, props, pickups), and conflict-free `SURF_ALPHA` → `SURF_ALPHATEST` `draw_flags` verified across OpenGL and Vulkan in [2026-12-13 Kingpin support](2026-12-13-kingpin-support.md). |
| Native module ABI (`main\gamex86.dll` via isolated `kingpin_proxy`) | Build (x86) + Live | `PARTIAL` | Official 1999 Kingpin Demo Win32 x86 `main\gamex86.dll` verified live across all 7 demo maps (`sr1`, `sr2`, `sr3`, `bar_sr`, `pawn_sr`, `sewer`, `bike`) with automatic Demo ABI detection (48-slot import / 88-byte export / 844-byte `entity_state_t` / 1020-byte `edict_t`, `+128` `MAX_SOUNDS=256` configstring normalization, `TE_*` normalization, `"."` shadow `basedir` stack-overflow protection, `Kingpin_Pmove`, `SV_SkinIndex`, `MDX_GetObjectBounds`) in [2026-12-13 Kingpin support](2026-12-13-kingpin-support.md). Retail `v1.00`–`v1.21` 49-slot / 1028-byte ABI structures are pinned by `_Static_assert`s and unit-tested; live verification against a user-supplied full retail `v1.00`–`v1.21` `gamex86.dll` remains open. |
| Protocol `31`/`32` wire codec, UDP `31510` & retail interop | Unit + Live + Interop | `PARTIAL` | Clean-room Protocol `31`/`32` codec (`q2proto/` upstream-clean) verified in `kingpin_compat_tests` (round-trips + truncated-input checks) and live UDP `31510` `fntech2.exe` ↔ `fntech2.ded.exe` gameplay on `pawn_sr` (with Kingpin `.tga`/`KP_CS_SKY` download checks) in [2026-12-13 Kingpin support](2026-12-13-kingpin-support.md). Bidirectional interop with retail `kingpin.exe` remains open awaiting a full retail install. |
| Savegames (Base85 bridged `game.ssv`/`<map>.sav`) & Protocol `31` `.dm2` demos | Fixture + Live | `PASS` | Cross-process `save kptest` → fresh process `load kptest` on `sewer` (restoring `375` cash, Colt pistol 4-part viewmodel, `100` health, `10`/`40` ammo) and Protocol `31` `record` → `stop` → `demo` playback (`6,139 B` `kpdemo_test.dm2` on `pawn_sr`) verified live in [2026-12-13 Kingpin support](2026-12-13-kingpin-support.md). |
| Rendering (OpenGL & Vulkan parity), HUD, audio & full retail campaign | Live | `PARTIAL` | Pixel-accurate OpenGL & native Vulkan visual parity (`pawn_sr`, `sr1`, `sewer`, `bar_sr`, `sr2`, `bike`), multi-part MDX NPCs + skins, 4-part MDX viewmodels, Pawn-O-Matic panels, Kingpin HUD (silhouette, health, ammo/clip, cash, pickups), and OpenAL Soft WASAPI with `voice_pitch` + sexed sounds verified on the 1999 Kingpin Demo in [2026-12-13 Kingpin support](2026-12-13-kingpin-support.md). Full retail campaign playthroughs (Radio City, Shipyards, Steeltown, Poisonville, etc.), retail 3-zone heavy armor HUD live capture, and physical audio/input playtesting remain open. |

## SiN (`sin`) gate matrix

| Gate | Required level | Status | Evidence / blockers |
| --- | --- | --- | --- |
| Identity, `base/` marker probing & startup profile isolation | Unit + Fixture + Live | `PASS` | `sin` profile catalog, aliases, immutability, `SPAK`/`SRPK`/`RBSP`/`SDEF` marker probing, `com_gameProfile auto` on `SiN Reloaded Demo`, `fntech2_sin.cfg` isolation, `2015`/`ctf` mod discovery, and `fntech2-launcher` Steam App `1313` discovery + emblem verified in `game_profile_tests`, `launcher_core_tests`, and [2026-12-13 SiN support](2026-12-13-sin-support.md). |
| Filesystem, `.sin` (`SPAK`/`SRPK`), `RBSP` v1, `.swl`, `SDEF`/`SBM`/`SAM`, `SPRT` & `.mus` assets | Unit + Fixture + Live | `PARTIAL` | `SPAK` & `SRPK` bounds-checked parsers (`sin_compat_tests`, corrupt/truncated rejection), real `SRPK` `pak0.sin` (`3,954` files), real `RBSP` v1 (`silo` `8,018` surfaces, `museum` `3,520` surfaces, `BSPX` `DECOUPLED_LM`/`FACENORMALS`), `.swl` 256-slot magenta color-key transparency, multi-frame `SDEF`+`SBM`+`SAM` animation (`fh_ofs + ofs_verts`), `SPRT`, and `.mus` (`silonorm.wav`) verified in [2026-12-13 SiN support](2026-12-13-sin-support.md). Live probe against a retail 1998/Gold `SPAK` `pak0.sin` and *Wages of Sin* (`2015/`) archive remains open. |
| Native module ABI (`gamex86.dll` `GetGameApi` v13/v14, 90 imports, `sin_proxy`) | Build (x86/x64) + Unit + Live | `PARTIAL` | Frozen 90-slot `sin_game_import_t` (`_Static_assert`) and 29-field `sin_game_export_t`, `Sin_Pmove`, Möller–Trumbore `fulltrace` (`fulltrace=1`), `CreateSurfaces`/`Surf_*`, `CalcCRC` (`0x29B1`), `SoundLength`, bones/aliases, and `base/gamex86.dll` + root-dir fallback verified on both `win64-dev` and `win32-dev` via `sin_compat_tests` and clean-room v14 probe DLL (`sin_probe_game`) in [2026-12-13 SiN support](2026-12-13-sin-support.md). Live execution with retail 1998 *SiN* / *SiN Gold* 32-bit `gamex86.dll` remains open. |
| Wire protocol (`1038` / retail `41`), demos (`.dm2` `3436`) & savegames | Fixture + Live + Interop | `PARTIAL` | Protocol `1038` local client/server, `.dm2` (`3436`) record → playback round-trip (`sinmuseum.dm2`, `sindemo.dm2`), and ASCII85/JSON `save`/`load` round-trip (`WriteGame`/`WriteLevel`/`ReadGame`/`ReadLevel`) verified in [2026-12-13 SiN support](2026-12-13-sin-support.md). Retail SiN Protocol `41` wire interop and retail `.ssv`/`.sav` exchange with `sin.exe` remain open. |
| Rendering (OpenGL & Vulkan), HUD, menus & audio | Live | `PARTIAL` | Pixel-verified OpenGL & native Vulkan parity on real SiN `silo` and `museum` (world `.swl` + `DECOUPLED_LM`, razor-wire alpha cutouts, skyboxes, multi-frame animated `tech_guard_museum.def` & `grunt_ass.def`, `view_asrifle.def`, live GL -> VK switching on Win64 & Win32, SiN HUD with `p_health_50`/`a_vest`/`anum_*`/`exitsign_*`/H-B-L armor zones, and OpenAL Soft `.mus` audio) verified in [2026-12-13 SiN support](2026-12-13-sin-support.md). Retail 1998/Gold campaign playthrough, interactive 3D computer consoles (`SIN_SVC_CONSOLE_COMMAND`), and physical audio/controller sign-off remain open. |

## Heretic II (`heretic2`) gate matrix

| Gate | Required level | Status | Evidence / blockers |
| --- | --- | --- | --- |
| Identity, `base/Htic2-*.pak` probing & startup profile isolation | Unit + Fixture + Live | `PASS` | `heretic2` profile catalog, aliases (`htic2`, `heretic-ii`, `heretic-2`, `hereticii`), immutability, `base/Htic2-0.pak` marker probing (`com_gameProfile auto`), `fntech2_heretic2.cfg` isolation, 41-map fallback `mapdb`, and `fntech2-launcher` discovery + emblem + unified Win32 auto-dispatch verified in `game_profile_tests`, `launcher_core_tests`, and [2026-12-13 Heretic II support](2026-12-13-heretic2-support.md). |
| Filesystem, `Htic2-*.pak` precedence & `.m8`/`.m32`/`.fm`/`.fnt`/`.bk`/`.smk` assets | Unit + Fixture + Live | `PASS` | `Htic2-1.pak > Htic2-0.pak` (`4,290` files), bounds-checked `.m8`, `.m32`, 16-node `.fm` Flex Models, `.sp2`, `.fnt`, `.bk`, `pics/Skies/<sky>*.m8`, `H2_NormalizeSurfFlags` parity across OpenGL & Vulkan, `CS_MODELS`/`CS_SOUNDS` token decompression, `gamemsg.txt`/`levelmsg.txt`, FFmpeg `.smk` video/audio (`Bumper.smk`), and 14-track `Music/track%02d.ogg` discovery verified in `heretic2_compat_tests` and [2026-12-13 Heretic II support](2026-12-13-heretic2-support.md). |
| Native module ABI (`gamex86.dll` + `Player.dll` + `H2Common.dll` & 64-bit probe) | Build (x86/x64) + Unit + Live | `PASS` | Frozen `inc/shared/heretic2_game.h` (`52 B` `h2_trace_t`, `h2_trace_box_t`, `428 B` `h2_entity_state_t` with `solid` at `+0x084` and 16-node `fmnodeinfo` at `+0x0a4`, 77-slot `h2_game_import_t`), Win32 x86 9-export `quake2.dll` shim (`H2_ReserveNativeModuleBase`), 6-map Win32 retail dedicated sweep (`ssdocks`, `sswarehouse`, `sstown`, `tutorial`, `dmandoria`, `andplaza` + coop), honest Win64 x86-on-x64 rejection, and live Win64 64-bit `heretic2_probe_game.dll` boot verified in [2026-12-13 Heretic II support](2026-12-13-heretic2-support.md). Retail Heretic II ships Win32 x86 DLLs only. |
| Wire protocol (`51` / `1038`) & multiplayer interop | Unit + Live + Interop | `PARTIAL` | Protocol `51` codec (`heretic2_proto.c`, keeping `q2proto/` upstream-clean) unit-tested in `heretic2_compat_tests`, and live UDP `28910` `fntech2.ded.exe` ↔ `fntech2.exe` (Vulkan, `dmandoria`, `0` failed downloads, teleport-in Client Effect) verified in [2026-12-13 Heretic II support](2026-12-13-heretic2-support.md). Direct bidirectional Protocol `51` wire interop against retail `Heretic2.exe` remains open. |
| Demo playback & recording (`.dm2`) | Unit + Live | `PARTIAL` | Protocol `51` demo block framing verified in `heretic2_compat_tests`; live `record h2demo` (`11,814 B`) → `stop` → `demo h2demo` playback (Protocol `3436`) visually verified in [2026-12-13 Heretic II support](2026-12-13-heretic2-support.md). Playback of an authentic retail `Heretic2.exe` Protocol `51` `.dm2` capture remains open (no retail `.dm2` shipped in fixture). |
| Savegames (`server.ssv`, `123,136 B` `.sv2`, `game.ssv`, `.sav`) & campaign | Unit + Live | `PARTIAL` | Retail `server.ssv` + `123,136 B` `<map>.sv2` (full 24-slot contiguous `CS_STATUSBAR`) unit-tested in `heretic2_compat_tests`; live cross-process `save`/`load` round-trips (`ssdocks` and `sswarehouse`, clean `EXIT=0`) and direct loading of retail `user/save/save0` (`130` overhealed health + Ring of Repulsion) visually verified in [2026-12-13 Heretic II support](2026-12-13-heretic2-support.md). Full single-player campaign playthrough and loading a fnTech2-written save back inside retail `Heretic2.exe` remain open. |
| Rendering (OpenGL & Vulkan parity), camera, FX, HUD, menus & audio | Live | `PARTIAL` | Visual OpenGL & native Vulkan parity (`ssdocks`, `dmandoria`, live `VK -> GL` `vid_restart force`), exact 16-node Corvus mesh hiding, damped third-person camera, clean-room Client Effects, native `CS_STATUSBAR` HUD (`conchars.m32` + emerald alt-color tint), `.bk` Tome of Power console background, OGG soundtrack, `.smk` video/audio, OpenAL Soft WASAPI, and automatic indexing of 46 retail `levelmsg.txt` voice captions (`cl_subtitles`) verified in [2026-12-13 Heretic II support](2026-12-13-heretic2-support.md) and [2026-12-14 audio gates closure](2026-12-14-audio-gates-closure.md). Custom Heretic II `.cfg`/book menus, full Client Effects visual polish across all 100+ effect IDs, and physical controller checks remain open. |

## Daikatana (`daikatana`) gate matrix

| Gate | Required level | Status | Evidence / blockers |
| --- | --- | --- | --- |
| Identity, `data/` 72-byte PAK probing & startup profile isolation | Unit + Fixture + Live | `PASS` | `daikatana` profile catalog, 72-byte `PACK` directory probing (`pak1.pak`..`pak3.pak`), mixed-install ambiguity rejection, `fntech2_daikatana.cfg` isolation, and `fntech2-launcher` Steam App `242980` / GOG / local discovery & katana emblem verified in `game_profile_tests`, `launcher_core_tests`, and [2026-12-13 Daikatana support](2026-12-13-daikatana-support.md). |
| Filesystem, 72-byte compressed PAK, BSP v41, WAL v3, BMP, DKF, VSC, DKM v1/v2 & IMA ADPCM codecs | Unit + Fixture + Live | `PASS` | Bounds-checked clean-room codecs (`daikatana_compat_tests` happy-path + corrupt/truncated input checks), official Demo `data/pak1..3.pak` (`3,657` entries, `9` `IBSP` v41 maps, `292` `.dkm` v1/v2 models, `1,441` Microsoft IMA ADPCM `0x0011` `.wav` files decoded with `0` errors) verified on Win64 & Win32 in [2026-12-13 Daikatana support](2026-12-13-daikatana-support.md). |
| Clean-room gameplay runtime & cross-process savegames | Build (x64/x86) + Live | `PARTIAL` | Architecture-neutral GPL runtime (`src/daikatana/`) verified across all 9 official Demo maps (`e1m1a`–`e3dm2`), Episode 1–3 weapons + Daikatana, Superfly/Mikiko sidekicks, XP/Boosts, and cross-process JSON `save`/`load` round-trip in [2026-12-13 Daikatana support](2026-12-13-daikatana-support.md). Full 4-episode retail scripted cutscenes/boss encounters and full retail installation verification remain open. |
| Retail closed-source modules (`dlls/physics.dll`, `world.dll`, `weapons.dll`, `gce.dll`) | Build + Live | `OPEN` | Retail Daikatana game DLLs are closed-source proprietary binaries without a public GPL-compatible SDK; fnTech2 does not reverse-engineer or load them and runs its built-in clean-room GPL runtime instead. |
| Wire protocol (UDP `27992`, Protocol `36`) & `.dm2` demos | Live + Interop | `PARTIAL` | Live `fntech2.exe` (Vulkan) ↔ `fntech2.ded.exe` UDP `27992` multiplayer on `e1dm1` (`0` download failures) and `.dm2` `record` → `stop` → `demo` playback verified in [2026-12-13 Daikatana support](2026-12-13-daikatana-support.md). Closed-source retail `daikatana.exe` wire/save interoperability remains open. |
| Rendering (OpenGL & Vulkan DKM/WALv3/skybox/fog parity), HUD & audio | Live | `PARTIAL` | Windowed OpenGL & native Vulkan visual parity (`e1m1a` + Daikatana + Superfly/Mikiko, `e2m2a`, `e3m2a`, `e1dm1`), live GL ↔ VK ↔ GL switching, authentic `pics/statusbar/` HUD (`bottom_1..3.tga`, `rnum0..9.bmp` chroma-key, Hiro/Superfly/Mikiko portraits, 7-slot weapon strip), `dkchars`/`dkqcon` console, OpenAL Soft + IMA ADPCM SFX (`0` decode errors), and MP3 music indexing verified in [2026-12-13 Daikatana support](2026-12-13-daikatana-support.md). Subjective physical audio/controller sign-off and custom Daikatana menu/DKF proportional text layout remain open. |

## Anachronox (`anachronox`) gate matrix

| Gate | Required level | Status | Evidence / blockers |
| --- | --- | --- | --- |
| Identity, `anoxdata/` ADAT marker probing & startup profile isolation | Unit + Fixture + Live | `PASS` | `anachronox` profile catalog, `anox`/`anoxdata` aliases, `anoxdata/` `ADAT` v9 marker probing without colliding with `baseq2/` or `id1/`, mixed-game ambiguity rejection, `fntech2_anachronox.cfg` isolation, and `fntech2-launcher` Steam App `242940` + `MAPS.dat` scanning + emblem verified in `game_profile_tests`, `launcher_core_tests`, and [2026-12-13 Anachronox support](2026-12-13-anachronox-support.md). |
| Standalone `anoxdata/` filesystem, `ADAT` v9 archives & asset codecs (`ATD1`, `BMP`, `MD2` v15, `MDA1`, `entity.dat`, `.gdb`, `.ape`, `.bed`) | Unit + Fixture + Live | `PASS` | All 11 retail `ADAT` v9 archives (`18,645` files, `98` BSPs) + July 2001 Demo (`10` archives) mounted with path-traversal hardening; `ATD1`, 8/24/32-bit `BMP`, `MD2` v15 (`ver_hi=0/1/2` + `ofs_surfaces`), `MDA1`, `entity.dat` (`2,090`), `.gdb` (`235`), `textureinfo.dat`, `.ape`, and `.bed` verified in `anachronox_compat_tests` (both `win64-dev` and `win32-dev`) and live retail/demo runs in [2026-12-13 Anachronox support](2026-12-13-anachronox-support.md). |
| Architecture-neutral clean-room RPG server runtime (`FNTECH2_MODULE_ABI_ANACHRONOX`) | Build (x64/x86) + Unit + Live | `PARTIAL` | Built-in clean-room RPG runtime verified on both `win64-dev` and `win32-dev` across 7 retail planets + demo (worldspawn sky/fog, NPCs & patrols, `.gdb`-backed monsters, 3-member party companions, melee/MysTech combat, FatStat, doors, `.ape` dialogue extraction, zero proprietary binaries loaded) in [2026-12-13 Anachronox support](2026-12-13-anachronox-support.md). Full binary `.ape` bytecode VM quest scripts, puzzle minigames, and Cinemachronox `.s` cutscenes remain open. |
| Savegames (cross-process JSON) & demos (`.dm2`) | Fixture + Live | `PASS` | Cross-process JSON save/load (`anoxtest` restoring party leader, `$750`, `HPx8`) and `.dm2` demo `record` → `stop` → `demo` playback (`5,987 B` `anoxdemo.dm2`) verified with `0` console errors in [2026-12-13 Anachronox support](2026-12-13-anachronox-support.md). Retail binary `.sav` files are intentionally not loaded. |
| Rendering (OpenGL & Vulkan parity), native HUD & audio | Live | `PARTIAL` | Pixel-verified OpenGL & Vulkan parity across retail `whitendon`, `bricksb`, `hephaestus`, `levant`, `rowdys`, `baltown`, `senderss`, and demo `demo_levant` (`IBSP` v38 surface flag sanitization, `ob_wtree1` two-sided alpha-tested foliage, world grates/fences, skyboxes, fog, `GRAPHICS.dat` portraits/bars/font HUD, live GL ↔ VK ↔ GL switching, Win32 x86 parity) verified in [2026-12-13 Anachronox support](2026-12-13-anachronox-support.md). Subjective physical OpenAL Soft audio/MP3 listening, physical gamepad checks, and full 98-map campaign playthrough remain open. |

## UFO: Alien Invasion (`ufoai`) gate matrix

| Gate | Required level | Status | Evidence / blockers |
| --- | --- | --- | --- |
| Identity, `base/0*.pk3` marker probing & startup profile isolation | Unit + Fixture + Live | `PASS` | `ufoai` profile catalog, aliases, immutability, deterministic `base/` (`0base.pk3`/`0ufos.pk3`/`0maps.pk3`) probing without colliding with Q1/Q2 profiles, `fntech2_ufoai.cfg` isolation, and `fntech2-launcher` discovery & alien saucer emblem verified in `game_profile_tests`, `launcher_core_tests`, and [2026-12-13 UFO:AI support](2026-12-13-ufoai-support.md). |
| Filesystem (`0*.pk3`), BSP v78 multi-tile RMA, `.ufo` scripts & i18n | Unit + Fixture + Live | `PASS` | Official `11` `0*.pk3` archives (`8,092` files), `58` `.ufo` scripts, `26`-tile `+village2` & `+africa` BSP v78 RMA assembly and 3D grid routing, FreeType 2 TrueType fonts, and self-contained GNU `.mo` catalog reader (LE/BE + corrupt rejection + `"en"` fallback) verified in `ufoai_compat_tests` and [2026-12-13 UFO:AI support](2026-12-13-ufoai-support.md). |
| Native module ABI (`base/game.dll`, `GAME_API_VERSION = 10`) | Build (x86/x64) + Unit + Live | `PASS` | Win32 x86 `sizeof(game_import_t) == 332` and `offsetof(Trace) == 0x2c` invariants verified in `ufoai_compat_tests`; unmodified official 32-bit `base/game.dll` executed cleanly in `fntech2.ded.exe` and `fntech2.exe` (Battlescape & Multiplayer), and Win64 `fntech2.ded.exe` rejected 32-bit `base/game.dll` cleanly with an actionable `Win32 error 193` diagnostic in [2026-12-13 UFO:AI support](2026-12-13-ufoai-support.md). |
| Wire protocol (TCP Protocol `18`) & bidirectional official interop | Unit + Live + Interop | `PASS` | `dbuffer` / `NET_Write*` / `NET_Read*` codecs verified in `ufoai_compat_tests`, and live bidirectional TCP Protocol `18` multiplayer interop verified in both Direction A (fnTech2 Win32 Vulkan client ↔ official `ufoded.exe` on `127.0.0.1:27915`, `26`-tile `+village2`) and Direction B (official `ufo.exe` ↔ fnTech2 Win32 `fntech2.ded.exe` hosting official `base/game.dll` on `127.0.0.1:27910`) in [2026-12-13 UFO:AI support](2026-12-13-ufoai-support.md). |
| Campaign, Geoscape, Bases, Equipment & XML `.savx` saves | Unit + Live | `PARTIAL` | Self-contained C++ XML DOM (serialization, escaping, child-before-parent delete safety, malformed XML rejection) verified in `ufoai_compat_tests`; live 3D Earth Geoscape, 2D flat map, PHALANX Base, Equipment, and cross-process gzipped `slot0.savx` (`97,199 B` XML / `8,641 B` gzipped, `21` subsystems restored) verified in [2026-12-13 UFO:AI support](2026-12-13-ufoai-support.md). Full multi-month campaign playthrough (interception, base defense, research completion, alien base assault) remains open. |
| Rendering (OpenGL & Vulkan `R_Mesh3D` parity), UI, audio & input | Live | `PARTIAL` | Pixel-identical OpenGL (Intel Iris Xe) and native Vulkan (NVIDIA RTX 4060) rendering and zero-leak live `r_renderer` switching verified across Main Menu, 3D Earth Geoscape, 2D map, PHALANX Base, Equipment, 3D Battlescape (`+africa`, `16,706` tris, bilinear lightmaps, submodels, soldiers & Ortnok), and MP lobby, plus OpenAL Soft + FFmpeg audio init, in [2026-12-13 UFO:AI support](2026-12-13-ufoai-support.md). Minor Equipment soldier portrait vertical clip offset and subjective physical audio/controller checks remain open. |

## Soldier of Fortune (`sof`) gate matrix

| Gate | Required level | Status | Evidence / blockers |
| --- | --- | --- | --- |
| Identity, `base/` marker probing & startup profile isolation | Unit + Fixture + Live | `PASS` | `sof` profile catalog (`soldieroffortune`, `sof1`, `sof-platinum`, `sof-gold`), deterministic `base/pak0.pak` probing (`FNTECH2_MARKER_SOF`), mixed-game ambiguity rejection, `fntech2_sof.cfg` isolation, and `fntech2-launcher` local discovery, emblem & `"Built-in"` badge verified in `game_profile_tests`, `launcher_core_tests`, and [2026-12-13 Soldier of Fortune support](2026-12-13-sof-support.md). |
| Standalone `base/` filesystem, `IBSP` v46 & clean-room asset codecs | Unit + Fixture + Live | `PARTIAL` | `52 / 52` retail `IBSP` v46 maps (`550,062` `44 B` faces, `337,794` `32 B` leaves), `.m32` v4, `.ifl`, `.adp` IMA ADPCM, `pics/sky/*.txt`, `.fnt`, `.rof`, `.sp`, full uncompressed (`377 / 477`) and compressed multi-frame (`100 / 477`, `15,618 / 15,618` blocks) `.ghb` GHOUL models with sequences, material groups, and per-frame visibility bitmasks, `52`-map `mapdb`, and malformed-input bounds checks (`sof_compat_tests`) verified in [2026-12-13 Soldier of Fortune support](2026-12-13-sof-support.md). `.rmf` menus, `.os` Behave scripts, `.dms` dynamic music, and runtime GHOUL bolt-on attachment transforms remain open. |
| Server runtime & module boundary (clean-room `GetSoFGameAPI`) | Build (x64/x86) + Unit + Live | `PARTIAL` | Architecture-neutral built-in `GetSoFGameAPI` (12 weapons, 5 equipment items, 7 regional hit zones, BSP entity spawning, `sv_fps 20`) verified on both Win64 and Win32 (`21/21` Meson tests each, `52 / 52` retail map dedicated sweep) in [2026-12-13 Soldier of Fortune support](2026-12-13-sof-support.md). Retail 2000 `gamex86.dll` / `player.dll` binary execution (no published SDK) remains open. |
| Savegames & `.dm2` demo recording/playback | Fixture + Live | `PASS` | Cross-process JSON `save sof_rt` → `load sof_rt` (`game.ssv`, `server.ssv`, `tsr1.sav`, `tsr1.sv2`) and `.dm2` `record sof_rec` (`2,604 B`) → `demo sof_rec` verified in [2026-12-13 Soldier of Fortune support](2026-12-13-sof-support.md). |
| Wire protocol (`36` / `37` / `3434`–`3436`) & multiplayer interop | Live + Interop | `PARTIAL` | Live Win64 `fntech2.ded.exe` (`UDP 28910`, Protocol `36`, `deathmatch 1`, `dm/nycdm1`) ↔ `fntech2.exe` connection, quoted userinfo (`"John Mullins"`), live chat, and `0` spurious downloads verified in [2026-12-13 Soldier of Fortune support](2026-12-13-sof-support.md). Wire interoperability with retail 2000 `SoF.exe` (Protocols `3434`–`3436`) remains open. |
| Rendering (OpenGL & Vulkan parity), native HUD & `.adp` audio | Live | `PARTIAL` | OpenGL & native Vulkan visual parity (`irq1a`, `jpn1` alpha-tested fences, `ger1`, `tsr1` Win64 & Win32, `kos1`, `sib1`, `tut1`), live VK ↔ GL switching, `pics/sky/*.txt` cubemap uploads (`GL_UploadSoFSkyFace`), animated multi-frame `ghoul/weapon/inview/*` first-person viewmodels (`pistol1`, `shotgun`, `assaultrifle`, `knife`), native `pics/interface2` HUD, OpenAL Soft WASAPI & DirectSound `.adp` playback, and Demo `tsr1` GL/VK verified in [2026-12-13 Soldier of Fortune support](2026-12-13-sof-support.md). Demo `pak0.pak` `tut1` graphical OpenGL startup timeout, full campaign playthroughs, and `.rmf` menus remain open. |

## Hexen II (`hexen2`) gate matrix

| Gate | Required level | Status | Evidence / blockers |
| --- | --- | --- | --- |
| Identity, `data1/` marker probing & startup profile isolation | Unit + Fixture | `PASS` | `hexen2` profile catalog (`FNTECH2_PROFILE_HEXEN2`, aliases `hx2`/`hexen-2`/`hexenii`/`hexen-ii`, Steam App `9060`), `data1/` marker probing (`strings.txt`/`progs.dat`/`pak0.pak`), strict Protocol `18`/`19` isolation, `fntech2_hexen2.cfg` scoping, launcher discovery, `"HexenC"` arch-neutral dispatch, and gothic `"H2"` emblem verified in `game_profile_tests`, `launcher_core_tests`, `hexen2_compat_tests`, and [2026-12-13 Hexen II support](2026-12-13-hexen2-support.md). |
| Filesystem, 8-hull BSP29, `RAPO` v50 MDL, `IDSP` v2 SPR & text tables | Unit + Fixture + Live | `PARTIAL` | 8-hull `80 B` `dmodel_t`, base vs. `portals` hull 4 bounds, `RAPO` v50 (`num_st`, 16-byte `dnewtriangle_t`, T7G1/T4A4/HOLEY transparency), `IDSP` v2, `strings.txt`/`puzzles.txt`/`infolist.txt`/`maplist.txt` (`progs2.dat`), and `gfx/menu/conchars.lmp` verified via `hexen2_compat_tests` and synthetic fixture on OpenGL & Vulkan in [2026-12-13 Hexen II support](2026-12-13-hexen2-support.md). Live retail `data1/pak0.pak`, `pak1.pak`, and `portals/pak3.pak` probes await user-supplied retail files. |
| HexenC VM (`progs.dat` / `progs2.dat`) & 6-hull physics | Build (x64/x86) + Unit + Live | `PARTIAL` | Win64 & Win32 clean builds (`hexen2_compat_tests`), HexenC CRCs `38488`/`26905`/`14046`, dynamic field remapping, `CALL1H..8H`, `FETCH_GBL_*`, `CSTATE`/`CWSTATE`, `OP_RAND*`, 118 builtins, 6-hull selection, `H2_SOLID_PHASE`, `H2_MOVETYPE_*`, and `movechain` verified via `hexen2_compat_tests` and synthetic live runtime in [2026-12-13 Hexen II support](2026-12-13-hexen2-support.md). Retail `progs.dat`/`progs2.dat` campaign execution awaits user-supplied retail files. |
| Wire protocol (`18`/`19`), UDP `26900` & retail multiplayer interop | Fixture + Live + Interop | `PARTIAL` | Protocol `19` loopback & UDP `26900` (`"HEXENII"`) server/client (`svc_spawnbaseline`, `svc_clientdata`, `svc_update_inv`, `svc_reference` + `H2_U_*` + `svc_clear_edicts`, `H2_TE_STREAM_*`, `clc_move` + `light_level`) verified in `hexen2_compat_tests`, headless `fntech2.ded.exe`, and windowed OpenGL/Vulkan runs in [2026-12-13 Hexen II support](2026-12-13-hexen2-support.md). Bidirectional interop with retail `h2.exe`/`glh2.exe` or *Hammer of Thyrion* awaits retail data. |
| Hub saves, campaign, demos (`.dem`) & *Portal of Praevus* | Live + Interop | `OPEN` | Hub level snapshot persistence (`H2_Hub_*` on `changelevel <map> [startspot]`), `maplist.txt` (`progs2.dat`), and 5th-class Demoness support are implemented and unit-tested; live multi-map hub playthroughs, `.dem` demo playback/recording, and retail save exchange await user-supplied retail installations. |
| Rendering (OpenGL & Vulkan), HUD, menus, `H2_CE_*` effects & audio | Live | `PARTIAL` | Windowed OpenGL & Vulkan pixel-parity renders of 8-hull BSP29, rotating `RAPO` v50 crystal relic, Hexen II HUD (`+showinfo`, `+infoplaque`, `invleft`/`invright`/`invuse`), and gothic native menu (`menu_singleplayer`) verified against the synthetic fixture with zero console warnings in [2026-12-13 Hexen II support](2026-12-13-hexen2-support.md). Retail `.lmp` HUD/menu artwork, native `.mid` synthesis (beyond external `music/<track>.ogg`), and physical audio/input checks remain open. |

## QuakeWorld (`qw`) gate matrix

| Gate | Required level | Status | Evidence / blockers |
| --- | --- | --- | --- |
| Identity, `qw/` layering & startup profile isolation | Unit + Fixture + Live | `PASS` | `qw` profile catalog (`FNTECH2_PROFILE_QW`, aliases `quakeworld`/`qworld`/`qwcl`/`qwsv`), standalone `qw/` marker probing without breaking `q1`/`q1re` auto-detection, LIFO `qw/`-over-`id1/` VFS mounting, `fntech2_qw.cfg` / `fntech2_qw_server.cfg` scoping, launcher companion card discovery, `"QuakeC"` arch-neutral dispatch, and procedural `"QW"` emblem verified in `game_profile_tests`, `launcher_core_tests`, `core_features_tests`, and [2026-12-14 QuakeWorld support](2026-12-14-quakeworld-support.md). |
| `qwprogs.dat` QuakeC VM (`CRC 54730`), BSP MD4 checksums & shared `QW_PlayerMove` | Build (x64/x86) + Unit + Live | `PASS` | Win64 & Win32 clean builds (`34 / 34` Meson tests each including `qw_compat_tests`), real compiled GPL `qwprogs.dat` (`CRC 54730`) entity field remapping + builtins `#0..#82` (`bprint`/`sprint`/`multicast`/`infokey`/`stof`/`logfrag`/`aim`), exact BSP29 MD4 `qw_checksum`/`qw_checksum2` (`dm4` `326737183/2624578751`, `dm6` `247150701/1376311851`, `e1m1` `523840258/2902972546`), and shared `QW_PlayerMove` server/client prediction verified live in [2026-12-14 QuakeWorld support](2026-12-14-quakeworld-support.md). |
| Wire protocol (`28`, UDP `27500`) & bidirectional peer interoperability | Unit + Live + Interop | `PARTIAL` | Exact `QW_BlockSequenceCRCByte` (1028-byte QW table), `qw_netchan_t`, OOB `getchallenge`/`connect`/`status`/`ping`/`rcon`, `pmodel`/`emodel` CRC-16 (`33168`/`6967`), delta entities, `svc_nails`, and sandboxed `svc_download` verified in `qw_compat_tests`, live UDP `27500` `fntech2.exe` ↔ `fntech2.ded.exe` teamplay, and **live bidirectional Protocol `28` peer interop** against both **FTEQW64** (fnTech2 Vulkan client → FTEQW server with `0` warnings; FTEQW client → `fntech2.ded.exe`) and **ezQuake** (`ezquake.exe` → `fntech2.ded.exe`) in [2026-12-14 QuakeWorld support](2026-12-14-quakeworld-support.md). Direct 1998 retail `qwsv.exe`/`glqwcl.exe` interop and custom `.pcx` skin UDP download round-trip remain open. |
| Demos (`.qwd` record/playback & `.mvd` playback) | Unit + Fixture + Live | `PARTIAL` | Bounds-checked `.qwd`/`.mvd` frame header parser (`qw_compat_tests`), live `.qwd` recording (`9,350 B` `qw_verify.qwd`) → cross-process playback with demo scrubber bar + replayed chat, and corrupt `.qwd` (`0x7fffffff` packet length) clean rejection verified in [2026-12-14 QuakeWorld support](2026-12-14-quakeworld-support.md). Live playback of external multi-player tournament `.mvd` archives remains open. |
| Rendering (OpenGL & Vulkan parity), QW scoreboard, skins, mods & audio | Live | `PARTIAL` | Windowed Win64 OpenGL & native Vulkan visual parity (`dm4`, Red Armor/Shells pickups, QW Rankings scoreboard `PING \| PL \| TIME \| FRAGS \| TEAM \| NAME`), Win32 OpenGL (`dm6`), and OpenAL Soft audio verified in [2026-12-14 QuakeWorld support](2026-12-14-quakeworld-support.md). Major QW mods (*TeamFortress* `fortress/`, *KTX* `ktx/`, *Rocket Arena*), custom `.pcx` player skins in multi-player combat, Win32 Vulkan ICD investigation, and physical audio/input playtesting remain open. |

## HexenWorld (`hw`) gate matrix

| Gate | Required level | Status | Evidence / blockers |
| --- | --- | --- | --- |
| Identity, `hw/` layering & startup profile isolation | Unit + Fixture | `PASS` | `hw` profile catalog (`FNTECH2_PROFILE_HEXENWORLD`, aliases `hexenworld`/`h2w`/`hwcl`/`hwsv`), standalone `hw/` marker probing without breaking `hexen2` auto-detection, LIFO `hw/` + optional `portals/` over `data1/` VFS mounting, `fntech2_hw.cfg` / `fntech2_hw_server.cfg` scoping, launcher companion card discovery, `"HexenC"` arch-neutral dispatch, and procedural `"HW"` gothic globe emblem verified in `game_profile_tests`, `launcher_core_tests`, `core_features_tests`, `test_hexenworld_profile_and_runtime_isolation`, and [2026-12-14 HexenWorld support](2026-12-14-hexenworld-support.md). |
| `hwprogs.dat` HexenC VM (5 CRCs), Siege builtins & 6-hull `HW_PlayerMove` | Build (x64/x86) + Unit + Fixture | `PARTIAL` | Win64 & Win32 clean builds (`35 / 35` Meson tests each including `hw_compat_tests`), all 5 official `hwprogs.dat` CRCs (`25203`/`61593`/`40218`/`48691`/`27922`), Siege globals/fields (`dmMode`, `defLosses`, `attLosses`, `siege_team`, `wpn_sound`), 121-entry `hw_pr_builtins[]`, and 6-hull `HW_PlayerMove` (standing hull 1 vs. crouched hull 3, foot-origin shift, `hasted`, `MOVETYPE_NONE`, spectator) verified via unit tests and synthetic fixture in [2026-12-14 HexenWorld support](2026-12-14-hexenworld-support.md). Live execution of retail `hw/hwprogs.dat` and Siege mod packages awaits user-supplied retail files. |
| Raven Huffman Protocol `24`/`25`/`26` (UDP `26950`) & peer interoperability | Unit + Fixture + Interop | `PARTIAL` | Raven static Huffman compression codec + `0xff` raw fallback + malformed bitstream bounds checks, 8-byte `hw_netchan_t`, direct OOB `connect`, 3-byte `U_*` deltas, 16-bit `PF_*` playerinfo, 40-bit `svc_packmissile`, `svc_update_inv` (`SC1_*`/`SC2_*`), and live UDP `26950` `fntech2.exe` (Vulkan) ↔ `fntech2.ded.exe` Huffman Siege session + chat verified in `hw_compat_tests` and [2026-12-14 HexenWorld support](2026-12-14-hexenworld-support.md). Live bidirectional interop with retail `hwsv.exe`/`hwcl.exe` or Hammer of Thyrion (`uhexen2`) peers remains `OPEN` awaiting retail files/peers. |
| Demos (`.qwd` 28-byte usercmd record/playback & rejection) | Unit + Fixture | `PARTIAL` | 28-byte `.qwd` usercmd (`light_level`) serialization, strict `.qwd` header validation (`hw_compat_tests`), live `.qwd` recording (`6,280 B` with baselines, Siege state, roster, and `SC1`/`SC2` inventory snapshot) → cross-process playback with demo scrubber bar, and corrupt `.qwd` clean rejection verified in [2026-12-14 HexenWorld support](2026-12-14-hexenworld-support.md). Playback of retail 1998 `.qwd` demos awaits user-supplied demos. |
| Rendering (OpenGL & Vulkan parity), Siege HUD, Rankings & audio | Fixture + Live | `PARTIAL` | Windowed Win64 OpenGL, Win64 native Vulkan, and Win32 OpenGL parity renders of 8-hull BSP29 + rotating `RAPO` v50 models, 6th class *Dwarf* + authentic AC (`40`), Siege top banner (`SIEGE TIME / DEF LOSS / ATT LOSS`), and HexenWorld Rankings scoreboard (`PING \| TIME \| FRAGS \| CLASS \| TEAM \| NAME`) verified against the synthetic fixture in [2026-12-14 HexenWorld support](2026-12-14-hexenworld-support.md). Retail `.lmp`/`.mdl`/`.bsp` assets, full multiplayer Siege combat, and physical audio/input checks remain open. |
