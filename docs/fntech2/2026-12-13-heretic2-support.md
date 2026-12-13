# 2026-12-13 — Heretic II (`heretic2`) support, clean-room `quake2.dll` shim, asset pipeline & OpenGL/Vulkan parity

## Scope

Implemented full engine-side support for Raven Software / Activision's **Heretic II** (`heretic2`) on branch `feat/heretic2-support` (based on `960ccb3d39edc3891432b0966983bbf19663c021`, keeping `q2proto/` upstream-clean at `17cdce41baa1032dee9e79cfe2f110a90f7b13e8`):

1. **Immutable startup profile & launcher integration**:
   - Registered `heretic2` (aliases `h2`, `heretic-2`, `base_game = "base"`, `fntech2_heretic2.cfg`, UDP `28910`, Protocol `51` + internal `1038` transport, demo protocols `51` and `3436`) in `inc/common/game_manager.h`, `src/common/game_profile.cpp`, and `src/common/game_profile_engine.c`.
   - Added deterministic `base/Htic2-0.pak` marker probing (`FNTECH2_MARKER_HERETIC2`), `Htic2-*.pak` precedence (`Htic2-1.pak > Htic2-0.pak`), 41-map fallback `mapdb`, and `fntech2-launcher` auto-discovery, emblem, and unified Win32 auto-dispatch (`tests/launcher_core_tests.cpp`).
2. **Complete Heretic II asset pipeline (OpenGL + Vulkan parity)**:
   - Implemented bounds-checked `.m8` palettized and `.m32` RGBA textures, 16-node `.fm` Flex Models (with per-node `H2_FMNI_NO_DRAW` `hidden_mesh_mask` across both OpenGL `src/refresh/{mesh,shadow}.c` and Vulkan `src/rend_vk/vk_entity.c`), `.sp2` sprites, `.fnt` proportional fonts, `.bk` tiled book backgrounds (`book/Back/b_conback8.bk`), `pics/Skies/<sky>*.m8` skyboxes, `H2_NormalizeSurfFlags` (preventing Heretic II material bit 25 from colliding with `SURF_ALPHATEST` across OpenGL and Vulkan), `gamemsg.txt`/`levelmsg.txt` localization, and `CS_MODELS`/`CS_SOUNDS` token decompression (`inc/format/heretic2.h`, `src/common/heretic2_assets.c`).
   - Enabled FFmpeg `smackvideo`/`smackaudio` `.smk` decoding and `Music/track%02d.ogg` discovery/playback.
   - Fixed Heretic II font rendering (`misc/conchars.m32`, `UI_ALTCOLOR`/`UI_XORCOLOR` emerald green tint without Latin-1 high-bit garbling across both `src/refresh/draw.c` and `src/rend_vk/vk_main.c`).
3. **Frozen Heretic II ABI, clean-room Win32 `quake2.dll` shim & 77-slot server proxy**:
   - Froze empirically verified POD layouts in `inc/shared/heretic2_game.h` (`52 B` `h2_trace_t` with 1-byte `qboolean`, `h2_trace_box_t`, `428 B` `h2_entity_state_t` with `solid` at `+0x084` and 16-node `fmnodeinfo` at `+0x0a4`, `h2_player_state_t`, 77-slot `h2_game_import_t` including `trace_box`, `ClearPersistantEffects`, and `PersistantEffects`).
   - Built the clean-room Win32 x86 9-export `quake2.dll` bridge (`src/common/h2_quake2_shim.c`, `src/common/h2_shim_host.c`) plus pre-init preferred-base reservation (`H2_ReserveNativeModuleBase()` for non-ASLR `gamex86.dll` `0x10F50000` / `Player.dll` `0x110D0000`) so cross-process retail savegames reload cleanly.
   - Implemented the isolated 77-slot server proxy (`src/server/heretic2_proxy/{heretic2_proxy,heretic2_pmove}.c`), retail savegame codec (`server.ssv` with 64-byte comment, `123,136 B` `<map>.sv2` preserving the 24-slot contiguous `CS_STATUSBAR`, `game.ssv`, `<map>.sav` in `src/server/save_classic.c` & `src/server/save.c`), and 64-bit `heretic2_probe_game.dll` (`tests/heretic2_probe_game.c`).
4. **Protocol `51` codec & Heretic II client**:
   - Implemented the standalone Protocol `51` wire/demo codec (`inc/common/heretic2_proto.h`, `src/common/heretic2_proto.c`, keeping `q2proto/` upstream-clean).
   - Implemented `src/client/heretic2_client.c` (damped third-person camera, clean-room Client Effects, native `CS_STATUSBAR` HUD bytecode interpreter, `.bk` console background, Heretic II bindings) and zero-spurious-download remote asset checks (`src/client/download.c`).

## Host, builds & automated tests

- **Host**: Windows 11, Visual Studio 2022 (`vcvarsall.bat x86` / `x64`), OpenGL on `Intel(R) Iris(R) Xe Graphics`, Vulkan on `NVIDIA GeForce RTX 4060 Laptop GPU`, OpenAL Soft WASAPI.
- **Retail fixture (read-only)**: `E:\Games\Heretic II` (retail v1.06/v1.07h Enhancement Pack: `base/Htic2-0.pak` `4,129` files + `base/Htic2-1.pak` `161` files = `4,290` PAK files, `H2Common.dll`, `base/gamex86.dll`, `base/Player.dll`, `Music/track02..15.ogg`, `base/video/{Bumper,Intro,Outro}.smk`, `user/save/save0`).
- **Builds & automated suites**:
  - `meson/build/win32-dev` (`-Dwerror=true`): clean build, `18 / 18` Meson tests `OK` (including `heretic2_compat_tests`, `game_profile_tests`, `launcher_core_tests`).
  - `meson/build/win64-dev` (`-Dwerror=true`): clean build, `18 / 18` Meson tests `OK`.
  - `python -m pytest`: `88 / 88` tests `OK` (including Heretic II surface-flag and `hidden_mesh_mask` parity checks, doc generation, and doc links).

## Live runtime verification (isolated `.tmp/heretic2-verify/` homedirs)

1. **Auto-detection & `gameList` (Win32 x86)**:
   - `fntech2.ded.exe +set com_gameProfile auto +set basedir "E:\Games\Heretic II"` deterministically selected `heretic2`, listed all 12 profiles, loaded `gamex86.dll` + `Player.dll` + `H2Common.dll`, spawned `ssdocks` (`93` buoys), and exited `0`.
2. **Win32 dedicated server 6-map sweep + coop (`EXIT=0`)**:
   - `ssdocks` (`808` edicts, `93` buoys), `sswarehouse` (`731` edicts, `76` buoys), `sstown` (`475` edicts, `57` buoys), `tutorial` (`224` edicts), `dmandoria` (`369` edicts), `andplaza` (`963` edicts, `139` buoys), plus coop `ssdocks` (monsters + `character_dranor` exercising `h2_pf_trace_box`).
3. **Windowed OpenGL & native Vulkan visual parity (`1280x720`, visually inspected `screenshotpng`)**:
   - `ssdocks` (OpenGL & Vulkan): pixel-parity rendering of Corvus with exact 16-node mesh hiding, night skybox, canal water, timber/stone geometry, Plague Elves, and native Heretic II HUD (green/blue mana bars, Fireball icon, Health cross + gold `100`, Tome of Power).
   - `dmandoria` (OpenGL & Vulkan): pixel-parity Andorian pillars, mountain skybox, Corvus pose, and HUD.
   - Console (`OpenGL`): Tome of Power `.bk` tiled book background (`book/Back/b_conback8.bk`), emerald green `Silverspring Docks`, `"PAUSED"` plaque, zero high-bit garbling.
   - Live mid-map renderer switch (`Vulkan -> OpenGL` via `vid_restart force` on `ssdocks`): `EXIT=0`, spotless screenshot.
4. **Music, Smacker `.smk` video/audio & `.dm2` demos**:
   - Auto-discovered `14` OGG tracks (`Music/track02..15.ogg`) and played `track02.ogg` on `ssdocks`.
   - `map Bumper.smk` decoded `Bumper.smk` via FFmpeg (`smackvideo pal8 320x192 15fps` + `smackaudio 22050Hz mono s16`).
   - `record h2demo` (`11,814 B`) -> `stop` -> `demo h2demo` (`EXIT=0`, visually inspected playback screenshot).
5. **Retail savegames & cross-process save/load (`EXIT=0`)**:
   - Cross-process `save` -> fresh process `load` verified on both `ssdocks` and `sswarehouse` (`124,444 B` `game.ssv`, `123,136 B` `<map>.sv2`, `<map>.sav`, `server.ssv`, `EXIT=0`, visually inspected screenshots).
   - Direct load of retail `E:\Games\Heretic II\user\save\save0` (`retail0`): `EXIT=0`, visually verified `sswarehouse` entry with `130` overhealed health, Ring of Repulsion (`i_ring.m8`), and full green/blue mana restored from retail `game.ssv`.
6. **Live UDP `28910` multiplayer (`fntech2.ded.exe` ↔ `fntech2.exe` Vulkan)**:
   - Connected on `127.0.0.1:28910` (`dmandoria`), `0` failed asset downloads, spawned with green teleport-in Client Effect aura, visually inspected screenshot, disconnected cleanly (`EXIT=0`).
7. **Win64 architecture boundary & 64-bit probe**:
   - `win64-dev/fntech2.ded.exe` against retail `E:\Games\Heretic II\base\gamex86.dll` exited `1` with explicit diagnostic: `Found module 'E:\Games\Heretic II\base\gamex86.dll' (x86 (32-bit)), which cannot be loaded directly in this x86_64 (Win64) build of fnTech2.`
   - `win64-dev/fntech2.ded.exe` with 64-bit `heretic2_probe_game.dll` copied as `base/gamex86_64.dll` booted `ssdocks` cleanly (`EXIT=0`).
8. **Multi-profile non-regression**:
   - `q2` (`E:\Games\q2Clean`, Win32 ded + OpenGL `base1` visually inspected), `q2re` (Steam `rerelease/`, Win64 ded + Vulkan `base1` visually inspected), `q2-test` (`E:\Games\Q2TEST`, Win32 ded `demo1`), and `q1` (Win64 ded `start`) all exited `0` with zero regressions.

## Open limitations

- Retail *Heretic II* ships 32-bit Windows x86 DLLs (`base/gamex86.dll`, `base/Player.dll`, `H2Common.dll`), so running retail modules requires `win32-dev` (x86).
- Direct bidirectional Protocol `51` live multiplayer interop against retail `Heretic2.exe` remains open.
- Playback of an authentic retail `Heretic2.exe` Protocol `51` `.dm2` capture remains open (no retail `.dm2` fixture present in `E:\Games\Heretic II`).
- Full single-player campaign playthrough, loading fnTech2-written saves back in retail `Heretic2.exe`, custom Heretic II `.cfg`/book menus, full visual coverage of all 100+ Client Effect IDs, subjective OpenAL audio listening, and physical controller checks remain open.
