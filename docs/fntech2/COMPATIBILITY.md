# fnTech2 compatibility ledger

All six registered profiles (`q2`, `q2-demo`, `q2-test`, `q2re`,
`gravitybone`, `tfol`) are accessible in every build. Experimental status
describes incomplete compatibility evidence, not a startup restriction.
Native-module architecture requirements (32-bit x86 vs 64-bit x64) and every
open compatibility gate remain in force.

## Unified goal and supported-game scope

fnTech2's unified goal is one modern id Tech 2 engine distribution and shared
executable set (`fntech2`, `fntech2.ded`, and `fntech2-launcher`) supporting
immutable startup profiles:

| Game / edition | Startup profile | Current availability & status |
| --- | --- | --- |
| Quake II (retail `3.05`–`3.20`/`3.21` + mission packs) | `q2` (`quake2`) | Experimental; selectable in every build. Build, profile tests, and windowed OpenGL/Vulkan `base1` checks recorded; full retail module, protocol, demo, savegame, audio, and interop gates remain **OPEN**. |
| Quake II Demo (all official shareware/demo versions) | `q2-demo` (`q2demo`) | Experimental; selectable in every build. Build & profile unit tests recorded; all demo-version contract, archive, module, demo, and runtime gates remain **OPEN**. |
| Quake II Test (October 1997 pre-release `q2test`) | `q2-test` (`q2test`) | Experimental; selectable in every build. Build & profile unit tests recorded; pre-release contract audit and all runtime gates remain **OPEN**. |
| Quake II Rerelease (2023 Nightdive / id Software) | `q2re` (`quake2re`) | Experimental; selectable in every build. Inherited `q2repro` baseline, profile/launcher tests, and windowed OpenGL/Vulkan + dynamic lighting checks recorded; campaign/save, demo, audio, and retail KEX peer interop gates remain **OPEN**. |
| Gravity Bone (2008 Blendo Games / KMQuake2) | `gravitybone` (`gb`) | Playable (Win32 x86 native retail `kmq2gamex86.dll`). Live-verified on OpenGL & Vulkan (`parlo1`, `hof1`, `b01.roq+hof1`, `music/elena.ogg`, `menu_main`, HUD, `.script` materials, in-session save/load); full end-to-end playthrough & audio balance gates remain `PARTIAL`. |
| Thirty Flights of Loving (2012 Blendo Games / KMQuake2) | `tfol` (`thirtyflightsofloving`) | ABI-verified (Win64 x64 59-import probe DLL + unit tests + launcher discovery). Awaiting live retail TFoL asset & campaign verification against a user-supplied installation. |

**Full compatibility is not yet established for any profile.** Inheriting code
from `q2repro` or compiling cleanly does not close any runtime or
interoperability gate.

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

## Quake II (`q2`) gate matrix

| Gate | Required level | Status | Evidence / blockers |
| --- | --- | --- | --- |
| Identity & startup profile isolation | Unit + Fixture | `PASS` | Catalog selection, aliases, immutability, `gameList`, deterministic `pak0.pak` marker probing, PE/ELF architecture diagnostics, and strict `34`/`35`/`36` protocol isolation verified in [bootstrap](2026-12-11-bootstrap-baseline.md) and [profile isolation & pacing](2026-12-11-profile-isolation-and-core-pacing.md). |
| Filesystem & archive precedence (`.pak`, `.pkz`, mission packs) | Fixture + Live | `OPEN` | Retail `baseq2`, `xatrix`, `rogue`, and `ctf` archive/override verification open. |
| Native module ABI (`gamex86.dll`, API v3 / `game3_proxy`) | Build (x86) + Live | `OPEN` | Requires Windows x86 build and retail `3.05`–`3.20` + mission-pack `gamex86.dll` probes. |
| Wire protocol & bidirectional multiplayer interop | Live + Interop | `OPEN` | Retail `3.20` (protocol 34) and earlier point-release interop unverified in fnTech2. |
| Demo playback & recording (`26`–`34`, Q2PRO) | Fixture + Interop | `OPEN` | Retail demo round-trip and malformed-demo checks open. |
| Campaign, savegames & load/save round-trip | Live + Interop | `OPEN` | Retail savegame format and campaign transition probes open. |
| Rendering, audio, input & UI | Live | `PARTIAL` | Windowed OpenGL vs. Vulkan visual parity on Windows x86 retail `q2` (`base1` with `gamex86.dll`) verified in [2026-12-11 Vulkan parity](2026-12-11-vulkan-renderer-parity.md). Full campaign/mission-pack rendering, OpenAL spatial audio, and input checks remain open. |

## Quake II Demo (`q2-demo`) gate matrix

| Gate | Required level | Status | Evidence / blockers |
| --- | --- | --- | --- |
| Identity & startup profile isolation | Unit + Fixture | `PARTIAL` | Profile catalog and explicit `basedir` policy verified in [2026-12-11 bootstrap](2026-12-11-bootstrap-baseline.md). Demo-version marker matrix (`3.05`–`3.20` demos) open. |
| Demo archives & asset formats | Fixture + Live | `OPEN` | Official shareware/demo `pak0.pak` catalog and malformed-pak checks open. |
| Native demo module ABI (`gamex86.dll`) | Build (x86) + Live | `OPEN` | Per-version demo `gamex86.dll` ABI audit and Windows x86 probes open. |
| Demo protocols (`26`–`34`) & demo playback | Fixture + Live | `OPEN` | Coverage across all official demo protocol versions and bundled demo loops open. |
| Campaign, saves, rendering & audio | Live | `OPEN` | End-to-end demo playthrough and rendering/audio verification open. |

## Quake II Test (`q2-test`) gate matrix

| Gate | Required level | Status | Evidence / blockers |
| --- | --- | --- | --- |
| Identity & startup profile isolation | Unit + Fixture | `PASS` | Profile catalog, deterministic `demo1..3.bsp` `pak0.pak` marker probing on `E:\Games\Q2TEST`, and protocol/ABI isolation verified in [bootstrap](2026-12-11-bootstrap-baseline.md) and [profile isolation & pacing](2026-12-11-profile-isolation-and-core-pacing.md). |
| Pre-release contract audit (`q2test.exe`, `gamex86.dll`, `pak0.pak`) | Source + Fixture | `OPEN` | Exact pre-retail `GetGameAPI` layout, BSP/MD2/WAL/sound/configstring differences to be measured from legitimate installation (`E:\Games\Q2TEST`). |
| Native module boundary & single-player runtime | Build (x86) + Live | `OPEN` | Windows x86 `q2test` module loading, level play, and save/load probes open. |
| Rendering, audio, input & demos | Live | `OPEN` | Pre-release asset rendering and demo playback checks open (networking was disabled in retail `q2test`). |

## Quake II Rerelease (`q2re`) gate matrix

| Gate | Required level | Status | Evidence / blockers |
| --- | --- | --- | --- |
| Identity & startup profile isolation | Unit + Fixture | `PASS` | Profile catalog, `com_rerelease` bridge, `homedir` isolation, `Q2Game.kpf` + `pak0.pak` marker probing on retail Steam install, PE/ELF diagnostics, and `1038`/`2022`/`2023` protocol isolation verified in [bootstrap](2026-12-11-bootstrap-baseline.md) and [profile isolation & pacing](2026-12-11-profile-isolation-and-core-pacing.md). |
| Filesystem, `Q2Game.kpf`, `mapdb.json` & `.nav` | Fixture + Live | `OPEN` | Retail Steam/GOG/Xbox layout probes and natural-sorted archive precedence tests open. |
| Native module ABI (`game_x64.dll` `GetGameAPI` + `GetCGameAPI`) | Build (x64) + Live | `OPEN` | Retail Windows x64 `game_x64.dll` server + cgame probes open. |
| Wire protocol & bidirectional KEX / Q2REPRO interop | Live + Interop | `OPEN` | Retail `quake2ex_steam.exe` <-> fnTech2 client/server interop unverified. |
| Demo playback & recording (`2022`, `1038`) | Fixture + Interop | `OPEN` | Retail KEX demo playback and round-trip probes open. |
| Campaign, expansions, savegames & weapon wheel | Live | `OPEN` | Base campaign, mission packs, *Call of the Machine*, N64, and save/load verification open. |
| Rendering (MD5, KFont, per-pixel lighting), audio & input | Live | `PARTIAL` | Windowed OpenGL vs. Vulkan visual parity (`base1`, `q2dm1`, Video Setup menu, live GL ↔ VK switching, MD5, KFont, bloom, celshading sync, PNG/JPG/TGA screenshots, `win32wgl` and `sdl`) verified in [2026-12-11 Vulkan parity](2026-12-11-vulkan-renderer-parity.md); end-to-end `q2re` dynamic lighting & shadowmapping (PCF/VSM/EVSM/PCSS, torso flashlight, 12-light `mine1`, 120° `1024px` `mgu2m2` cubemap, `gl_dynamic 0`, `0` Vulkan VUIDs) verified in [2026-12-11 q2re shadowmapping](2026-12-11-q2re-dlight-shadowmapping.md). Full campaign rendering, OpenAL EFX reverb, and controller/input checks remain open. |
| Optional online services (Steam / PlayFab) | Unit + Live | `OPEN` | Honest failure when unavailable; no synthesized service success. |

## Gravity Bone (`gravitybone`) gate matrix

| Gate | Required level | Status | Evidence / blockers |
| --- | --- | --- | --- |
| Identity, marker probing & startup profile isolation | Unit + Fixture + Live | `PASS` | Deterministic `pak0.pk3` marker probing, `com_gameProfile=gravitybone`/auto selection, `single_player_only` enforcement, and `fntech2-launcher` Steam discovery verified in [2026-12-11 Blendo verification](2026-12-11-game-management-and-blendo-verification.md). |
| Filesystem & `.pk3` archive precedence | Fixture + Live | `PASS` | Retail `baseq2/pak0.pk3` (544 files), `default.cfg`, `maps.lst`, VFS music (`music/elena.ogg`), and VFS cinematics (`video/b01.roq`) mounted and verified read-only. |
| Native module ABI (`kmq2gamex86.dll`, 47 imports, `LARGE_MAP_SIZE`) | Build (x86) + Unit + Live | `PASS` | `kmq2_abi_tests` (`win32-dev` & `win64-dev`) + retail `kmq2gamex86.dll` live execution across headless `fntech2.ded.exe` and windowed `fntech2.exe` (`parlo1`, `hof1`, `b01.roq+hof1`). |
| Savegames & load/save round-trip | Live | `PARTIAL` | In-session `save`/`load` round-trip verified on both OpenGL and Vulkan (`gb_gl_load.png`, `gb_vk_load.png`); cross-process OpenGL load verified. Retail 2008 `kmq2gamex86.dll` stores raw callback pointers in some fields, so cross-process restart fails if Windows relocates the DLL (e.g. under Vulkan ICD address layout). |
| Rendering (OpenGL & Vulkan `.script` materials), HUD, menus, cinematics & audio | Live | `PARTIAL` | OpenGL and Vulkan parity verified across `parlo1`, `hof1`, `menu_main`, `b01.roq+hof1`, `STAT_HINTTITLE`, `STAT_WEAPBOX`, `ch1.tga` crosshair, vignette, and VFS `music/elena.ogg`. Complete end-to-end interactive playthrough (camera viewfinder photos, freon/wineglass TEs, audio mix) remains open. |

## Thirty Flights of Loving (`tfol`) gate matrix

| Gate | Required level | Status | Evidence / blockers |
| --- | --- | --- | --- |
| Identity, marker probing & startup profile isolation | Unit + Fixture | `PASS` | Deterministic TFoL `.pk3` exclusive-marker probing (`music/barsong.ogg`, `models/objects/commentary/tris.md2`, etc.), `com_gameProfile=auto` selection, `fntech2_tfol.cfg` isolation, and launcher Steam App `214700` discovery verified in `game_profile_tests`, `launcher_core_tests`, and live 64-bit probe. |
| Filesystem & `.pk3` archive precedence | Unit + Fixture | `PARTIAL` | `.pk3` VFS reading, `ListPak`, `LoadFile`, `OpenFile`, `FRead`/`FWrite`, `FSeek(CUR/SET/END)`, and `FTell` verified via live 64-bit probe; retail Steam/itch.io archive check awaiting user-supplied installation. |
| Native module ABI (`kmq2gamex86.dll` / `kmq2gamex64.{dll,so}`, 59 imports) | Build (x86/x64) + Unit + Live | `PARTIAL` | `kmq2_abi_tests` + live Win64 `fntech2.ded.exe` execution against a 59-import `kmq2gamex64.dll` compiled directly against upstream GPL TFoL headers (`commentary 1`, `cvar_t` tail, `LARGE_MAP_SIZE` + 4× fly `Pmove`, `svc_fog`, custom TEs). Live verification with retail Steam TFoL DLL remains open. |
| Campaign, commentary mode, rendering, cinematics, audio & saves | Live | `OPEN` | Client HUD, 45 RPM LP loading screen, `_intro.ogg` music looping, `STAT_ATTACHMENT1/2`, `STAT_GUNARMS`, TFoL TEs, and `.script` GL/VK rendering implemented and compiled; live retail TFoL asset verification awaits a legitimate retail TFoL installation. |
