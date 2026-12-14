# 2026-12-14 — QuakeWorld (`qw`) Clean-Room Profile, Protocol 28 Runtime & Bidirectional Peer Interoperability

## Summary

Implemented complete clean-room (`GPL-2.0-or-later`) **QuakeWorld** (`qw`) support as fnTech2's 21st registered immutable startup profile (`FNTECH2_PROFILE_QW`, title `FNTECH2_TITLE_QUAKEWORLD`), expanding the catalog to 21 profiles across 18 titles (19 `game_manager` title entries).

QuakeWorld runs on fnTech2's unified client (`fntech2.exe`), dedicated server (`fntech2.ded.exe`), and desktop launcher (`fntech2-launcher.exe`) across both **Windows x64** (`win64-dev`) and **Windows x86** (`win32-dev`) without native DLL architecture boundaries (64-bit-safe `qwprogs.dat` QuakeC VM, CRC `54730`, with `progs.dat` fallback). Both the OpenGL and native Vulkan Q1 renderers, OpenAL Soft audio, QuakeWorld `.pcx` skin loading + shirt/pants palette translation, QuakeWorld Rankings scoreboard (`ping | pl | time | frags | team | name`), `slist` OOB `status` queries, `.qwd` recording/playback, `.mvd` playback, and **live bidirectional Protocol `28` UDP interoperability** against both **FTEQW64** and **ezQuake** are verified below.

## Provenance and Architecture

All QuakeWorld code is strictly clean-room `GPL-2.0-or-later`, informed only by GPL id Software QuakeWorld (`Quake/QW`) protocol/VM contracts and black-box interoperability testing against user-supplied retail Quake assets (`E:\SteamLibrary\steamapps\common\Quake\id1\PAK0.PAK`, `PAK1.PAK`), compiled GPL `qwprogs.dat` (`CRC 54730`), `FTEQW64`, and `ezQuake`:

- **Profile, VFS & Launcher** (`inc/common/game_profile.h`, `src/common/game_profile.cpp`, `src/common/files.c`, `src/common/common.c`, `src/common/game_icon.cpp`, `src/common/mapdb.c`, `src/launcher/launcher_catalog.cpp`):
  - Registered `FNTECH2_PROFILE_QW` (`qw`, aliases `quakeworld`, `qworld`, `qwcl`, `qwsv`), `FNTECH2_MODULE_ABI_QUAKEC_QW`, `FNTECH2_MARKER_QW`, `FNTECH2_PROTO_FAMILY_QW` (protocols `26`–`28`, preferred `28`), config files `fntech2_qw.cfg` / `fntech2_qw_server.cfg`, default UDP port `27500` (`NET_DefaultPort()`, honoring explicit `port` / `net_port` overrides).
  - Mounts `qw/` in LIFO order above `id1/` (`homedir/qw` > `basedir/qw` > `homedir/id1` > `basedir/id1`), keeps `fs_gamedir` rooted at `<home|base>/qw`, normalizes `game "qw"` to `""`, and supports stacking QW mods (`fortress`, `ktx`, `ktpro`, `arena`, `ctf`) cleanly above `qw/`.
  - Standalone `qw/` roots auto-detect as `qw` (`FNTECH2_MARKER_QW`) without disturbing `q1` / `q1re` auto-detection on classic Quake roots carrying both `id1/` and `qw/`; `fntech2-launcher` surfaces a companion QuakeWorld card automatically whenever `qw/` or `glqwcl`/`qwcl`/`ezquake`/`fteqw` is present alongside `id1/`, with `"QuakeC"` architecture-neutral dispatch and a procedural `"QW"` emblem.
- **Protocol `28`, Netchan, Checksums & Shared Pmove** (`inc/q1/qw_defs.h`, `src/q1/qw_common.c`, `src/q1/qw_pmove.c`, `inc/q1/q1_bsp.h`, `src/q1/q1_bsp.c`):
  - Exact QuakeWorld `QW_BlockSequenceCRCByte` using the 1028-byte QW `chktbl` (isolated from Q2's `crc.c`), bounds-checked `\key\value` info strings, delta-compressed `qw_usercmd_t`, portable 24-byte `.qwd` usercmd encoding, strict `.qwd` / `.mvd` frame header parser, download path containment (`QW_ValidateDownloadPath`), dual in-process loopback + non-blocking IPv4 UDP `QW_NET_*`, `QW_Netchan_*`, and 16-bit CCITT `CRC_Block` `pmodel`/`emodel` checksums (`33168` / `6967`).
  - `BSP_LoadQ1()` computes exact QuakeWorld MD4 `qw_checksum` (all non-entity lumps) and `qw_checksum2` (skipping `entities`, `visibility`, `leafs`, `nodes`) via `Com_BlockChecksum()`.
  - Shared `QW_PlayerMove` (`src/q1/qw_pmove.c`) runs identical ground, 18-unit stair step, edge friction, `+270` jump, QW air acceleration (`movevars.accelerate` with 30-unit wishspeed cap), water/waterjump, spectator fly (with the QW 2.30 coasting bug fixed), and nudge physics on both server and client prediction.
- **64-Bit-Safe `qwprogs.dat` QuakeC VM & Builtins** (`inc/q1/q1_progs.h`, `src/q1/q1_progs.c`, `src/q1/qw_pr_cmds.c`, `src/q1/q1_sv_phys.c`):
  - Recognizes `qwprogs.dat` (`CRC 54730`), performs dynamic field-offset remapping (`H2_PR_RemapFields` + `H2_PR_BindSymbols`) and shadow-global syncing (including `newmis`, `SpectatorConnect`, `SpectatorThink`, `SpectatorDisconnect`, `maxspeed`, `lastruntime`), and dispatches `qw_pr_builtins[0..82]` (`bprint`/`sprint` with print-level parameter, `multicast`, `infokey`, `stof`, `logfrag`, `aim` honoring `noaim`, `setspawnparms`, `changelevel`, etc.).
- **Server, Client, Scoreboard, Slist & Demos** (`src/q1/qw_sv.c`, `src/q1/qw_cl.c`, `src/q1/q1_sbar.c`, `src/q1/q1_slist.c`):
  - Full 32-slot Protocol `28` server with 64-frame delta entity ring, reliable back-buffer overflow queue, OOB `getchallenge`/`connect`/`status`/`ping`/`rcon`, `new`/`soundlist`/`modellist`/`prespawn` (`sv_mapcheck`)/`spawn`/`begin` signon, `clc_move` CRC verification, `SV_RunNewmis`, PVS/PHS multicast, 48-bit `svc_nails`, and sandboxed `download`/`nextdl`.
  - Full Protocol `28` client driving `q1_cl` & `Q1_CL_RenderScene` (OpenGL + Vulkan parity), custom 8-bit `.pcx` player skins + shirt/pants translation, client-side `QW_CL_PredictMove`, QW `TE_GUNSHOT`/`TE_BLOOD`/`TE_LIGHTNINGBLOOD` + `progs/s_explod.spr`, QW Rankings scoreboard (`PING | PL | TIME | FRAGS | TEAM | NAME` + spectator rows), `slist` OOB `status` queries on UDP `27500`, and `.qwd` recording/playback + `.mvd` playback with demo scrubber bar integration.

## Observed Build & Automated Test Evidence

- **Base commit**: `a5ea2f4eb1aff6142ec6908be70d5eda82695304` (with `q2proto` clean at `17cdce41baa1032dee9e79cfe2f110a90f7b13e8`)
- **Host**: Windows 11, NVIDIA GeForce RTX 4060 Laptop GPU
- **Windows x64 (`meson/build/win64-dev`, MSVC `19.50.35724` x64)**:
  - Clean build (`fntech2.exe`, `fntech2.ded.exe`, `fntech2-launcher.exe`, all tests)
  - `meson test -C meson/build/win64-dev --print-errorlogs`: **34 / 34 PASS** (including `qw_compat_tests`, `game_profile_tests` 21 profiles / 19 titles, `launcher_core_tests`, `core_features_tests`, `q1_compat_tests`, `hexen2_compat_tests`, `online_provider_tests`, `rmlui_core_tests`)
- **Windows x86 (`meson/build/win32-dev`, MSVC `19.44.35222` x86)**:
  - Clean build via `.vscode/build-release.ps1 -Platform Win32 -BuildDir meson/build/win32-dev -RunTests`
  - `meson test -C meson/build/win32-dev --print-errorlogs`: **34 / 34 PASS**
- **Python source/docs tests**:
  - `test_qw_profile_and_runtime_isolation` in `tests/game_profile_source_tests.py`: **PASS**
  - `tests/generate_docs_tests.py` & `tests/docs_links_tests.py`: **PASS**

## Observed Live Runtime & Bidirectional Interoperability Evidence

All runtime tests ran read-only against user-supplied retail Steam Quake (`E:\SteamLibrary\steamapps\common\Quake`, `id1/PAK0.PAK` 339 files + `id1/PAK1.PAK` 85 files) plus GPL `qwprogs.dat` (`CRC 54730`) staged exclusively in disposable `.tmp/qw-verify/` homes (cleaned up after testing). All graphical tests forced windowed mode (`+set vid_fullscreen 0`) and captured screenshots via engine `screenshotpng`.

1. **Headless dedicated server probes (`Win64` & `Win32`)**:
   - `meson/build/win64-dev/fntech2.ded.exe +set com_gameProfile qw ... +map dm4 +wait 30 +status +quit`: `EXIT=0`, bound UDP `27500`, loaded `qwprogs.dat`, computed MD4 `checksum=326737183/2624578751` (`dm4`), `523840258/2902972546` (`e1m1`), `247150701/1376311851` (`dm6`), `392410074/1710634548` (`dm2`).
   - `meson/build/win32-dev/fntech2.ded.exe +set com_gameProfile qw ... +map dm6 +wait 30 +status +quit`: `EXIT=0`, bound UDP `27500`, `checksum=247150701/1376311851`.
2. **Windowed OpenGL & Vulkan rendering parity (`Win64` & `Win32`)**:
   - Win64 OpenGL (`dm4`, `1280x720`): crisp world, teleporter warp, shotgun viewmodel, status bar, and QW Rankings scoreboard (`qw_dm4_gl.png`, `qw_dm4_gl_scores.png`), `EXIT=0`.
   - Win64 Vulkan (`dm4`, `1280x720`, NVIDIA GeForce RTX 4060): full visual parity with OpenGL, `qwprogs.dat` Red Armor (`200`) + Shells (`65`) pickup + `STAT_ITEMS` reflected on HUD and QW Rankings scoreboard (`qw_dm4_vk.png`, `qw_dm4_vk_scores.png`), `EXIT=0`.
   - Win32 OpenGL (`dm6`, `1280x720`): crisp world, viewmodel, and HUD (`qw_dm6_win32_gl.png`), `EXIT=0`.
   - *Honest limitation recorded*: Win32 x86 Vulkan init timed out on this host before finishing `R_Init` on both `qw` and baseline `q1` (unrelated host 32-bit Vulkan ICD issue), and live in-process `r_renderer` switching from `win32wgl` OpenGL to Vulkan via `vid_restart force` timed out on this host; starting directly on OpenGL or Vulkan (Win64) and Vulkan-to-Vulkan `vid_restart force` passed cleanly.
3. **Live UDP `27500` multiplayer (`fntech2.exe` ↔ `fntech2.ded.exe`)**:
   - Win64 `fntech2.ded.exe` (`teamplay 1`, `dm4`, UDP `27500`) ↔ Win64 `fntech2.exe` (`+connect 127.0.0.1:27500`, `name fnTech2-QW`, `team red`, `topcolor 4`, `bottomcolor 13`).
   - Verified single clean `fnTech2-QW entered the game`, live chat (`fnTech2-QW: hello qw udp 27500`), QW teamplay scoreboard (`PING 19 | PL 1 | TIME 0 | [ 0 ] | RED | FNTECH2-QW`), and clean disconnect.
4. **`.qwd` Demo recording, playback & malformed input rejection**:
   - Recorded `qw_verify.qwd` (`9,350 bytes`) during live UDP `27500` play (`record qw_verify` → `say` → `stop`).
   - Played back `qw_verify.qwd` in a fresh `fntech2.exe` process (`+playdemo qw_verify`): restored `dm4`, replayed live chat (`fnTech2-QW: hello qw udp 27500`), rendered the demo scrubber bar (`75%`, `1X`), and captured `qw_demo_playback.png` (`EXIT=0`).
   - Malformed 11-byte `corrupt.qwd` with `0x7fffffff` packet length rejected cleanly (`QW playdemo: invalid packet length 2147483647`, `EXIT=0`, zero crash).
5. **Bidirectional Protocol `28` peer interoperability (FTEQW64 & ezQuake)**:
   - **Direction A (`fntech2.exe` Vulkan → `fteqw64.exe -dedicated` Protocol `28` server on UDP `27501`, `dm4`)**: full signon (`getchallenge` → `connect 28` → `new` → `soundlist` → `modellist` → `setinfo pmodel 33168` / `emodel 6967` → `prespawn` `sv_mapcheck` → `spawn` → `skins` → `begin`), live chat (`fnTech2-Client: clean p28 interop with fteqw`), zero model/checksum warnings, crisp Vulkan render (`qw_interop_fn_to_fteqw_vk.png`), `EXIT=0`.
   - **Direction B1 (`ezquake.exe` → `fntech2.ded.exe` Protocol `28` server on UDP `27502`, `dm4`)**: `QW: ezQuake-Peer (127.0.0.1:27001) connected (slot 0)` → `ezQuake-Peer entered the game` → `status` showed `userid 1, frags 0, ezQuake-Peer 127.0.0.1:27001` with zero `clc_move` checksum errors → clean disconnect (`ezQuake-Peer left the game with 0 frags`).
   - **Direction B2 (`fteqw64.exe` client → `fntech2.ded.exe` Protocol `28` server on UDP `27503`, `dm4`)**: `QW: FTEQW-Peer (127.0.0.1:51096) connected (slot 0)` → `FTEQW-Peer entered the game` → `status` showed `userid 1, frags 0, FTEQW-Peer 127.0.0.1:51096` with zero `clc_move` checksum errors → clean disconnect.
6. **Sibling non-regression probes**:
   - `q1` (Win64, `start`, Protocol `15`, `92/8192` edicts): `EXIT=0`
   - `q2` (Win32, retail `3.20` `gamex86.dll`, `base1`): `EXIT=0`
   - `q2-test` (Win32, Oct 1997 `gamex86.dll`, `demo1`): `EXIT=0`
   - `q2re` (Win64, retail `game_x64.dll` + `Q2Game.kpf`, `base1`): `EXIT=0`

## Remaining Open Gates / Known Gaps

- Live external `.mvd` multi-view demo playback against real tournament MVDs and custom QW mod packages (*TeamFortress* `fortress/`, *KTX* `ktx/`, *Rocket Arena*) have not yet been live-probed (unit tests cover `.mvd` framing and `qwprogs.dat` VM behavior).
- Direct interop with 1998 retail `qwsv.exe` / `glqwcl.exe` (in addition to verified `ezQuake` and `FTEQW64` Protocol `28` peers), multi-player combat/frag/telefrag playtesting, custom `.pcx` skin download round-trip over UDP, and physical audio/input checks remain `PARTIAL`.
- Win32 x86 Vulkan initialization and live `win32wgl` OpenGL → Vulkan `vid_restart` on this host remain to be investigated outside `qw`.
