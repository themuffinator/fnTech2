# 2026-12-13 — SiN / SiN Gold (`sin`) Profile, Asset Pipeline & v13/v14 ABI Support

## Scope and intent

Implement clean-room `GPL-2.0-or-later` support for Ritual Entertainment's
**SiN** (1998) / **SiN Gold** (`sin` startup profile, aliases `sin-gold`,
`singold`, `sin1`, `wages-of-sin`, `base_game = "base"`, Steam App `1313`,
supporting *Wages of Sin* `2015/` and *SiN Capture the Flag* `ctf/` mods) plus
`SRPK` `.sin` archive loading so legitimate real SiN assets from
`SiN Reloaded Demo` (`base/pak0.sin`) can be mounted, animated, and rendered
live across OpenGL and Vulkan alongside a clean-room SiN API v14 ABI probe
module (`sin_probe_game`).

## Provenance and licensing

- All new code is clean-room original `GPL-2.0-or-later` built on fnTech2's
  `q2repro` / `Q2PRO` / `q2proto` / `WORR` baseline and black-box inspection of
  published SiN file formats and module ABI contracts.
- No proprietary or retail game assets, DLLs, or reverse-engineered KEX engine
  code were incorporated or staged.
- Local read-only asset source used for verification:
  `E:\SteamLibrary\steamapps\common\SiN Reloaded Demo\base\pak0.sin` (`SRPK`,
  `3,954` entries including real `RBSP` v1 maps `silo.bsp` & `museum.bsp`,
  `304` `.swl` textures, `136` `.def` definitions, `108` `.sbm` meshes,
  `650` `.sam` animations, `29` `.spr` sprites, `.mus` music scripts, `pics/`,
  `env/`, and `default.cfg`). No retail 1998 *SiN* / *SiN Gold* installation
  (`sin.exe`, `SPAK` `pak0.sin`, retail 32-bit `gamex86.dll`) was present on
  this host; those retail gates are explicitly kept `PARTIAL`/`OPEN` in
  `COMPATIBILITY.md`.

## Summary of implementation

1. **Profile catalog, discovery & launcher (`inc/common/game_profile.h`,
   `src/common/game_profile.cpp`, `src/common/game_profile_engine.c`,
   `src/common/gamedll.c`, `src/common/mapdb.c`, `src/launcher/`)**:
   - Registered the 12th profile `FNTECH2_PROFILE_SIN` (`key = "sin"`,
     `base_game = "base"`, `config_file = "fntech2_sin.cfg"`,
     `server_config_file = "fntech2_sin_server.cfg"`, Steam App `1313`,
     `FNTECH2_MODULE_ABI_SIN`, `FNTECH2_ARCHIVE_SIN`,
     `FNTECH2_PROTO_FAMILY_SIN`, protocols `1038`, extended `.dm2` `3436`, and
     retail SiN `41`).
   - Added `ClassifySiNDir()` probing `SPAK`/`SRPK`/`RBSP`/`SDEF` markers
     without colliding with Quake I/II installs, natural `.sin < .pak < .pkz`
     ordering, root-directory `gamex86.dll` fallback, `MapDB_PopulateSiNFallback()`,
     `EmblemKind::SiN`, `.sin` `SPAK`/`SRPK` map scanning, and `2015` (*Wages of
     Sin*) / `ctf` (*SiN Capture the Flag*) mod labels.
2. **Archive, BSP, texture, model, sprite & music pipelines (`inc/format/sin.h`,
   `src/common/files.c`, `src/common/sin_assets.c`, `src/common/sin_model.c`,
   `src/common/bsp_template.c`, `src/common/bsp.c`, `src/refresh/`,
   `src/rend_vk/`, `src/client/sound/ogg.c`)**:
   - Bounds-checked `load_spak_file()` and `load_srpk_file()` `.sin` loaders in
     `files.c` with `"base"` reservation and `pak0.sin` checks.
   - `RBSP` v1 loader (`fmt_idx = 2`) handling `180 B` texinfo (retaining SiN
     surface metadata), `36 B` faces (`styles[16]`), `8 B` brushsides,
     `20`-lump `maxpos` so `BSPX` `DECOUPLED_LM` and `FACENORMALS` load cleanly,
     and `BSP_MapSiNSurfFlags` avoiding Q2 `SURF_TRANS33/66` collisions.
   - `.swl` mipmapped 8-bit paletted texture decoder (`IMG_LoadSWL`, `IM_SWL`)
     scanning all `256` palette entries for magenta `(255, 0, 255)` color-key
     transparency with 8-neighbor RGB bleed (and index `255` fallback when
     `SIN_SWL_FLAG_MASKED` has no magenta entry), DX10/BC7 `.dds` fallback into
     `.swl` in both OpenGL (`images.c`) and Vulkan (`vk_ui.c`), fallback
     grayscale palette when `colormap.pcx` is absent, and `SURF_ALPHATEST`
     cutouts on transparent `.swl` walls and bmodels in both OpenGL (`surf.c`)
     and Vulkan (`vk_world.c`, `vk_entity.c`).
   - Full `SDEF` (`.def`) + `SBM` + `SAM` animated model baker and `SPRT`
     (`.spr`) sprite loader shared by OpenGL (`models.c`) and Vulkan
     (`vk_entity.c`), fixing frame-header-relative `SAM ` v1 vertex offsets
     (`fh_ofs + ofs_verts`) so all multi-frame animations decode cleanly with
     zero vertex corruption.
   - `.mus` interactive soundtrack parser and OpenAL playback via `OGG_Play()`
     → `ogg_play_q1_vfs()` → `Sin_LoadMusicScript()`.
3. **Isolated SiN API v13/v14 server proxy & client HUD (`inc/shared/sin_game.h`,
   `src/server/sin_proxy/`, `src/server/game.c`, `src/server/main.c`,
   `src/client/main.c`, `src/client/precache.c`, `src/client/screen.c`)**:
   - Frozen clean-room ABI structs (`_Static_assert` verified 90 pointer-sized
     `sin_game_import_t` slots, 29 `sin_game_export_t` fields, `q_gameabi` on
     `trace`/`fulltrace`, `GetGameApi` + `GetGameAPI` lookup).
   - `Sin_Pmove` (feet-at-origin `0..72` standing / `0..36` crouch / `0..32`
     hoverbike, ladders, water, 6-axis gravity), Möller–Trumbore `fulltrace`
     hit-location raycasting (with NULL-`passedict` guard), `CreateSurfaces`/
     `Surf_NumSurfaces`/`Surf_Surfaces`, all 24 model/anim/frame/skin/group/bone
     queries, per-model & global weighted aliases, `Sin_CalcCRC` (CCITT CRC-16
     `0x29B1`), `SoundLength` WAV duration, `SIN_CS_SOUNDTRACK -> CS_CDTRACK`
     remapping, `viewoffset` height splitting (`feet_z + 66` → `origin.z + 44`,
     `viewoffset.z = 22`) + `PMF_NO_PREDICTION`, `gunmodelindex`/`gunanim`/
     `gunframe` syncing, and ASCII85/JSON savegame round-trip.
   - `HUD_DrawSiN()` rendering real SiN HUD art (`p_health_50.tga`,
     `a_vest.tga`, `anum_0..9.tga`, `exitsign_1..8.tga`, `i_ammo_asrifle.tga`)
     with head/body/legs armor zone breakdown, clip/reserve ammo, and powerup
     timer.

## Verification evidence

- **Environment**: Windows 11, Visual Studio 2022 MSVC `19.44.35222` (`x64` &
  `x86`), OpenGL (`Intel(R) Iris(R) Xe Graphics`), Vulkan (`NVIDIA GeForce RTX
  4060 Laptop GPU`), OpenAL Soft WASAPI, base commit `8bd90a65`, `q2proto`
  `17cdce41baa1032dee9e79cfe2f110a90f7b13e8`.
- **Clean builds & automated C/C++ unit tests**:
  - `meson/build/win64-dev`: clean build, **17 / 17** Meson tests `OK`
    (including `sin_compat_tests`, `game_profile_tests`, `launcher_core_tests`).
  - `meson/build/win32-dev`: clean build, **17 / 17** Meson tests `OK`.
- **Live SiN probes (`E:\SteamLibrary\steamapps\common\SiN Reloaded Demo`,
  isolated `.tmp/` `homedir`, windowed `+set vid_fullscreen 0`)**:
  - **Win64 & Win32 dedicated (`fntech2.ded.exe` + `sin_probe_game.dll`)**:
    `SRPK` mounted `3,954` files; `silo` (`8,018` RBSP surfaces, `98` bmodels)
    and `museum` (`3,520` RBSP surfaces, `62` bmodels) both reported
    `api=14 crc=0x29b1 gun_anims=15 gun_groups=3 bone=1/1 galias=models/10mm.def
    wav_len=0.980 fulltrace=1 mult=1.00`.
  - **Win32 root-directory `gamex86.dll` fallback**: loaded
    `sin_win32_root\gamex86.dll` cleanly with identical `SIN_PROBE_CHECK`.
  - **Auto-detection (`+set com_gameProfile auto`)**: auto-selected `sin`
    (`base=base`, `fntech2_sin_server.cfg`, `retail=gamex86.dll/x86`) and listed
    12 profiles in `gameList`.
  - **Win64 & Win32 windowed OpenGL & native Vulkan visual parity**:
    `silo` courtyard (`sin_silo_models_gl.png` / `sin_silo_models_vk.png`) and
    `museum` grand hall (`sin_museum_hall_gl.png` / `sin_museum_hall_vk.png`,
    plus Win32 `sin_win32_gl.png` / `sin_win32_vk.png`) visually inspected via
    engine `screenshotpng`: world `.swl` textures, `DECOUPLED_LM` lightmaps,
    razor-wire `.swl` magenta cutout transparency (`0` magenta fringing),
    skyboxes, multi-frame animated `tech_guard_museum.def` & `grunt_ass.def`
    (zero vertex spikes), `view_asrifle.def`, `.mus` (`silonorm.wav`) OpenAL
    audio, and full SiN HUD matched pixel-for-pixel between OpenGL and Vulkan.
  - **Save/load round-trip**: `save sinverify` (`WriteLevel ok frames=13`,
    `WriteGame ok marker=7777`) → `load sinverify` (`ReadGame ok marker=7777
    health=100`, `ReadLevel ok frames=13`, `ClientBegin`).
  - **Demo playback & live renderer switch**: recorded `sinmuseum.dm2` (`4 kB`)
    and `sindemo.dm2` (`5,038 B`) over extended demo protocol `3436`; played
    back `sinmuseum.dm2` starting on OpenGL (`sin_demo_gl.png`) and switching
    live to Vulkan mid-demo (`sin_demo_vk_live.png`, `69%` progress).
- **Multi-profile non-regression**:
  - `q2re` (Win64 stock retail `game_x64.dll` on `base1`): `PASS`.
  - `q1` (Win64 retail `E:\Games\Quake` `start`): `PASS`.
  - `q2` (Win32 retail `E:\Games\q2Clean\baseq2\gamex86.dll` on `base1`): `PASS`.
  - `q2-test` (Win32 October 1997 `E:\Games\Q2TEST\gamex86.dll` on `demo1`): `PASS`.

## Remaining open items

- Live runtime verification against a legitimate retail 1998 *SiN* / *SiN Gold*
  installation (`sin.exe`, 32-bit `gamex86.dll`, retail `SPAK` `pak0.sin`) and
  *Wages of Sin* (`2015/`).
- Retail SiN Protocol `41` wire multiplayer interoperability and retail
  `.ssv`/`.sav` savegame exchange with `sin.exe`.
- Interactive 3D in-world computer consoles (`SIN_SVC_CONSOLE_COMMAND`).
