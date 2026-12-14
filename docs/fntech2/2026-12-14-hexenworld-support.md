# 2026-12-14 — HexenWorld (`hw`) Clean-Room Profile, Huffman Protocol 24/25/26, Siege & 6-Hull Runtime

## Summary

Implemented complete clean-room (`GPL-2.0-or-later`) **HexenWorld** (`hw`, Raven Software's 1998 internet multiplayer expansion for *Hexen II*, including Siege mode and the 6th Dwarf player class) as fnTech2's 22nd registered immutable startup profile (`FNTECH2_PROFILE_HEXENWORLD`, title `FNTECH2_TITLE_HEXENWORLD`), expanding the catalog to 22 profiles across 19 games (20 `game_manager` title entries).

HexenWorld runs on fnTech2's unified client (`fntech2.exe`), dedicated server (`fntech2.ded.exe`), and desktop launcher (`fntech2-launcher.exe`) across both **Windows x64** (`win64-dev`) and **Windows x86** (`win32-dev`) without native DLL architecture boundaries (64-bit-safe `hwprogs.dat` HexenC VM supporting all five official CRCs `25203`/`61593`/`40218`/`48691`/`27922` with `progs.dat` fallback). Both the OpenGL and native Vulkan Q1/H2 renderers, OpenAL Soft audio, Raven Software's static Huffman packet compression on UDP `26950`, 8-byte `hw_netchan_t` (no qport), 6-hull `HW_PlayerMove` prediction, 3-byte `U_*` entity delta / 16-bit `PF_*` playerinfo / 40-bit `svc_packmissile` / `svc_update_inv` (`SC1_*`/`SC2_*`) codecs, Hexen II/HW HUD (including Siege top banner, Dwarf class armor calculation, and HexenWorld Rankings scoreboard), Huffman-aware `slist` server queries, and self-contained `.qwd` recording/playback (28-byte usercmd with `light_level`) + corrupt `.qwd` rejection are verified below via unit tests and a clean-room synthetic HexenWorld fixture (awaiting user-supplied retail `data1/pak0.pak`/`hw/pak4.pak`/`hwprogs.dat` and retail `hwsv`/`hwcl` peers for retail sign-off).

## Provenance and Architecture

All HexenWorld code is strictly clean-room `GPL-2.0-or-later`, informed by Raven Software's GPL Hexen II / HexenWorld source release and the GPL Hammer of Thyrion (`uhexen2`) reference for exact wire/VM constants, static Huffman frequency table, Protocol `24`/`25`/`26` codecs, and Siege contracts:

- **Profile, VFS & Launcher** (`inc/common/game_profile.h`, `src/common/game_profile.cpp`, `src/common/files.c`, `src/common/common.c`, `src/common/net/net.c`, `src/common/bsp.c`, `src/common/game_icon.cpp`, `src/common/mapdb.c`, `src/launcher/launcher_catalog.cpp`, `src/client/console.c`, `src/client/main.c`, `src/client/ui_rmlui/rml_host.c`):
  - Registered `FNTECH2_PROFILE_HEXENWORLD` (`hw`, aliases `hexenworld`, `h2w`, `hwcl`, `hwsv`), `FNTECH2_MODULE_ABI_HEXENC_HW`, `FNTECH2_MARKER_HW`, `FNTECH2_PROTO_FAMILY_HW` (protocols `24`–`26`, preferred `26`), config files `fntech2_hw.cfg` / `fntech2_hw_server.cfg`, default UDP port `26950` (`NET_DefaultPort()`).
  - Mounts `hw/` (and optional `portals/`) in LIFO order above `data1/` (`homedir/hw` > `basedir/hw` > optional `portals/` > `homedir/data1` > `basedir/data1`), keeps `fs_gamedir` rooted at `<home|base>/hw`, normalizes `game "hw"` to `""`, and supports stacking Siege/mods (`siege`, `hwctf`) cleanly above `hw/`.
  - Standalone `hw/` roots auto-detect as `hw` (`FNTECH2_MARKER_HW`) without altering `hexen2` auto-detection on `data1/` roots; `fntech2-launcher` surfaces a companion HexenWorld card whenever `hw/` or `hwcl`/`glhwcl`/`hwsv` is present alongside `data1/`, with `"HexenC"` architecture-neutral dispatch and a procedural `"HW"` gothic globe emblem.
- **Raven Static Huffman, Protocol `24`/`25`/`26`, Netchan & 6-Hull Pmove** (`inc/q1/hw_defs.h`, `src/q1/hw_common.c`, `src/q1/hw_pmove.c`):
  - Complete 256-symbol Raven Software static Huffman codec (`HW_Huff_Init`/`Encode`/`Decode`) with exact pad-bit header and `0xff` raw-passthrough fallback + malformed bitstream bounds checks, applied transparently to every HexenWorld UDP and loopback packet (`HW_NET_SendPacket`/`HW_NET_GetPacket`).
  - Authentic 8-byte `hw_netchan_t` (no qport), direct OOB `connect <portals> "<userinfo>"` handshake, `HW_MSG_WriteUsercmd`/`ReadUsercmd` (`Char * 4` movement scaling + `light_level`), 28-byte `.qwd` demo usercmd serialization, 40-bit packed missile coordinates (`HW_PackMissileBits`/`HW_UnpackMissileBits`), and strict `.qwd` frame header parser (`HW_ParseDemoFrameHeader`).
  - Shared 6-hull `HW_PlayerMove` (`src/q1/hw_pmove.c`) handling standing hull 1 (`clip_mins.z = -24`), crouched hull 3 (`clip_mins.z = -12`), HexenWorld foot-origin shift (`start_l[2] -= hull->clip_mins[2]`), `hasted` speed multiplier, flying, water/waterjump, `MOVETYPE_NONE` freeze, and spectator flight.
- **64-Bit-Safe `hwprogs.dat` HexenC VM & Builtins** (`inc/q1/q1_progs.h`, `src/q1/q1_progs.c`, `src/q1/hw_pr_cmds.c`, `src/q1/q1_sv_phys.c`):
  - Recognizes all five official `hwprogs.dat` CRCs (`25203`, `61593`, `40218`, `48691`, `27922`) with `progs.dat` fallback, applies HexenC `CALL1H`..`CALL8H` inline parameter normalization, dynamic field remapping, Siege globals (`dmMode`, `defLosses`, `attLosses`, `timelimit`, `fraglimit`, `SmitePlayer`) and fields (`siege_team`, `has_portals`, `wpn_sound`, `next_playerclass`), and dispatches the 121-entry `hw_pr_builtins[]` table (`bprint`/`sprint` with print level, `multicast`, `infokey`, `stof`, `setseed`/`seedrand`, `starteffect`/`endeffect`/`turneffect`/`updateeffect`/`multieffect`/`getmeid`, `weapon_sound`, `setsiegeteam`, `updateSiegeInfo`, `bcenterprint2`, `print_indexed`, `name_print`, `StopSound`, `UpdateSoundPos`).
- **Server, Client, HUD, Scoreboard, Slist & Demos** (`src/q1/hw_sv.c`, `src/q1/hw_cl.c`, `src/q1/h2_strings.c`, `src/q1/h2_sbar.c`, `src/q1/q1_sbar.c`, `src/q1/q1_slist.c`, `src/q1/q1_cl_main.c`):
  - Full 32-slot Protocol `24`/`25`/`26` server with 64-frame delta entity ring, 3-byte `U_*` entity deltas (including `FL_CLASS_DEPENDENT` per-class model substitution), 16-bit `PF_*` playerinfo, 40-bit `svc_packmissile`, `svc_update_inv` (`SC1_*`/`SC2_*`), Siege team/losses/keyholder/Defender-of-Crown broadcasts, and sandboxed `download`/`nextdl`.
  - Full client driving shared `q1_cl` & `Q1_CL_RenderScene` (OpenGL + Vulkan parity), 6th class `"Dwarf"` + authentic Dwarf AC calculation in `H2_CalcArmorValue`, Siege top HUD overlay, HexenWorld Rankings scoreboard (`PING | TIME | FRAGS | CLASS | TEAM | NAME`), Huffman-encoded `slist` queries on UDP `26950`, and self-contained `.qwd` recording (capturing baselines, Siege state, roster, and player `SC1`/`SC2` inventory snapshot) and playback with demo scrubber bar.
  - Also fixed a shared entity count bug in `Q1_CL_EnsureEntity()` (`src/q1/q1_cl_main.c`) so dynamic packet entities sync cleanly into `q1_cl.num_entities` for both `hw` and `qw`.

## Observed Build & Automated Test Evidence

- **Base commit**: `aa1716ab6ff5b42fc26c8e3c79ff41327327ea58` (with `q2proto` clean at `17cdce41baa1032dee9e79cfe2f110a90f7b13e8`)
- **Host**: Windows 11, NVIDIA GeForce RTX 4060 Laptop GPU
- **Windows x64 (`meson/build/win64-dev`, MSVC `19.50.35724` x64)**:
  - Clean build (`fntech2.exe`, `fntech2.ded.exe`, `fntech2-launcher.exe`, all tests)
  - `meson test -C meson/build/win64-dev --print-errorlogs`: **35 / 35 PASS** (including `hw_compat_tests`, `game_profile_tests` 22 profiles / 20 titles, `launcher_core_tests`, `core_features_tests`, `qw_compat_tests`, `hexen2_compat_tests`, `q1_compat_tests`, `online_provider_tests`, `rmlui_core_tests`)
- **Windows x86 (`meson/build/win32-dev`, MSVC `19.44.35222` x86)**:
  - Clean build via `.vscode/build-release.ps1 -Platform Win32 -BuildDir meson/build/win32-dev -RunTests`
  - `meson test -C meson/build/win32-dev --print-errorlogs`: **35 / 35 PASS**
- **Python source/docs tests**:
  - `test_hexenworld_profile_and_runtime_isolation` in `tests/game_profile_source_tests.py`: **PASS**
  - `tests/generate_docs_tests.py` & `tests/docs_links_tests.py`: **PASS**

## Observed Live Synthetic Fixture Runtime Evidence

No retail *Hexen II* / *HexenWorld* installation exists locally; all runtime tests ran against a clean-room synthetic HexenWorld fixture in disposable `.tmp/hw-verify/` (`data1/` palette, `gfx/menu/conchars.lmp`, `strings.txt`, three `RAPO` v50 models `models/relic.mdl`/`paladin.mdl`/`hank.mdl` + `hw/maps/hw1.bsp` 8-hull BSP29 + `hw/hwprogs.dat` CRC `25203`, cleaned up after testing). All graphical tests forced windowed mode (`+set vid_fullscreen 0`) and captured screenshots via engine `screenshotpng`:

1. **Headless dedicated server probes (`Win64` & `Win32`)**:
   - `meson/build/win64-dev/fntech2.ded.exe +set com_gameProfile hw ... +set dmMode 3 +map hw1 +wait 10 +status +quit`: `EXIT=0`, mounted LIFO `hw/` over `data1/`, bound UDP `26950` (Huffman active), loaded `hwprogs.dat`, spawned `hw1 (Siege)`, reported Protocol `25/26`.
   - `meson/build/win32-dev/fntech2.ded.exe +set com_gameProfile hw ... +set dmMode 3 +map hw1 +wait 10 +status +quit`: `EXIT=0`, identical UDP `26950` Huffman Siege boot.
2. **Windowed OpenGL & Native Vulkan rendering parity (`Win64` & `Win32`)**:
   - Win64 OpenGL (`hw1`, `1280x720`, Paladin class 1): crisp 8-hull BSP29 gothic Siege citadel, all three rotating `RAPO` v50 models, Siege top HUD (`SIEGE TIME 14:59 | DEF LOSS: 3/20 | ATT LOSS: 7/20`), Paladin status bar (`HP: 92 AC: 38 BM: 145 GM: 98 LV: 4`), and HexenWorld Rankings scoreboard (`HEXENWORLD RANKINGS - hw1 (SIEGE)`, `Paladin | DEF | SirPaladin`, `12` frags), `EXIT=0`.
   - Win64 Native Vulkan (`hw1`, `1280x720`, NVIDIA GeForce RTX 4060, Dwarf class 6): full pixel parity with OpenGL including `RAPO` v50 models, floor shadows, Siege banner, and authentic Dwarf AC (`Dwarf HP: 92 AC: 40 BM: 145 GM: 98 LV: 4`), `EXIT=0`.
   - Win32 OpenGL (`hw1`, `1280x720`, Paladin class 1): crisp parity render, `EXIT=0`.
3. **Live UDP `26950` Huffman multiplayer (`fntech2.exe` Vulkan ↔ `fntech2.ded.exe`)**:
   - Win64 `fntech2.ded.exe` (`dmMode 3`, `hw1`, UDP `26950`) ↔ Win64 Vulkan `fntech2.exe` (`+connect 127.0.0.1:26950`, `name SiegeDwarf`, `cl_playerclass 6`).
   - Verified Huffman-compressed handshake (`HexenWorld Client 'SiegeDwarf' connected from 127.0.0.1:... (protocol 26)`), live chat broadcast (`SiegeDwarf: Hello HexenWorld UDP 26950!`), Siege HUD + Dwarf class AC (`40`), and clean disconnect (`EXIT=0`).
4. **`.qwd` Demo recording, cross-process playback & corrupt rejection**:
   - Recorded `hw_live_demo.qwd` (`6,280 bytes`) during live UDP `26950` Vulkan play (`record hw_live_demo` → `stop`).
   - Played back `hw_live_demo.qwd` in an isolated fresh Win64 OpenGL process (`+playdemo hw_live_demo`): restored `hw1`, all three `RAPO` v50 models, Siege banner (`TIME 14:54 | DEF LOSS: 3/20 | ATT LOSS: 7/20`), Dwarf stats (`HP: 92 AC: 40 BM: 145 GM: 98 LV: 4`), and live demo scrubber bar (`46% | 1x`), `EXIT=0`.
   - Malformed 13-byte `hw_corrupt.qwd` with `0x7fffffff` packet length rejected cleanly (`EXIT=0`, zero crash).
5. **Sibling non-regression probes**:
   - `qw`, `q1`, `hexen2`, `q2`, `q2re` headless startup profile isolation probes: all `EXIT=0` with exact expected profile/base/config/retail bindings.

## Remaining Open Gates / Known Gaps

- **Retail installation verification (`OPEN`)**: User-supplied retail *Hexen II* (`data1/pak0.pak`, `pak1.pak`), *Portal of Praevus* (`portals/pak3.pak`), and *HexenWorld* (`hw/pak4.pak`, retail `hwprogs.dat`, Siege `siege/` assets, real `hw1`–`hw5`/Siege maps, retail class `.mdl` models & HUD `.lmp`s) have not yet been live-probed.
- **External bidirectional peer interoperability (`OPEN`)**: Live UDP `26950` bidirectional interoperability with retail 1998 `hwsv.exe`/`hwcl.exe` or Hammer of Thyrion (`uhexen2` `hwsv`/`hwcl`) awaits an external peer installation.
- **Physical audio/input & full multiplayer Siege match playthrough (`PARTIAL`)**: Multi-player combat, Siege crown/key capture, catapults, `svc_packmissile` / raven visual effects, and physical audio/gamepad sign-off remain open until retail assets are tested.
