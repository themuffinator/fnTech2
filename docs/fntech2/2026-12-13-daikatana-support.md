# 2026-12-13 — John Romero's Daikatana (`daikatana`) clean-room support & OpenGL/Vulkan parity

## Scope & clean-room boundary

This record documents the implementation and live verification of immutable
startup profile support for **John Romero's Daikatana** (`daikatana`, aliases
`dk`, `dk1`, `john-romeros-daikatana`) in fnTech2 (`0.1.0`, branch
`feat/daikatana-support`, base commit `960ccb3d`, `q2proto`
`17cdce41baa1032dee9e79cfe2f110a90f7b13e8`).

- **Strict GPL-2.0-or-later clean-room compliance**: Retail Daikatana ships
  closed-source Windows DLLs (`dlls/physics.dll`, `world.dll`, `weapons.dll`,
  `gce.dll`) without a public GPL-compatible SDK. fnTech2 never incorporates,
  consults, links, or reverse-engineers proprietary or unlicensed Daikatana
  source code or DLLs.
- **Public format references**: Binary asset decoders were written cleanly from
  public format specifications (`yquake2/pakextract` BSD-2-Clause,
  `yquake2/ref_vk` GPL-2.0-or-later, `TrenchBroom` format documentation) and
  black-box observation of the official free April 2000 Eidos/Ion Storm
  Daikatana Demo (`data/pak1.pak`, `pak2.pak`, `pak3.pak`).
- **Architecture-neutral built-in runtime**: Gameplay is provided by a
  clean-room built-in Daikatana server runtime (`inc/daikatana/dk_game.h`,
  `src/daikatana/`) driven directly by the installation's own `weapons.vsc`,
  `aidata.vsc`, `monstersounds.vsc`, `mapnames.vsc`, and `models/e*/*decoinfo.csv`
  tables, running identically on Windows x64, Windows x86, Linux, and macOS
  across OpenGL and Vulkan.

## Summary of implemented subsystems

1. **Immutable profile, probing, MapDB & Launcher**:
   - Registered `FNTECH2_PROFILE_DAIKATANA` (`key = "daikatana"`,
     `base_game = "data"`, Steam App `242980`, `fntech2_daikatana.cfg`,
     Protocol `36`, default UDP port `27992`, `retail_win_module = "builtin"`,
     `retail_win_arch = "any"`).
   - Added 72-byte `PACK` directory probing (`ReadDkPakDirectory`,
     `ClassifyDaikatanaDir`), `MapDB_PopulateDaikatanaFallback`, launcher
     Steam/GOG/local discovery + 72-byte PAK map scanner (`dlls`/`install`
     excluded from mods), and katana emblem (`EmblemKind::Daikatana`).
2. **Archive, map, texture, font, table, audio & model codecs**:
   - `inc/format/daikatana.h` & `src/common/daikatana_assets.c`:
     - 72-byte Daikatana `.pak` archive loader (`FS_DKMEM` lazy decompression
       in `src/common/files.c`) supporting raw literal, zero-fill, RLE repeat,
       and back-reference opcodes with strict bounds validation.
     - `IBSP` v41 (`21` lumps including RGB light colors and `LUMP_PLANE_FACES`,
       `32 B` `dleaf_t` in `src/common/bsp.c`) and collision/surface flag
       remapping (`DK_MapSurfFlags`, `DK_MapContentsFlags`) eliminating Q2
       bit collisions (`DK_SURF_SAND` vs `SURF_ALPHATEST`,
       `DK_SURF_FULLBRIGHT` vs `SURF_SLICK`).
     - WAL v3 (`892 B` header, 9 mips, embedded `768 B` RGB palette, index `255`
       cutout transparency + 8-neighbor RGB bleed).
     - 8/24/32-bit Windows BMP decoder (index `255` and magenta
       `RGB(255,0,255)` chroma-key transparency for Daikatana statusbar digits,
       plus `pics/colormap.bmp` palette extraction).
     - DKF bitmap font metadata (`780 B`), `CVSC` XOR `0x96` `.vsc` table
       decoder + trimmed CSV splitter, and standard Microsoft IMA ADPCM
       (`0x0011`, 4-bit mono/stereo) WAV decoder wired into
       `src/client/sound/mem.c` (unlocking all `1,441` ADPCM `.wav` files in
       `pak1.pak` on both OpenAL Soft and DMA/SDL audio).
   - `inc/format/dkm.h` & `src/common/dkm.c`:
     - `DKMD` v1 (8-bit xyz) and v2 (full 11-10-11 packed xyz precision)
       multi-surface baker stripping hardpoint/reference surfaces (`hp_*`,
       `hr_*`, `unused`, `DKM_SRF_HARDPOINT`, `DKM_SRF_NODRAW`), respecting
       compile-time-baked `frame.translate` (no double-application of header
       `org`), and resolving `.wal`/`.tga`/`.bmp`/`.pcx`/`.png` skins across
       both OpenGL (`src/refresh/`) and Vulkan (`src/rend_vk/`).
3. **Clean-room Daikatana server runtime & client presentation**:
   - `src/daikatana/` (`dk_tables.c`, `dk_weapons.c`, `dk_entities.c`,
     `dk_game.c`): E1–E4 + Daikatana weapon catalog, XP & 5-attribute Boost
     progression, Superfly Johnson & Mikiko Ebihara sidekick spawning/AI/orders,
     `deco_e1..4`, movers (`func_door`, `func_door_rotate`, `func_plat`,
     `func_button`, `func_rotate`, `func_wall`, `func_explosive`,
     `func_areaportal`, `func_timer`), `trigger_*`, `misc_healthtree`,
     ambient sounds, data-driven `monster_*` AI, and clean-room JSON
     cross-process save/load (`WriteGameJson`/`ReadGameJson`/`WriteLevelJson`/
     `ReadLevelJson`).
   - Client presentation: `src/client/daikatana_hud.c` (`pics/statusbar/`
     3-tile metallic bar, transparent `rnum0..9.bmp` digits, Hiro/Superfly/Mikiko
     portraits, 7-slot weapon strip, save gems, XP/boosts, scoreboard),
     `dkchars`/`dkqcon` console art, `env/32bit/` skyboxes (OpenGL, Vulkan, and
     MP downloader), worldspawn `fog_value`/`fog_end`/`_color` fog, plural
     `sounds/` resolution across audio, MP downloads, and server download policy,
     MP3 soundtrack playback (`CS_CDTRACK`), and default UDP port `27992`.

## Observed verification evidence

### Host & official read-only test fixture

- **Host**: Windows 11, MSVC `19.44.35222` (Visual Studio 2022), OpenGL
  `Intel(R) Iris(R) Xe Graphics`, Vulkan `NVIDIA GeForce RTX 4060 Laptop GPU`,
  OpenAL Soft WASAPI.
- **Official fixture** (read-only under gitignored `.tmp/daikatana-demo/`):
  April 2000 Eidos/Ion Storm Daikatana Demo — `data/pak1.pak` (`3,356` files,
  including `1,441` Microsoft IMA ADPCM `0x0011` + `7` PCM `.wav` files),
  `data/pak2.pak` (`9` `IBSP` v41 maps: `e1m1a`, `e1m1b`, `e1m1c`, `e1dm1`,
  `e2m2a`, `e2m2b`, `e2m2c`, `e3m2a`, `e3dm2`), `data/pak3.pak` (`292` `.dkm`
  v1 & v2 models), loose `.vsc` / `e*decoinfo.csv` tables, and `music/*.mp3`.

### Builds & automated test suites

- **Windows x64 (`meson/build/win64-dev`, `-Dwerror=true`)**: clean build (`0`
  warnings), `18/18` Meson tests PASS (`daikatana_compat_tests`,
  `game_profile_tests`, `launcher_core_tests`, `q1_compat_tests`,
  `q2_classic_compat_tests`, `kmq2_abi_tests`, `skm_tests`, `renderer_tests`,
  `rmlui_core_tests`, etc.).
- **Windows x86 (`meson/build/win32-dev`, `-Dwerror=true`)**: clean build (`0`
  warnings), `18/18` Meson tests PASS.
- **Python doc, compliance, and roadmap contract suites (`pytest`)**: all
  passing after running `python scripts/generate_docs.py`.

### Live runtime probes (isolated `homedir`, windowed `+set vid_fullscreen 0`)

| Probe | Binary / Arch | Renderer / Net | Observed outcome |
| --- | --- | --- | --- |
| Auto-detection & 9-map dedicated sweep (`e1m1a`–`e3dm2`) | `fntech2.ded.exe` (x64 & x86) | Headless | `PASS` — `com_gameProfile auto` resolved `daikatana`, mounted `3,657` PAK entries, spawned all `9/9` demo maps cleanly (`exit=0`). |
| Episode 1–3 visual & HUD parity (`e1m1a` + Daikatana + Superfly/Mikiko, `e2m2a`, `e3m2a`) | `fntech2.exe` (x64) | OpenGL & Vulkan | `PASS` — visually verified via `screenshotpng`: mossy marsh + waterfall + green fog + `env/32bit/` skybox, Mikiko & Superfly standing cleanly on floor, Daikatana / Disruptor Glove / Discus / Silverclaw `.dkm` v2 viewmodels, transparent `rnum` digits centered inside all 4 statusbar glass panes, `0` IMA ADPCM WAV decode errors across `1,441` sounds. |
| Live GL → Vulkan → GL renderer switch | `fntech2.exe` (x64) | `win32wgl` ↔ Vulkan | `PASS` — started OpenGL (`Intel Iris Xe`), switched mid-game to Vulkan (`RTX 4060`, `live_vk.png`), switched back to OpenGL (`live_gl.png`), `exit=0`. |
| Cross-process `save` / `load` round-trip | `fntech2.exe` (x64) | OpenGL | `PASS` — saved `dktest` (`e1m1a.sav`/`.sv2`/`game.ssv`/`server.ssv`) after `give all` + Daikatana equip, reloaded cleanly in fresh process (`after_load.png` confirmed `100` armor/health, `5` save gems, Daikatana equipped, `exit=0`). |
| `.dm2` demo `record` → `stop` → `demo` playback | `fntech2.exe` (x64) | OpenGL | `PASS` — recorded `dkprobe.dm2` (`4,851 B`) and replayed cleanly (`exit=0`). |
| Live UDP `27992` multiplayer (`e1dm1` *Gibbler On The Roof*) | `fntech2.ded.exe` ↔ `fntech2.exe` (x64) | Vulkan / UDP `27992` (Protocol `36`) | `PASS` — client connected via `+connect 127.0.0.1` (default port `27992` without explicit port), `0` UDP download failures, rendered `e1dm1` with Ion Blaster + `FRAGS` HUD (`mp_e1dm1_vk.png`, `exit=0`). |
| Sibling profile non-regression (`q2re`, `q2`, `q2-test`) | `fntech2.ded.exe` (x64 & x86) | Headless | `PASS` — retail `q2re` (`base1`, `game_x64.dll`), classic `q2`, and Oct 1997 `q2-test` (`demo1`, `gamex86.dll`) booted and spawned cleanly (`exit=0`). |

## Honest open limitations

1. **Closed-source retail game DLLs**: Retail `dlls/physics.dll`, `world.dll`,
   `weapons.dll`, and `gce.dll` are closed-source proprietary Windows binaries
   without a public GPL-compatible SDK; fnTech2 does not reverse-engineer or
   load them and executes its built-in clean-room GPL runtime instead.
2. **Closed-source retail `daikatana.exe` wire & save interop**: Network
   multiplayer uses fnTech2's Protocol `36` (`Q2PRO` extended) over Daikatana's
   default UDP port `27992` and clean-room JSON saves rather than retail
   `daikatana.exe`'s proprietary wire/save binary layout.
3. **Full retail 4-episode campaign verification**: Live testing used the
   official 9-map April 2000 Daikatana Demo (Episodes 1–3); full retail
   4-episode campaign data (including Episode 4 Alcatraz/San Francisco,
   scripted GCE cinematics, and boss encounters) awaits verification against a
   user-supplied retail Steam/GOG Daikatana installation.
4. **Native Daikatana menu & proportional DKF layout**: `DK_ParseFont` parses
   `.dkf` glyph metrics, while menu UI currently uses fnTech2's shared menu
   framework with Daikatana's `dkchars` bitmap font and `dkqcon` background.
