# 2026-12-12 — Classic Quake II (`q2`), Quake II Demo (`q2-demo`), and Quake II Test (`q2-test`) Compatibility Implementation & Verification

## Scope

Implemented and verified compatibility across classic Quake II (`q2` including
`baseq2`, `xatrix` *The Reckoning*, `rogue` *Ground Zero*, and `ctf` *Threewave
CTF*), official Quake II Demo/Shareware (`q2-demo`, protocols `26`–`34`,
pre-3.20 root-directory `gamex86.dll` fallback, and demo-subset markers), and
the October 1997 pre-release Quake II Test (`q2-test`, isolated pre-retail API
v1 server boundary proxy, protocol `25` demo decoder, and retail classic
savegame codec).

- **Owning roadmap tasks**: `Q2DT-01` (closed), `Q2CL-01` (advanced),
  `Q2DT-02` (advanced).
- **Base commit**: `67310b7fe92d860f45083a4c6ce53d2d30b377bb` (`q2proto`
  submodule clean at `17cdce41baa1032dee9e79cfe2f110a90f7b13e8`).
- **Host / toolchain**: Windows 11, Visual Studio 18 Insiders (MSVC
  `19.50.35724`, Meson + Ninja), NVIDIA GeForce RTX 4060 (OpenGL + native
  Vulkan 1.0), OpenAL Soft WASAPI.
- **Stable build executables**:
  - Windows x86 (`win32-dev`, `-Dwerror=true`):
    `meson/build/win32-dev/fntech2.exe`, `meson/build/win32-dev/fntech2.ded.exe`
  - Windows x64 (`win64-dev`):
    `meson/build/win64-dev/fntech2.exe`, `meson/build/win64-dev/fntech2.ded.exe`
- **Read-only retail installations & fixtures**:
  - `E:\Games\Q2TEST` — October 1997 pre-release `q2test` (root-dir
    `gamex86.dll`, `baseq2/pak0.pak` with `maps/demo1..3.bsp` &
    `demos/demo1.dm2`, retail `baseq2/save/save0`).
  - `C:\Program Files (x86)\Steam\steamapps\common\Quake 2` — Steam retail
    Quake II 3.20 (`baseq2`, `xatrix`, `rogue`, `ctf` with Oct 1998 retail
    `gamex86.dll`, bundled retail demos across protocols `26`, `32`, `34`) and
    `rerelease/` (`Q2Game.kpf`, `game_x64.dll` for `q2re` non-regression).
  - `E:\Games\q2Clean` — DRM-free retail Quake II (`quake2.exe`, `baseq2`, and
    protocol `33` community demo fixture `mkuh-dm5tricks.dm2`).
  - `.tmp/rt-q2demo-fixture/` — disposable read-only test fixture reproducing
    the official 3.20 demo subset (`base1`–`base3`, `q2dm1`, `demo1.dm2`,
    excluding full-retail maps) and pre-3.20 root-dir `gamex86.dll` layout.

## Observed retail contracts and implemented architecture

All pre-retail and retail contracts below were established via lawful black-box
observation of the user-supplied installations (exported module interfaces,
observable wire/demo bytes, on-disk save files, and runtime boundary probes)
and public GPL Quake II SDK baselines.

### 1. Quake II Test (`q2-test`) isolated boundary & protocol `25` demo codec

- **Frozen pre-retail POD layouts (`inc/shared/q2test_game.h`)**:
  - Observed `q2test` `GetGameAPI` (pre-retail API v1): 42-slot
    `q2test_game_import_t` (no `dprintf`/`sound`/`positioned_sound`
    reordering vs retail v3; pre-retail `ReadGame`/`WriteGame`/`SpawnEntities`/
    `ClientConnect`/`ClientBegin` signatures) and 20-field `q2test_game_export_t`.
  - Exact frozen sizes: `q2test_entity_state_t` (`80 B`),
    `q2test_player_state_t` (`168 B`), `q2test_usercmd_t` (`24 B`),
    `q2test_edict_t` (`256 B`).
  - **Observed pre-retail flag translations**:
    - `effects`: strip pre-retail `0x80` bit (`Q2Test_TranslateEffects`).
    - `renderfx`: remap pre-retail `0x800` → `RF_GLOW`
      (`Q2Test_TranslateRenderfx`).
    - `svflags` (`edict_t` offset `180`): pre-retail merged `FL_*`/`SVF_*`
      bits map `0x0020` → `SVF_MONSTER`, `0x4000` → `SVF_NOCLIENT`,
      `0x8000` → `SVF_DEADMONSTER`, while keeping `0x0001` (`FL_FLY`) and
      `0x1000` (`FL_TEAMSLAVE`) out of `SVF_NOCLIENT`
      (`Q2Test_TranslateSvflags`). This prevents both visible orange `Trigger`
      brushes in `demo2`/`demo3` and invisible flying enemies.
    - `TE_*` wire translation (`Q2Test_TranslateTempEntity`): translates all
      observed pre-retail temp entities including `Q2T_TE_SPLASH = 22` →
      `TE_SPLASH`, returning `-1` for unknown types.
- **Isolated server proxy (`src/server/q2test_proxy/q2test_proxy.{h,c}`)**:
  - Full 42-slot `q2test_game_import_t` marshaling with shape-validated
    `Q2T_SVC_TEMP_ENTITY` wire decoding (`[POS]`, `[POS,DIR]`, `[POS,POS]`,
    `[BYTE,POS,DIR,BYTE]`, `[SHORT,POS,POS]`) so unknown temp entities never
    desync the client stream.
  - `Q2T_SVC_INVENTORY` padded to `MAX_ITEMS` (`256` shorts).
  - Pre-allocated player-slot `server_edicts[1..maxclients].client` (preventing
    `SV_CalcPings` NULL dereference while `q2test` leaves `gent->client == NULL`
    prior to `ClientBegin`) plus `q2test_in_read_level` guard during
    `ReadLevel -> linkentity`.
  - NULL-safe `trace`, 2-arg `SpawnEntities`, 1-arg `WriteGame`, 3-arg
    `ClientConnect` / 2-arg `ClientBegin` with `loadgame` tracking, and
    `game_classic_save_ext` export.
- **Bounds-checked Protocol `25` demo decoder (`src/client/demo_q2test.{h,c}`,
  `src/client/demo.c`, `src/client/parse.c`)**:
  - Detects Protocol `25` packets (`Q2TestDemo_IsProtocol25Packet`) and decodes
    `Q2T_SVC_*` messages into `q2proto_svc_message_t` with full bounds checks
    (including `Q2T_TE_SPLASH = 22`), gated strictly to `q2-test` / legacy demo
    playback without modifying `q2proto/`.

### 2. Classic Quake II (`q2`) & Demo (`q2-demo`) ABI, savegame, protocol & module fixes

- **Classic API v1/v2/v3 & upstream `ReadLevel` crash fix (`inc/shared/game3.h`,
  `src/server/game3_proxy/game3_proxy.c`, `src/common/gamedll.c`)**:
  - Added legacy API v1/v2 `game3_export_legacy_t` dispatch alongside v3 and
    fixed a `GMF_CLIENTNUM` overwrite bug.
  - Added `game3_in_read_level` guard fixing an upstream `q2repro`/`game3_proxy`
    cross-process savegame crash where retail `gamex86.dll`'s `ReadLevel` calls
    `gi.linkentity(ent)` before rebasing `g_edicts[i+1].client` and
    `ent->owner`.
  - Added pre-3.20 root-directory `gamex86.dll` fallback in `src/common/gamedll.c`
    strictly after mod dir and `baseq2/` for `q2` and `q2-demo`, preserving
    explicit PE/ELF architecture mismatch diagnostics.
- **Pure retail classic savegame codec (`src/server/save_classic.{h,c}`,
  `src/server/save.c`, `src/server/game.c`, `src/server/server.h`)**:
  - Implements exact bounds-checked retail `server.ssv` (`160 B + N * 256 B`,
    matching observed `E:\Games\Q2TEST\baseq2\save\save0\server.ssv` = `1440 B`)
    and `<map>.sv2` (`137,216 B`) encoding/decoding.
  - Enabled by default for `q2`, `q2-demo`, and `q2-test` (auto-detecting
    `SSV2`/`SAV2` vs retail binary on load); `q2re` `SSV2` save format is
    untouched. Allocated `classic_server_save_t` with `TAG_GENERAL` so
    `Z_LeakTest(TAG_SERVER)` stays clean across `SV_Shutdown`.
- **Protocol `26`–`34` demos & Protocol `34` retail interop
  (`inc/common/q2proto_shared.h`, `src/common/q2proto_shared.c`,
  `src/client/main.c`, `src/client/demo.c`, `src/server/main.c`)**:
  - `Q2PROTO_ParseChallenge` (using `strtoll` for signed and unsigned 32-bit
    challenges) accepts plain retail `3.20` `challenge <num>` responses (without
    `p=`) strictly when the active profile admits `Q2P_PROTOCOL_VANILLA`,
    keeping the `q2proto/` submodule upstream-clean.
  - Fixed an upstream protocol `34` server bug in `src/server/main.c`
    (`SV_PacketEvent`): read 16-bit `RL16(msg_read.data + 8)` when
    `netchan->protocol < PROTOCOL_VERSION_R1Q2` instead of 8-bit
    `msg_read.data[8]`, which previously dropped 255/256 retail Quake II `3.20`
    clients.
  - Fixed legacy `Q2P_PROTOCOL_VANILLA` demo context initialization and mid-demo
    map-change context resets for protocols `26`–`33`.
- **Profile, `mapdb`, HUD & UI polish (`src/common/game_profile.cpp`,
  `src/common/mapdb.c`, `src/client/screen.c`, `src/client/cgame_classic.c`)**:
  - Added `q2-test` (`demo1`..`demo3`), `q2-demo` (`base1`–`base3`, `q2dm1`),
    and `ctf` (`q2ctf1`–`q2ctf8`) `mapdb` fallbacks, `IF_OPTIONAL` crosshair
    handling for `q2-test`, and fixed a pre-existing `cgame_classic.c:678`
    `"string2" || "loc_string2"` typo that broke green `string2` menu text in
    Threewave CTF.

## Automated tests

- **`win32-dev` (`-Dwerror=true`)**: `12 / 12` Meson C/C++ suites PASS
  (including new `q2_classic_compat_tests` and expanded `game_profile_tests`).
- **`win64-dev`**: `12 / 12` Meson C/C++ suites PASS.
- **Python verification suite (`pytest` / direct script run)**: all source,
  doc-link, doc-generation, and roadmap contract tests PASS.

## Live runtime, demo, savegame & bidirectional interop evidence

All windowed runs used `+set vid_fullscreen 0 +set in_enable 0 +set in_nograb 1`,
isolated `.tmp/<task>/` home directories, read-only game directories, and
engine `screenshotpng` captures (no OS screen capture).

| Probe | Build / Arch | Profile / Mod | Renderer / Peer | Outcome (observed) |
| --- | --- | --- | --- | --- |
| `q2-test` auto-detect + `demo1`/`demo2`/`demo3` + weapons/inven | `win32-dev` (x86) | `q2-test` (`auto` -> `q2-test`) | OpenGL + Vulkan (RTX 4060) + `fntech2.ded` | **PASS** — Oct 1997 `E:\Games\Q2TEST\gamex86.dll` ran `demo1`–`demo3`, `give all`/`use shotgun`/`+attack`/`inven`, zero visible orange `Trigger` brushes, OpenAL Soft active. |
| `q2-test` classic saves + real Oct 1997 `save0` | `win32-dev` (x86) | `q2-test` | OpenGL (cross-process) | **PASS** — `save test1` → fresh-process `load test1` passed, and direct `load save0` on real Oct 1997 `E:\Games\Q2TEST\baseq2\save\save0` passed cleanly. |
| `q2-test` Protocol `25` demo (`demos/demo1.dm2`) | `win32-dev` (x86) | `q2-test` | OpenGL | **PASS** — decoded all **582 frames** to completion and rendered `Comm Center` 3D screenshot (`q2test_gl_proto25_demo.png`). |
| `q2` retail `3.20` + mission packs (`baseq2`, `xatrix`, `rogue`, `ctf`) | `win32-dev` (x86) | `q2` (`auto` on `q2Clean`) | OpenGL & Vulkan (RTX 4060) | **PASS** — real retail `gamex86.dll` ran `base1`, `xswamp`, `rmine1`, and `q2ctf1` (Threewave CTF v1.02 team menu with green `string2` text) on both GL and VK with OpenAL Soft. |
| `q2` retail classic saves + malformed rejection | `win32-dev` (x86) | `q2` (`baseq2`) | OpenGL (cross-process) | **PASS** — wrote exact `137,216 B` `base1.sv2` + non-`SSV2` `server.ssv`, cross-process `load slot1` restored shotgun + 100 shells, malformed `badslot` cleanly rejected (`Couldn't read server file.`). |
| `q2` multi-protocol demos (`26`, `32`, `33`, `34`) + record + malformed | `win32-dev` (x86) | `q2` (`baseq2`, `xatrix`, `rogue`) | OpenGL | **PASS** — proto `26` (`demo1.dm2` 687f, `demo2.dm2` 616f), proto `32` (`xdemo1.dm2` 1,452f), proto `33` (`mkuh-dm5tricks.dm2` 1,314f), proto `34` (`rogue` `demo1.dm2` 439f), `record testrec` (`8,272 B`) → `demo testrec.dm2` (11f), malformed `malformed.dm2` rejected cleanly. |
| `q2` archive precedence & corrupt `.pak` handling | `win32-dev` (x86) | `q2` | `fntech2.ded` | **PASS** — `pak6 > pak5`, `.pkz > pak7`, corrupt `pak9.pak` ignored without crash. |
| **Interop Dir A**: `fntech2.exe` client → retail `quake2.exe` dedicated server | `win32-dev` (x86) | `q2` (proto `34`, UDP `27991`) | OpenGL ↔ retail `quake2.exe` (`q2Clean` + Steam Oct 1998 `gamex86.dll`) | **PASS** — parsed plain `challenge <num>`, joined `base1`, exchanged live chat `say fnTech2_client_interop_ok` (verified in client log, retail server log, and `q2_interop_dirA.png`), clean disconnect. |
| **Interop Dir B**: retail `quake2.exe` client → `fntech2.ded.exe` server | `win32-dev` (x86) | `q2` (proto `34`, UDP `27992`) | retail `quake2.exe` ↔ `fntech2.ded.exe` | **PASS** — 16-bit `qport` accepted over proto `34`, precached all assets, printed `RetailQ2Client entered the game` on both peers. |
| `q2-demo` 3.20 subset + root-dir `gamex86.dll` fallback | `win32-dev` (x86) | `q2-demo` (`auto` -> `q2-demo`) | OpenGL & Vulkan (RTX 4060) | **PASS (6/6)** — `auto` marker detection, `mapdb` fallback, `base1` GL/VK, cross-process classic save/load (`demoslot`), proto `26` `demo1.dm2` (687f), and pre-3.20 root-dir `<basedir>/gamex86.dll` fallback on `base2`. |
| `q2re` Win64 non-regression | `win64-dev` (x64) | `q2re` (Steam `rerelease/`) | OpenGL | **PASS** — `RC=0`, `game_x64.dll` loaded `base1`, `save q2re_slot` preserved `SSV2` magic (`b'SSV2'`). |

## Honest limitations and remaining open scope

- **Standalone retail `3.05`–`3.19` point-release DLLs and original standalone
  shareware/demo installers (`3.05`, `3.12`, `3.14`, `3.19`, `3.20`)**: Not
  present locally on the test machine. Protocol `26`–`34` demo playback, API
  v1/v2/v3 dispatch, and pre-3.20 root-dir `gamex86.dll` fallback are verified
  by unit tests, real retail demos (`26`, `32`, `33`, `34`), and a 3.20
  demo-subset fixture, while live probes against original standalone
  `3.05`–`3.19` retail/shareware binary installers remain open in `Q2CL-01`
  and `Q2DT-02`.
- **Full end-to-end retail campaign playthroughs & physical audio/controller
  listening**: Bounded multi-map transitions, mission-pack spawns, cross-process
  saves, and OpenAL Soft initialization are verified; full end-to-end retail
  campaign playthroughs (`baseq2`, `xatrix`, `rogue`) and subjective physical
  audio/controller sessions remain tracked under `Q2CL-01`, `AUD-01`, and
  `INP-01`.
- **Platform breadth**: Linux x64 / Windows x86 CI sign-off remains tracked
  under `PLAT-01`.
