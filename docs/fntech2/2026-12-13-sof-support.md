# 2026-12-13 — Soldier of Fortune (`sof`) Clean-Room Support, IBSP v46, M32/GHOUL/ADPCM, Native HUD, OpenGL/Vulkan Parity & Retail Verification

## Scope

Added immutable startup profile, standalone `base/` filesystem & marker
probing, `IBSP` v46 world geometry & decoupled lightmap loader, clean-room
asset codecs (`.m32` v4 textures, `.ifl` image lists, `.adp` 4-bit IMA ADPCM
audio, `pics/sky/*.txt` skybox scripts, `.fnt` bitmap fonts, `.rof` ROFF v1
motion scripts, `.sp` Strip localization packages, and uncompressed/compressed
`.ghb` GHOUL models), architecture-neutral built-in server game runtime
(`GetSoFGameAPI`), native `pics/interface2` HUD, 52-map `mapdb` catalog,
launcher discovery & emblem, and OpenGL + Vulkan parity support for **Soldier
of Fortune** (`sof`, aliases `soldieroffortune`, `sof1`, `sof-platinum`,
`sof-gold`; standalone `base_game = "base"`).

- **Base commit**: `f5b60bbb` (`q2proto` submodule clean at
  `17cdce41baa1032dee9e79cfe2f110a90f7b13e8`).
- **Host / toolchain**: Windows 11, Visual Studio 18 Insiders (MSVC
  `19.50.35724`, Meson + Ninja), Intel Iris Xe (OpenGL) / NVIDIA GeForce
  RTX 4060 Laptop GPU (Vulkan), OpenAL Soft WASAPI & DirectSound.
- **Stable build executables**:
  - Windows x64 (`win64-dev`, `-Dwerror=true`):
    `meson/build/win64-dev/fntech2.exe`, `meson/build/win64-dev/fntech2.ded.exe`,
    `meson/build/win64-dev/fntech2-launcher.exe`
  - Windows x86 (`win32-dev`, `-Dwerror=true`):
    `meson/build/win32-dev/fntech2.exe`, `meson/build/win32-dev/fntech2.ded.exe`,
    `meson/build/win32-dev/fntech2-launcher.exe`
- **Retail & demo data inputs (read-only, data-only extraction, zero retail
  binaries/DLLs executed or committed)**:
  - **Retail CD (2000 Raven Software / Activision)**: extracted data-only
    (`Game Data Files` via `unshield`) into isolated `.tmp/sof-retail/base/`:
    `pak0.pak` (`705,825,871 B`, `9,728` entries) and `pak1.pak`
    (`20,517,183 B`, `533` entries) = `10,261` total entries (`52` maps: 32
    campaign + 20 DM/CTF; `52/52` `IBSP` v46 with `550,062` `44 B` faces and
    `337,794` `32 B` leaves, `0` malformed; `477` `.ghb` models: `377`
    uncompressed + `100` compressed; `4,199` `.m32` v4 textures; `747` `.adp`
    22050 Hz IMA ADPCM clips; `13` `pics/sky/*.txt` scripts).
  - **Official 2000 Demo**: isolated `.tmp/sof-demo/base/pak0.pak` (`3,349`
    entries, `6` maps including `tut1` and `tsr1`).
- **Clean-room compliance**: Strictly `GPL-2.0-or-later`. No proprietary
  binaries (`SoF.exe`, `gamex86.dll`, `player.dll`, `ref_gl.dll`) were
  disassembled, decompiled, executed, or redistributed. All binary format
  layouts (`IBSP` v46, `.m32` v4, `.ghb`, `.adp`, `.fnt`, `.rof`, `.sp`,
  `pics/sky/*.txt`) were verified against public format specifications and
  empirical black-box inspection of data-only `.pak` contents.

## Implemented architecture and compatibility fixes

1. **Profile catalog, deterministic `base/` probing & launcher emblem
   (`inc/common/game_profile.h`, `src/common/game_profile.cpp`,
   `src/common/game_profile_engine.c`, `src/common/game_icon.cpp`,
   `src/launcher/launcher_catalog.cpp`)**:
   - Registered `FNTECH2_TITLE_SOF` and `FNTECH2_PROFILE_SOF` (`key = "sof"`,
     aliases `soldieroffortune`/`sof1`/`sof-platinum`/`sof-gold`,
     `base_game = "base"`, `config_file = "fntech2_sof.cfg"`,
     `server_config_file = "fntech2_sof_server.cfg"`,
     `module_abi = FNTECH2_MODULE_ABI_SOF`,
     `archive_flags = PAK | PKZ`, `preferred_protocol = 36`, admitting
     Protocols `36`, `37`, and `3434`–`3436` while remaining strictly isolated
     from `q1`, `q2`, `q2-demo`, `q2-test`, `q2re`, `gravitybone`, `tfol`,
     `aqtion`, `dday`, and `paintball2`).
   - Added `ClassifySoFDir()` probing `base/pak0.pak` (and loose `base/`
     files) for unambiguous SoF markers (`maps/tsr1.bsp`, `maps/tut1.bsp`,
     `maps/irq1a.bsp`, `pics/console/conchars.m32`, `ghoul/`, `.m32`, `.adp`),
     emitting `FNTECH2_MARKER_SOF` and rejecting mixed-game roots as
     `AMBIGUOUS`.
   - Added a procedural brass dog-tag + crimson sniper-reticle launcher icon
     and architecture-neutral `"Built-in"` badge in `fntech2-launcher`.
2. **Clean-room asset codecs & `IBSP` v46 (`inc/format/sof.h`,
   `src/common/sof_assets.c`, `src/common/sof_ghoul.c`, `inc/common/bsp.h`,
   `src/common/bsp_template.c`, `src/common/bsp.c`)**:
   - Implemented bounds-checked parsers for `.m32` v4 textures (`SoF_DecodeM32`),
     `.ifl` animated image lists (`SoF_ParseIFL`), high-nibble-first 4-bit IMA
     ADPCM `.adp` audio (`SoF_DecodeADPCM`), `pics/sky/*.txt` 6-face skybox
     scripts (`SoF_ParseSkyScript`), `6,272 B` `.fnt` bitmap fonts
     (`SoF_ParseFnt`), ROFF v1 `.rof` motion scripts (`SoF_ParseRoff`), and
     `.sp` Strip localization packages (`SoF_ParseStripPackage`, supporting
     `TEXT_ENGLISH` and `TEXT_LANGUAGE1`).
   - Implemented full clean-room `.ghb` GHOUL model decoding (`SoF_BakeGHB`,
     `SoF_GHBFindSequence`, `SoF_GHBReadSequence`): decodes BOTH uncompressed
     (`377/477`) AND compressed multi-frame (`100/477`, verified across all
     `15,618 / 15,618` retail compressed blocks) `.ghb` files — including
     Section 1 sequences, materials (`diffuse_skin`, translucency & gore-zone
     flags), parts & per-frame visibility bitmasks, exact `(pos, norm, uv)`
     combo indexing, material-group → submesh → part batching with vertex
     compaction, exact LSB-first quantized vertex bitstream decoding (`fc == 1`,
     `mode == 0` biased cumulative deltas, `mode == 1` reference-vertex
     sign-magnitude deltas + unsigned residuals), smooth area-weighted per-frame
     vertex normals, and right-handed `+90°` yaw GHOUL-to-Q2 conversion with CW
     outward triangle winding.
   - Extended `BSP_Load` for `IBSP` v46 (`44 B` faces with `lm_decoupled`
     lightmap projection, `32 B` leaves) and `SoF_NormalizeSurfFlags` mapping
     `SOF_SURF_ALPHA_TEXTURE` → `SURF_ALPHATEST` while stripping SoF-specific
     material/gore bits `24–31`.
3. **OpenGL & Vulkan renderer parity & audio (`src/refresh/images.{h,c}`,
   `src/refresh/models.c`, `src/refresh/gl.h`, `src/refresh/texture.c`,
   `src/refresh/sky.c`, `src/rend_vk/vk_ui.c`, `src/rend_vk/vk_entity.c`,
   `src/rend_vk/vk_world.c`, `src/client/sound/mem.c`)**:
   - Wired `.m32`, `.ifl`, and full multi-frame `.ghb` alias loading
     symmetrically across OpenGL (`MOD_LoadGHB`) and Vulkan
     (`VK_Entity_LoadGHB`).
   - Added `GL_UploadSoFSkyFace` so SoF `pics/sky/*.txt` faces upload directly
     into cubemap slots `0..5` without relying on Quake II's `rt`/`bk`/`lf`/
     `ft`/`up`/`dn` filename suffixes or colliding when a sky script repeats a
     face texture (or uses `none`).
   - Wired `.adp` 4-bit IMA ADPCM decoding with `.wav` ↔ `.adp` extension
     fallback in `S_LoadSound`.
4. **Built-in architecture-neutral server runtime, native HUD & client fixes
   (`inc/sof/sof_game.h`, `src/sof/sof_game.c`, `inc/sof/sof_hud.h`,
   `src/client/sof_hud.c`, `src/server/game.c`, `src/server/main.c`,
   `src/common/common.c`, `src/common/mapdb.c`, `src/client/{cgame_classic.c,
   console.c,download.c,entities.c,keys.c,main.c,precache.c,screen.c,tent.c,
   ui/ui.c}`)**:
   - Implemented `GetSoFGameAPI` (architecture-neutral on both x64 and x86):
     all 12 weapons using real animated first-person
     `ghoul/weapon/inview/*/*.ghb` viewmodels with `IDLE`/`FIRE`/`RELOAD`/`READY`
     sequence playback queried directly from `.ghb` Section 1, 5 equipment
     items, 7 regional hit zones, real BSP entity spawning (`info_player_start`,
     `info_player_deathmatch`, doors/buttons/triggers, pickups, enemies),
     `sv_fps 20`, and JSON save/load persistence.
   - Implemented the native SoF HUD (`pics/interface2/*.m32` status framing
     and `pics/menus/Weapons/w_*.m32` weapon icons) and clean native-camera-space
     first-person weapon animation & cross-weapon frame-switch handling.
   - Populated `MapDB_PopulateSoFFallback` with all 52 retail campaign and
     DM/CTF maps filtered dynamically against mounted VFS `.bsp` entries.
   - Fixed three profile-scoped/shared runtime edge cases:
     - Sanitized retail `default_video.cfg`'s `vid_gamma 0.0` and
       `vid_fullscreen 1` before early `+set` commands for `Com_GameIsSoF()`.
     - Fixed `SVC_DirectConnect` in `src/server/main.c` to preserve spaces
       inside quoted userinfo strings (such as SoF's default `name "John
       Mullins"`) before calling `q2proto_parse_connect` without modifying the
       `q2proto` submodule.
     - Added `sof_asset_exists_locally()` in `src/client/download.c` so UDP
       clients recognize local `.m32`/`.adp` assets and skip spurious
       `.wal`/`.wav` downloads.

## Verification

### Automated builds & test suites

- **Win64 (`meson/build/win64-dev`, `-Dwerror=true`)**: Clean build
  (`fntech2.exe`, `fntech2.ded.exe`, `fntech2-launcher.exe`) + `21 / 21` Meson
  tests PASS (`Fail: 0`), including `sof_compat_tests`, `game_profile_tests`
  (`12` profiles / `10` titles), and `launcher_core_tests`.
- **Win32 (`meson/build/win32-dev`, `-Dwerror=true`)**: Clean build + `21 / 21`
  Meson tests PASS (`Fail: 0`).
- **Python suite (`python -m pytest -q`)**: All contract, documentation,
  link, and source tests PASS.

### Live probes (isolated `.tmp/` `homedir`, windowed `1280×720`)

1. **52-map retail dedicated sweep (Win64 `fntech2.ded.exe`)**: All `52 / 52`
   retail maps (32 campaign + 20 DM/CTF) loaded and spawned with `0` errors.
2. **OpenGL & Vulkan visual parity (Win64 & Win32 `fntech2.exe`)**:
   - Iraq (`irq1a`, Vulkan `sof_vk_irq1a_pistol1.png` & OpenGL
     `sof_gl_irq1a_pistol1.png`): matching golden skybox (`pics/sky/irq.txt`),
     `IBSP` v46 decoupled lightmaps, stonework, real two-handed animated
     `ghoul/weapon/inview/pistol1/pistol1.ghb` with gloved hands & detailed
     slide/sights, world medkit crates, and native HUD.
   - Tokyo (`jpn1`, Vulkan `sof_vk_jpn1_shotgun.png`): alpha-tested chain-link
     fence (`SOF_SURF_ALPHA_TEXTURE` → `SURF_ALPHATEST`), glowing neon signage,
     and animated `ghoul/weapon/inview/shotgun/shotgun.ghb`.
   - Germany (`ger1`, Vulkan `sof_vk_ger1_assault.png`): castle moat, water,
     ladder, dock, stonework, and animated `ghoul/weapon/inview/assaultrifle/assaultrifle.ghb`.
   - New York Subway (`tsr1`, Win64 OpenGL `sof_gl_tsr1_knife.png` showing
     `ghoul/weapon/inview/knife/knife.ghb` with hidden slash-blur parts & Win32
     OpenGL `sof_win32_gl_tsr1.png`), Kosovo (`kos1`, VK & GL), Siberia (`sib1`,
     GL), and Tutorial (`tut1`, DirectSound `22050 Hz` + `play
     weapons/pistol1/fire.adp`, exit `0`).
3. **Official 2000 Demo (`sof-demo`)**:
   - `tsr1` verified on Vulkan (`exit 0`) and OpenGL + OpenAL Soft WASAPI +
     `.adp` playback (`OpenAL initialized.`, `exit 0`).
   - `fntech2.ded.exe` verified on `tut1` (`sky=tut`, `edicts=184`, `exit 0`).
   - *Open issue*: Demo `tut1` on the graphical OpenGL client timed out after
     15–20 s (unlike retail `tut1` and demo `tsr1`); tracked honestly as an open
     item.
4. **Live renderer switch**: Mid-session `r_renderer vulkan` → `r_renderer
   opengl` on `tsr1` (`exit 0`, both screenshots verified).
5. **Cross-process JSON save/load**: `save sof_rt` (process 1, `exit 0`) →
   `load sof_rt` (process 2, `exit 0`, persisted `game.ssv`, `server.ssv`,
   `tsr1.sav`, `tsr1.sv2`).
6. **`.dm2` demo record & playback**: `record sof_rec` (`2,604 B`) →
   `demo sof_rec` (`exit 0`, screenshot verified).
7. **Live UDP multiplayer (Port `28910`, Protocol `36`)**: `fntech2.ded.exe`
   (`deathmatch 1`, `dm/nycdm1`) ↔ `fntech2.exe` (`connect 127.0.0.1:28910`),
   live chat echoed, `0` spurious downloads, screenshot verified, `exit 0`.
8. **Launcher discovery**: `fntech2-launcher.exe --no-system-scan
   --search-folder <sof-retail> --select sof --screenshot launcher_sof.png`
   rendered the brass dog-tag/reticle emblem, `Local folder` source,
   `Built-in` badge, inline Map/Skill pickers, and active `Play` button.
9. **Non-regression**: `q2re` (Win64 Vulkan `base1`, `exit 0`) and `q2` (Win32
   OpenGL `base1`, `exit 0`) verified untouched.

## Honest open limitations

- **Retail binary modules (`gamex86.dll` / `player.dll`)**: Raven Software
  never published an open-source `gamex86.dll`/`player.dll` SDK; fnTech2 uses
  an architecture-neutral clean-room built-in runtime (`GetSoFGameAPI`) rather
  than loading retail 2000 SoF DLLs.
- **Retail wire protocol (`3434`–`3436`)**: Protocol `36` multiplayer between
  fnTech2 peers is live-verified; wire interoperability against retail 2000
  `SoF.exe` servers/clients remains open.
- **GHOUL runtime bolt-on attachment transforms**: Full uncompressed (`377 /
  477`) and compressed multi-frame (`100 / 477`) `.ghb` geometry, sequences,
  and per-frame visibility bitmasks are decoded and rendered; dynamic runtime
  part bolting (attaching separate world-weapon or gore-cap `.ghb` models onto
  character bolt matrices) remains open.
- **Additional SoF-specific formats**: `.rmf` Raven menu files, `.os` Behave
  AI scripting, and `.dms` dynamic music scripts are not yet implemented, and
  Demo `pak0.pak` `tut1` graphical OpenGL startup timeout remains open.
