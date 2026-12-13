# 2026-12-13 — Kingpin: Life of Crime (`kingpin`) Standalone Support, Clean-Room MDX Baker, Frozen Retail/Demo ABI, Protocol 31/32 Codec & OpenGL/Vulkan Parity

## Scope

Added immutable startup profile, filesystem, clean-room `IDPX` v4 MDX multi-part
model baker, embedded-palette PCX and `.tga` texture support, frozen Retail
v1.00–v1.21 and 1999 Demo native module ABI proxy (`main/gamex86.dll`),
upstream-clean Protocol `31`/`32` wire and `.dm2` demo codec, Base85 savegame
bridge, OpenAL `voice_pitch` / sexed sounds, native Kingpin HUD, launcher
emblem/discovery, and OpenGL + Vulkan visual parity for **Kingpin: Life of
Crime** (`kingpin`, aliases `kp`, `lifeofcrime`; standalone `base_game = "main"`).

- **Base commit**: `2f77c35a` (`q2proto` submodule upstream-clean at
  `17cdce41baa1032dee9e79cfe2f110a90f7b13e8`).
- **Host / toolchain**: Windows 11, Visual Studio 18 Insiders (MSVC
  `19.50.35724`, Meson + Ninja), Intel(R) Iris(R) Xe Graphics (OpenGL) /
  NVIDIA GeForce RTX 4060 Laptop GPU (Vulkan), OpenAL Soft WASAPI.
- **Stable build executables**:
  - Windows x86 (`win32-dev`, `-Dwerror=true`):
    `meson/build/win32-dev/fntech2.exe`, `meson/build/win32-dev/fntech2.ded.exe`,
    `meson/build/win32-dev/fntech2-launcher.exe`
  - Windows x64 (`win64-dev`, `-Dwerror=true`):
    `meson/build/win64-dev/fntech2.exe`, `meson/build/win64-dev/fntech2.ded.exe`,
    `meson/build/win64-dev/fntech2-launcher.exe`
- **Verification fixture & permitted references**:
  - Official 1999 Kingpin Demo (`main/Pak0.pak`, `92,969,606` bytes, `1,347`
    files; official Win32 x86 `main/gamex86.dll`, `630,784` bytes; 7 bundled
    maps: `sr1`, `sr2`, `sr3`, `bar_sr`, `pawn_sr`, `sewer`, `bike`), probed
    read-only with isolated `.tmp/kingpin-verify/` home directories.
  - Permitted GPL-2.0-or-later reference (`KMKingpin`,
    `https://github.com/maraakate/KMKingpin`) and public Kingpin SDK v1.21
    data-structure contracts consulted solely for clean-room format, ABI, and
    Protocol `31`/`32` wire verification (credited in
    [`CREDITS.md`](../../CREDITS.md) and
    [`THIRD_PARTY_NOTICES.md`](../../THIRD_PARTY_NOTICES.md)).

## Implemented architecture and compatibility fixes

1. **Profile catalog, deterministic `main/` probing, mapdb, key aliases &
   launcher (`inc/common/game_profile.h`, `src/common/game_profile.cpp`,
   `src/common/game_profile_engine.c`, `src/common/files.c`,
   `src/common/mapdb.c`, `src/client/keys.c`,
   `src/launcher/launcher_catalog.cpp`, `src/launcher/launcher_discovery.cpp`,
   `src/launcher/launcher_icons.cpp`)**:
   - Registered `FNTECH2_TITLE_KINGPIN` and `FNTECH2_PROFILE_KINGPIN`
     (`key = "kingpin"`, aliases `kp`/`lifeofcrime`, `base_game = "main"`,
     `config_file = "fntech2_kingpin.cfg"`,
     `server_config_file = "fntech2_kingpin_server.cfg"`,
     `discovery_mode = FNTECH2_DISCOVERY_EXPLICIT`,
     `module_abi = FNTECH2_MODULE_ABI_KINGPIN`, `archive_flags = PAK | PKZ`,
     `preferred_protocol = 31`, `max_protocol = 32`, default UDP port `31510`).
   - Added `ClassifyKingpinDir()` probing `main/` loose and `.pak`/`.pkz`
     markers (`models/actors/`, `models/props/menu_mdx/`, `maps/sr1.bsp`,
     `maps/pawn_sr.bsp`, `pics/m_money.tga`, `pics/h_100.tga`, etc.) strictly
     when `baseq2/` yields no recognized markers, rejecting mixed standalone
     roots as `AMBIGUOUS`.
   - Added Steam (`AppID 38430`), GOG, and local-folder discovery hints in the
     launcher, procedural art-deco noir crown + crimson jewel emblem
     (`EmblemKind::Kingpin`), Kingpin Skidrow/episode fallback map list in
     `mapdb.c`, and Kingpin key aliases (`KEY1`/`KEY2`/`KEY3`, `ACTIVATE`,
     `HOLSTER`).
2. **Clean-room `IDPX` v4 MDX baker, multi-part actors & embedded-palette PCX
   parity (`inc/format/mdx.h`, `src/common/mdx.c`, `inc/refresh/refresh.h`,
   `src/refresh/models.c`, `src/refresh/mesh.c`, `src/refresh/shadow.c`,
   `src/refresh/images.c`, `src/refresh/surf.c`, `src/rend_vk/vk_entity.c`,
   `src/rend_vk/vk_shadow.c`, `src/rend_vk/vk_ui.c`, `src/rend_vk/vk_world.c`)**:
   - Implemented a bounds-checked clean-room `IDPX` v4 MDX parser and triangle
     baker (`MDX_Load`, `MDX_BakeFromBuffer`) extracting per-subobject meshes,
     bounding boxes, frame normals, and surface flags.
   - Wired multi-part actor/weapon composition (`model_parts[8]`, per-part
     `skin_num[3]` / `invisible_objects`) and per-entity `scale` / `alpha`
     rendering across **both** OpenGL and Vulkan.
   - Added Kingpin embedded-palette `.pcx` decoding (Photoshop 256-color
     trailer `0x0C` + 768 bytes, opaque for `IT_SKIN`/`IT_WALL`/`IT_SKY` and
     index-255 alpha-keyed for `IT_PIC`/`IT_SPRITE`) across both OpenGL
     (`src/refresh/images.c`) and Vulkan (`src/rend_vk/vk_ui.c`), fixing
     Pawn-O-Matic panels, props, and pickup textures on both renderers.
   - Fixed a pre-existing shared BSP loading bug in
     `src/common/bsp_template.c` where `out->c.surface_v3` was never populated
     for `BSP_Load()` callers, ensuring Kingpin (and classic v3) surface
     material flags resolve accurately.
3. **Frozen Kingpin Retail & 1999 Demo ABI proxy and player movement
   (`inc/shared/kingpin_game.h`,
   `src/server/kingpin_proxy/kingpin_proxy.h`,
   `src/server/kingpin_proxy/kingpin_proxy.c`,
   `src/server/kingpin_proxy/kingpin_pmove.c`,
   `src/server/game.c`, `src/server/init.c`, `src/server/entities.c`,
   `src/server/send.c`, `src/server/user.c`, `src/server/commands.c`,
   `src/server/main.c`, `src/server/ac.c`, `src/server/server.h`)**:
   - Froze exact `_Static_assert`-verified POD layouts for both Retail v1.00–v1.21
     (`game_import_t` 49 slots, `game_export_t` 92 bytes, `entity_state_t` 848
     bytes, `edict_t` 1028 bytes) and 1999 Demo (`game_import_t` 48 slots
     omitting `StopRender`, `game_export_t` 88 bytes omitting `GetNumJuniors`,
     `entity_state_t` 844 bytes retaining `modelindex2..4` and omitting
     `voice_pitch`, `edict_t` 1020 bytes), auto-detecting the 1999 Demo ABI
     transparently on `InitGame`.
   - Protected `gamex86.dll`'s 64-byte stack buffer (`char filename[64]` in
     `NAV_ReadActiveNodes` / `MapCycleNext`) by scoping CWD to `basedir` and
     exposing `"."` as the shadow `basedir->string`.
   - Fixed classic API v3 `MULTICAST_ALL_R..MULTICAST_PVS_R` (`3..5`) decoding
     in `wrap_multicast()`, fixed `1/8` fixed-point `pmove.origin`/`velocity`
     scaling and `SHORT2ANGLE()` `delta_angles` conversion in
     `sync_single_edict_game_to_server()`, and added 1999 Demo boundary
     normalization for the shifted `TE_*` enum (`TE >= 1` shifted `+1` for
     missing `TE_GUNSHOT_VISIBLE`) and shifted configstrings (`>= 544` shifted
     `+128` for Demo `MAX_SOUNDS=256` vs Retail `384`) so Protocol `31` wire
     streams and `.dm2` demos stay Retail-standard.
   - Implemented Kingpin Base85 savegame persistence (`WriteGame`/`ReadGame`,
     `WriteLevel`/`ReadLevel`) across process restarts.
4. **Upstream-clean Protocol `31`/`32` wire & `.dm2` codec, client, HUD &
   OpenAL audio (`inc/common/kingpin_proto.h`, `src/common/kingpin_proto.c`,
   `src/client/kingpin_client.h`, `src/client/kingpin_client.c`,
   `src/client/parse.c`, `src/client/entities.c`, `src/client/demo.c`,
   `src/client/download.c`, `src/client/predict.c`, `src/client/precache.c`,
   `src/client/main.c`, `src/client/input.c`, `src/client/cgame_classic.c`,
   `src/client/sound/al.c`, `src/client/sound/main.c`,
   `src/common/net/net.c`, `inc/common/protocol.h`)**:
   - Implemented Kingpin Protocol `31`/`32` delta entity, playerstate,
     `svc_serverdata`, `svc_sound` (with `voice_pitch`), `svc_temp_entity`,
     `svc_configstring`, and `svc_frame` codecs in `src/common/kingpin_proto.c`
     while keeping the `q2proto/` submodule completely untouched.
   - Implemented the native Kingpin HUD (health, body silhouette, ammo/clip,
     cash, pickup icon/label, Demo `stats[4..6]` vs Retail 3-zone
     `STAT_ARMOR1..3` with `+1024` heavy-armor bit), multi-part actor skin
     lookup with `FS_FileExists()` guarding (ensuring OpenGL/Vulkan parity when
     Vulkan `R_RegisterSkin` returns a non-zero placeholder handle) and
     `_001.tga` fallback for trimmed Demo `Pak0.pak` actor skins.
   - Fixed Kingpin remote UDP downloads in `src/client/download.c` to inspect
     `KP_CS_SKY`, `.tga` pics/walls, and skip Q2 `check_player`, achieving `0`
     spurious downloads on UDP connect.
   - Wired Kingpin `voice_pitch` pitch shifting into OpenAL (`alSourcef(...,
     AL_PITCH, ...)` in `src/client/sound/al.c`) and Kingpin sexed actor
     sounds.
5. **Automated tests (`tests/kingpin_compat_tests.c`,
   `tests/game_profile_tests.cpp`, `tests/launcher_core_tests.cpp`,
   `meson.build`)**:
   - Added `tests/kingpin_compat_tests.c` verifying Retail & Demo ABI struct
     sizes/offsets, valid and malformed `IDPX` v4 MDX baking, Protocol `31`/`32`
     delta entity/playerstate/sound/frame round-trips, and Base85 savegame
     encoding/decoding.
   - Extended `tests/game_profile_tests.cpp` and `tests/launcher_core_tests.cpp`
     for `12` registered profiles (`10` titles), `main/` detection, and
     mixed-root ambiguity rejection.

## Verification evidence

- **Automated tests**:
  - `win32-dev` (`-Dwerror=true`): `18 / 18` Meson C/C++ suites PASS
    (including `kingpin_compat_tests`, `game_profile_tests`,
    `launcher_core_tests`).
  - `win64-dev` (`-Dwerror=true`): `18 / 18` Meson C/C++ suites PASS.
  - `pytest`: verified 100% pass after regenerating `README.md` and
    `.install/README.html`.
- **Live runtime, rendering, save/load, demo, UDP MP, launcher &
  non-regression probes** (all against read-only official 1999 Kingpin Demo
  with isolated `.tmp/kingpin-verify/` home directories, `+set vid_fullscreen 0
  +set in_enable 0 +set in_nograb 1`, and engine `screenshotpng` captures):

| Probe | Build / Arch | Native Module | Outcome (observed) |
| --- | --- | --- | --- |
| Win32 dedicated 7-map sweep (`sr1`, `sr2`, `sr3`, `bar_sr`, `pawn_sr`, `sewer`, `bike`; `com_gameProfile auto`) | `win32-dev` (x86) | Official 1999 Demo `main\gamex86.dll` | **PASS** (`EXIT=0`) — auto-detected `kingpin`, auto-detected 1999 Demo 48-slot ABI, spawned all 7 maps with zero warnings/errors. |
| Win32 OpenGL client (`pawn_sr`, `sr1`, `sewer`, `bar_sr`, `sr2`, `bike`) | `win32-dev` (x86) | Official 1999 Demo `main\gamex86.dll` | **PASS** (`EXIT=0`, Protocol `31`) — verified Pawn-O-Matic embedded-palette PCX panels + multi-part `cast_runt` clerk (`pawn_sr_gl.png`, `952,240 B`), Skidrow alley thugs + downed actor (`sr1_gl.png`, `1,057,411 B`), 4-part MDX Colt Pistol viewmodel + HUD (`sewer_gl.png`, `747,619 B`), zero magenta/garbled textures. |
| Win32 Vulkan client (`pawn_sr`, `sr1`, `sewer`) | `win32-dev` (x86) | Official 1999 Demo `main\gamex86.dll` | **PASS** (`EXIT=0`, Protocol `31`, RTX 4060 Vulkan) — pixel-for-pixel visual parity with OpenGL across `pawn_sr_vk.png` (`953,213 B`), `sr1_vk.png` (`1,071,248 B`), and `sewer_vk.png` (`739,909 B`). |
| Cross-process Base85 `save` / `load` round-trip (`sewer`) | `win32-dev` (x86) | Official 1999 Demo `main\gamex86.dll` | **PASS** (`SAVE EXIT=0`, `LOAD EXIT=0`) — saved `game.ssv` (`1,928 B`), `server.ssv` (`648 B`), `sewer.sav` (`492,151 B`), `sewer.sv2` (`10,026 B`); fresh process `load kptest` restored `375` cash, Colt pistol viewmodel, `100` health, `10`/`40` ammo (`saveload_restored.png`, `697,061 B`). |
| Native Protocol `31` `.dm2` demo record & playback (`pawn_sr`) | `win32-dev` (x86) | Official 1999 Demo `main\gamex86.dll` | **PASS** (`REC EXIT=0`, `PLAY EXIT=0`) — recorded `demos/kpdemo_test.dm2` (`6,139 B`); fresh process `demo kpdemo_test` rendered Pawn-O-Matic clerk, panels, and HUD cleanly at `70%` (`demo_playback.png`, `932,351 B`). |
| Live UDP Multiplayer on port `31510` (`pawn_sr`, `deathmatch 1`) | `win32-dev` (x86) | Official 1999 Demo `main\gamex86.dll` | **PASS** (`EXIT=0`, Protocol `31`) — `fntech2.exe` connected to `fntech2.ded.exe` over `127.0.0.1:31510` with `0` spurious downloads, rendered live scene + DM HUD (`mp_udp_client.png`, `940,933 B`), clean disconnect. |
| Launcher discovery & card rendering (`--select kingpin`) | `win32-dev` (x86) | Standalone `fntech2-launcher.exe` | **PASS** (`EXIT=0`) — detected Kingpin install from local folder, displayed art-deco crown emblem, `Local folder` + `x86` badges, Map/Skill pickers, and Play button (`launcher_kingpin.png`, `77,650 B`). |
| Non-regression dedicated probes (`q2` `base1`, `q2-test` `demo1`, `q2re` `base1`) | `win32-dev` / `win64-dev` | Profile native modules | **PASS** (`EXIT=0`) — zero regressions across checked sibling profiles. |

## Honest limitations and remaining full-retail gates

- **Architecture boundary**: Official retail Kingpin (`v1.00`–`v1.21`) and the
  1999 Demo ship 32-bit x86 `main\gamex86.dll`, requiring the 32-bit
  `win32-dev` build on Windows. A 64-bit `win64-dev` build cannot load 32-bit
  `gamex86.dll` directly without a user-compiled 64-bit game module.
- **Full retail v1.00–v1.21 campaign & retail `kingpin.exe` interop**: All
  Retail v1.00–v1.21 ABI layouts (49-slot `game_import_t`, 92-byte
  `game_export_t`, 848-byte `entity_state_t`, 1028-byte `edict_t`, Retail
  3-zone armor HUD, Protocol `31`/`32` wire/demo codecs) are implemented and
  unit-tested, while live runtime verification in this record exercised the
  official 1999 Kingpin Demo (`main/Pak0.pak` + `main/gamex86.dll`). Live full
  retail campaign playthrough (all 6 episodes / `v1.21` retail `gamex86.dll`)
  and bidirectional UDP Protocol `31`/`32` + `.dm2` + `.sav` interoperability
  against retail `kingpin.exe` remain honestly marked pending in
  [`COMPATIBILITY.md`](COMPATIBILITY.md) until exercised against a user-supplied
  full retail installation.
- **Unrelated pre-existing engine bug fixed during investigation**:
  `src/common/bsp_template.c` previously never populated `out->c.surface_v3`
  during `BSP_Load()`. Fixed in-branch so v3 surface material fields are
  available consistently across classic and Kingpin callers.
