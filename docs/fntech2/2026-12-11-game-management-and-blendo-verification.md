# 2026-12-11 — Unified game management, native launcher & Blendo Games (`gravitybone` / `tfol`) verification

Machine-readable companion:
[`2026-12-11-game-management-and-blendo-verification.json`](2026-12-11-game-management-and-blendo-verification.json).

## Summary

Implemented a unified, immutable game management system modeled after
[fnTech3](https://github.com/themuffinator/fnTech3) (`0e007edab1cab21a785e3505b11188ab3641eef3`),
a standalone native SDL3 + Dear ImGui launcher (`fntech2-launcher`), and full
engine support for Blendo Games' **Gravity Bone** (`gravitybone`) and **Thirty
Flights of Loving** (`tfol`) across the KMQuake2 server game ABI proxy, `.pk3`
VFS mounting, OGG music & `.roq`/`.cin` cinematics, Blendo client HUD/menus/
effects, and shared KMQuake2 `.script` material rendering on both **OpenGL**
and **Vulkan**.

## Key implementation facts

### 1. Unified game management system (`inc/common/game_manager.h`, `src/common/game_profile.cpp`)

- Registered six immutable startup profiles selected once before filesystem
  initialization (`Com_InitGameProfile()` -> `FS_Init()` ->
  `Com_LockGameProfileCvars()`):
  - `q2` (`quake2`) — classic retail Quake II (`3.05`–`3.20`/`3.21` + mission packs)
  - `q2-demo` (`q2demo`) — official Quake II shareware/demo releases
  - `q2-test` (`q2test`) — October 1997 pre-release `q2test`
  - `q2re` (`quake2re`) — 2023 Nightdive / id Software Quake II Rerelease
  - `gravitybone` (`gb`) — Blendo Games' *Gravity Bone* (2008, KMQuake2)
  - `tfol` (`thirtyflightsofloving`) — Blendo Games' *Thirty Flights of Loving* (2012, KMQuake2)
- Added deterministic archive-marker probing (`Com_ProbeGameProfileMarkers`)
  inspecting `.pak`/`.pk3`/`.kpf` contents and directory layout when
  `com_gameProfile` is `auto`, rejecting contradictory or unknown directories
  with an actionable error.
- Extended per-profile immutable contracts (`fntech2_game_profile_t`):
  executable identity, archive order (`.pak`, `.pkz`, `.pk3`, `.kpf`),
  per-profile config file (`fntech2config.cfg`, `fntech2_gb.cfg`,
  `fntech2_tfol.cfg`, etc.), native module ABI family (`q2-classic`,
  `q2-rerelease`, `kmq2-gravitybone`, `kmq2-tfol`), architecture requirements,
  `single_player_only` policy, and Steam/GOG/Xbox discovery metadata.
- Enforced `single_player_only` (`deathmatch 0`, `coop 0`) in `src/server/init.c`
  and `src/server/main.c` so headless dedicated probes and single-player runs
  never trigger Lazarus deathmatch-spawn loops on single-player-only maps.

### 2. Native SDL3 + Dear ImGui launcher (`src/launcher/`, `-Dbuild-launcher`)

- Built `fntech2-launcher` (Windows x64 & Windows x86) on SDL3 + Dear ImGui
  `v1.92.9b` (MIT, via `subprojects/imgui.wrap` + `subprojects/packagefiles/imgui/meson.build`),
  adapted from [fnTech3](https://github.com/themuffinator/fnTech3)'s launcher
  architecture with id Tech 2 branding, Steam (`libraryfolders.vdf` /
  `appmanifest_*.acf`), GOG, Xbox, local, and manual directory discovery.
- Features dark and light themes, instant profile/mod filtering, custom
  per-profile icon artwork (including the Gravity Bone viewfinder icon),
  honest native-module architecture gating (`READY TO PLAY` vs.
  `NOT PLAYABLE IN THIS BUILD` with `Needs x86` / `Needs x64` badges), and
  `--screenshot` / `--theme` / `--size WxH` CLI verification support.

### 3. Blendo Games (`gravitybone` & `tfol`) engine support

- **Isolated KMQuake2 server game proxy** (`inc/shared/kmq2_game.h`,
  `src/server/kmq2_proxy/{kmq2_proxy.h,kmq2_pmove.c,kmq2_proxy.c}`):
  - Freezes exact KMQuake2/Blendo POD layouts verified with `_Static_assert`
    against upstream GPL headers: `kmq2_pmove_state_t` (32 bytes, `LARGE_MAP_SIZE`
    32-bit `int origin[3]`), `kmq2_entity_state_t` (104 bytes, `alpha` at offset
    80, `effects` at offset 84), `kmq2_player_state_t` (672 bytes, `gunskin` at
    100, `maxspeed` at 116, `stats[256]` at 160), and `kmq2_cvar_t`
    (`default_string` plus TFoL `integer` & `description` tail).
  - Implements all 47 Gravity Bone and 59 TFoL `game_import_t` slots, including
    `AddCommandString`, `LoadFile`, `FreeFile`, `ListPak`, `OpenFile`, `CloseFile`,
    `FRead`, `FWrite`, `FSeek` (`KMQ2_FS_SEEK_CUR=0`, `KMQ2_FS_SEEK_SET=1`,
    `KMQ2_FS_SEEK_END=2`), `FTell`, `FLength`, `FFlush`, `LARGE_MAP_SIZE` +
    4× fly `Kmq2_Pmove`, `svc_fog` (21 -> 27) translation, and custom temp-entity
    tunneling.
  - Guards `wrap_linkentity` during `ReadLevel` (`in_read_level`) so deserialized
    edicts with un-patched `client` pointers are not dereferenced before the
    game module finishes its fixup loop.
- **VFS audio, cinematics, client HUD, menus & mapdb**:
  - `.pk3` mounting (`src/common/files.c`), VFS-backed OGG music (`src/client/sound/ogg.c`,
    including TFoL `_intro.ogg` -> loop transitions), and FFmpeg `.roq`/`.cin`
    streaming (`src/client/cin.c`, enabling `roq_decoder`, `roq_dpcm_decoder`,
    and `roq_demuxer` in `meson.build`).
  - Blendo client HUD (`STAT_HINTTITLE`, `STAT_WEAPBOX`, `STAT_ATTACHMENT1/2`,
    `STAT_GUNARMS`, vignette, letterbox, `ch1.tga` crosshair default/fallback,
    profile-specific loading screen), Blendo temp entities (`TE_BLOODCOUGH`,
    `TE_SHRED`, `TE_HEATBEAM`, freon/wineglass effects), and Blendo main menu
    adaptation (proportional plaque scaling, unclipped text fallback,
    `single_player_only` multiplayer item hiding).
- **Shared KMQuake2 `.script` materials across OpenGL & Vulkan**:
  - Added `inc/common/kmq2_script.h` and `src/common/kmq2_script.c` parsed once
    and consumed by both OpenGL (`src/refresh/{gl.h,images.c,models.c,main.c,mesh.c}`)
    and Vulkan (`src/rend_vk/{vk_ui.c,vk_entity.c}`), alongside `RF_TRANS_ADDITIVE`,
    `RF_ENVMAP`, and `RF_MIRRORMODEL` render-flag parity.
- **Upstream `q2repro` extended-configstring client fixes**:
  - Resized `cl.configstrings`, `cl.baseconfigstrings`, `cl.configstring_mem`,
    `cl.dcs`, `CL_Configstrings_init()`, and `src/client/demo.c` from
    `MAX_CONFIGSTRINGS` / `MAX_IMAGES` (512) to `MAX_MAX_CONFIGSTRINGS` /
    `MAX_IMAGES_EX` (2048) to eliminate `CL_ParseConfigstring` NULL crashes on
    `cs_remap_q2pro_new`.
  - Guarded `CL_PrepRefresh` weapon-wheel and shadowlight loops
    (`src/client/precache.c`) on `cl.csr.max_wheelitems > 0` /
    `cl.csr.max_shadowlights > 0` and `< cl.csr.end`.

## Verification

- **Host environment**: Windows 11, GPU `Intel(R) Iris(R) Xe Graphics`, both
  Windows x64 (`System32\vulkan-1.dll`) and Windows x86 (`SysWOW64\vulkan-1.dll`).
- **Base commit**: `84cda9417962c2e216170d7e89990390a0a5292e`.
- **Clean builds & Meson unit tests**:
  - `meson/build/win64-dev` (x86_64, MSVC `19.50.35724`): `fntech2.exe`,
    `fntech2.ded.exe`, `fntech2-launcher.exe`, and **10/10** `meson test`
    passing (`libpng:pngtest`, `aspect_tests`, `game_profile_tests`,
    `launcher_core_tests`, `kmq2_abi_tests`, `sdl3_tests`, `renderer_tests`,
    `bot_core_tests`, `bot_nav_tests`, `bot_combat_tests`).
  - `meson/build/win32-dev` (x86, MSVC `19.44.35222`, `-Dwerror=true`):
    `fntech2.exe`, `fntech2.ded.exe`, `fntech2-launcher.exe`, and **10/10**
    `meson test` passing.
- **Python suite (`python -m pytest`)**: **44/44 passed** (`aspect_source_tests`,
  `docs_links_tests`, `game_profile_source_tests`, `generate_docs_tests`,
  `q2repro_fixes_source_tests`, `renderer_source_tests`,
  `roadmap_contract_tests`, `sdl3_source_tests`, `wheel_dof_source_tests`).
- **Native launcher UI visual verification**:
  - Verified `fntech2-launcher.exe` screenshots on Win64 (`1280x820` dark,
    `1280x820` light, `1280x1200` dark showing `NOT PLAYABLE IN THIS BUILD` +
    `Needs x86` on Gravity Bone and classic Q2) and Win32 (`1280x820` dark
    showing Gravity Bone ready to play with custom viewfinder icon).
- **Live retail Gravity Bone verification** (read-only retail install, Windows
  x86 `win32-dev`, retail `kmq2gamex86.dll` & `baseq2/pak0.pk3` (544 files),
  isolated `+set homedir .tmp/...`, windowed `1280x720`, `+set vid_fullscreen 0`):
  - **Headless (`fntech2.ded.exe`)**: Mounted `pak0.pk3`, loaded retail
    `kmq2gamex86.dll`, spawned `parlo1` and `hof1`, exited `0`.
  - **OpenGL (`r_renderer opengl`)**: Verified `parlo1` (ballroom, guests,
    wrought-iron gate, vignette, letterbox, transparent `STAT_HINTTITLE`,
    `music/elena.ogg`), `hof1` (`ch1.tga` crosshair), `menu_main` (scaled
    plaque, unclipped `OPTIONS`, multiplayer hidden), `map b01.roq+hof1`
    (`video/b01.roq` 512×512 @ 30fps + `roq_dpcm` audio -> seamless `hof1`
    launch with `STAT_WEAPBOX` + viewmodel), and cross-process `save gbtest` ->
    `load gbtest` round-trip (`ExitCode=0`).
  - **Vulkan (`r_renderer vulkan`)**: Verified visual parity with OpenGL across
    `parlo1`, `hof1`, `menu_main`, and in-session `save`/`load` round-trip
    (`ExitCode=0`).
- **Live 64-bit Thirty Flights of Loving ABI probe** (`win64-dev/fntech2.ded.exe`):
  - Compiled a disposable 64-bit `kmq2gamex64.dll` directly against upstream GPL
    TFoL headers (`game/q_shared.h`, `game/game.h`) with a synthetic `pak0.pk3`
    containing `music/barsong.ogg` and `video/blank.cin`.
  - Launched with `+set com_gameProfile auto +set commentary 1`: auto-detected
    `tfol`, loaded 64-bit `kmq2gamex64.dll`, verified all 59 non-NULL
    `game_import_t` slots, `sizeof(entity_state_t)==104`,
    `sizeof(player_state_t)==672`, `cvar_t` tail (`commentary->integer==1`),
    `LoadFile`, `ListPak`, `OpenFile`/`FWrite`/`FRead`/`FSeek(CUR=0,SET=1,END=2)`/
    `FTell`, `LARGE_MAP_SIZE` + 4× fly `Pmove`, `svc_fog`, and custom TE
    tunneling (`TE_BLOODCOUGH`, `TE_SHRED`, `TE_HEATBEAM`), exiting `0`.
- **Non-regression probes** (windowed `1280x720`, OpenGL, isolated `homedir`):
  - `q2re` (`base1`, Win64 retail `game_x64.dll`): rendered cleanly, `ExitCode=0`.
  - Classic `q2` (`base1`, Win32 retail `gamex86.dll`): rendered cleanly, `ExitCode=0`.

## Scope & limits

- **Gravity Bone savegame relocation note**: Retail 2008 Gravity Bone's
  `kmq2gamex86.dll` (`g_save.c`) serializes raw un-relocated callback pointers
  in some edict fields. In-session `save`/`load` works on both OpenGL and
  Vulkan, and cross-process `load` succeeds when the DLL loads at the same base
  address, but cross-process loading fails if Windows ASLR or a Vulkan ICD
  relocates `kmq2gamex86.dll`. Upstream TFoL resolved this with
  `SAVEGAME_USE_FUNCTION_TABLE`.
- **Thirty Flights of Loving retail asset verification**: No local retail TFoL
  installation was present on this machine during this run. Live retail TFoL
  campaign, commentary mode, 45 RPM LP loading screen, `_intro.ogg` music
  transitions, and retail DLL execution remain **OPEN** in
  [`COMPATIBILITY.md`](COMPATIBILITY.md) pending a legitimate user-supplied
  installation.
- **Gravity Bone remaining open items**: Full interactive end-to-end campaign
  playthrough (viewfinder camera captures, freon/wineglass TEs, audio mix)
  remains `PARTIAL`.
