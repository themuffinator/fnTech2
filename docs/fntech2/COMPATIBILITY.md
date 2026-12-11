# fnTech2 compatibility ledger

All four initial profiles (`q2`, `q2-demo`, `q2-test`, `q2re`) are accessible
in every build from bootstrap. Experimental status describes incomplete
compatibility evidence, not a startup restriction. Native-module architecture
requirements (32-bit x86 vs 64-bit x64) and every open compatibility gate
remain in force.

## Unified goal and supported-game scope

fnTech2's initial unified goal is one modern id Tech 2 engine distribution and
shared executable set (`fntech2` and `fntech2.ded`) supporting four immutable
startup profiles:

| Game / edition | Startup profile | Current availability & status |
| --- | --- | --- |
| Quake II (retail `3.05`–`3.20`/`3.21` + mission packs) | `q2` (`quake2`) | Experimental; selectable in every build. Bootstrap build & profile unit tests recorded; all retail module, protocol, demo, savegame, renderer, audio, and interop gates remain **OPEN**. |
| Quake II Demo (all official shareware/demo versions) | `q2-demo` (`q2demo`) | Experimental; selectable in every build. Bootstrap build & profile unit tests recorded; all demo-version contract, archive, module, demo, and runtime gates remain **OPEN**. |
| Quake II Test (October 1997 pre-release `q2test`) | `q2-test` (`q2test`) | Experimental; selectable in every build. Bootstrap build & profile unit tests recorded; pre-release contract audit and all runtime gates remain **OPEN**. |
| Quake II Rerelease (2023 Nightdive / id Software) | `q2re` (`quake2re`) | Experimental; selectable in every build. Inherited `q2repro` baseline compiles and passes profile unit tests; retail module, campaign/save, demo, renderer, audio, and retail KEX peer interop gates remain **OPEN**. |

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
| Identity & startup profile isolation | Unit + Fixture | `PARTIAL` | Catalog selection, aliases, immutability, and `gameList` verified in [2026-12-11 bootstrap](2026-12-11-bootstrap-baseline.md). Installation marker detection open. |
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
| Identity & startup profile isolation | Unit + Fixture | `PARTIAL` | Profile catalog verified in [2026-12-11 bootstrap](2026-12-11-bootstrap-baseline.md). `q2test` pak/executable marker probing open. |
| Pre-release contract audit (`q2test.exe`, `gamex86.dll`, `pak0.pak`) | Source + Fixture | `OPEN` | Exact pre-retail `GetGameAPI` layout, BSP/MD2/WAL/sound/configstring differences to be measured from legitimate installation (`E:\Games\Q2TEST`). |
| Native module boundary & single-player runtime | Build (x86) + Live | `OPEN` | Windows x86 `q2test` module loading, level play, and save/load probes open. |
| Rendering, audio, input & demos | Live | `OPEN` | Pre-release asset rendering and demo playback checks open (networking was disabled in retail `q2test`). |

## Quake II Rerelease (`q2re`) gate matrix

| Gate | Required level | Status | Evidence / blockers |
| --- | --- | --- | --- |
| Identity & startup profile isolation | Unit + Fixture | `PARTIAL` | Profile catalog, `com_rerelease` bridge, `homedir` isolation, and `gameList` verified in [2026-12-11 bootstrap](2026-12-11-bootstrap-baseline.md). `Q2Game.kpf` marker verification open. |
| Filesystem, `Q2Game.kpf`, `mapdb.json` & `.nav` | Fixture + Live | `OPEN` | Retail Steam/GOG/Xbox layout probes and natural-sorted archive precedence tests open. |
| Native module ABI (`game_x64.dll` `GetGameAPI` + `GetCGameAPI`) | Build (x64) + Live | `OPEN` | Retail Windows x64 `game_x64.dll` server + cgame probes open. |
| Wire protocol & bidirectional KEX / Q2REPRO interop | Live + Interop | `OPEN` | Retail `quake2ex_steam.exe` <-> fnTech2 client/server interop unverified. |
| Demo playback & recording (`2022`, `1038`) | Fixture + Interop | `OPEN` | Retail KEX demo playback and round-trip probes open. |
| Campaign, expansions, savegames & weapon wheel | Live | `OPEN` | Base campaign, mission packs, *Call of the Machine*, N64, and save/load verification open. |
| Rendering (MD5, KFont, per-pixel lighting), audio & input | Live | `PARTIAL` | Windowed OpenGL vs. Vulkan visual parity (`base1`, `q2dm1`, Video Setup menu, live GL ↔ VK switching, MD5, KFont, bloom, celshading sync, PNG/JPG/TGA screenshots, `win32wgl` and `sdl`) verified in [2026-12-11 Vulkan parity](2026-12-11-vulkan-renderer-parity.md); end-to-end `q2re` dynamic lighting & shadowmapping (PCF/VSM/EVSM/PCSS, torso flashlight, 12-light `mine1`, 120° `1024px` `mgu2m2` cubemap, `gl_dynamic 0`, `0` Vulkan VUIDs) verified in [2026-12-11 q2re shadowmapping](2026-12-11-q2re-dlight-shadowmapping.md). Full campaign rendering, OpenAL EFX reverb, and controller/input checks remain open. |
| Optional online services (Steam / PlayFab) | Unit + Live | `OPEN` | Honest failure when unavailable; no synthesized service success. |
