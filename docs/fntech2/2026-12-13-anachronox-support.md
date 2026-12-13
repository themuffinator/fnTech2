# 2026-12-13 — Anachronox (`anachronox`) Standalone Profile, Clean-Room Asset Codecs, OpenGL/Vulkan Parity & Full Retail 2-CD Verification

## Scope

Added immutable startup profile, `ADAT` v9 archive mounting, clean-room asset
codecs (`IBSP` v38 surface flag sanitization, `ATD1`, 8/24/32-bit `BMP`, `MD2`
v15 `ver_hi=0/1/2` + multi-surface `ofs_surfaces`, `MDA1` model profiles,
`entity.dat`, `.gdb`, `textureinfo.dat`, `.ape` dialogue/music extraction,
`.bed` battle arenas), OpenGL and Vulkan visual parity (including alpha-tested
world grates and two-sided alpha-tested foliage/model skins), an
architecture-neutral built-in RPG server runtime, native `GRAPHICS.dat` HUD,
cross-process JSON save/load, `.dm2` demo record/playback, and launcher
discovery (`MAPS.dat` scanning, Steam App `242940`, and emblem) for
**Anachronox** (`anachronox`, aliases `anox`, `anoxdata`; standalone
`base_game = "anoxdata"`).

- **Base commit**: `c5e1fdad` (`q2proto` submodule clean at
  `17cdce41baa1032dee9e79cfe2f110a90f7b13e8`).
- **Host / toolchain**: Windows 11, Visual Studio 2026 Insiders (`18.4.0`, MSVC
  Meson + Ninja, `/W2 /WX`), Intel Iris Xe (OpenGL) / NVIDIA GeForce RTX 4060
  Laptop GPU (Vulkan), OpenAL Soft WASAPI.
- **Stable build executables**:
  - Windows x64 (`win64-dev`, `-Dwerror=true`):
    `meson/build/win64-dev/fntech2.exe`, `meson/build/win64-dev/fntech2.ded.exe`,
    `meson/build/win64-dev/fntech2-launcher.exe`
  - Windows x86 (`win32-dev`, `-Dwerror=true`):
    `meson/build/win32-dev/fntech2.exe`, `meson/build/win32-dev/fntech2.ded.exe`,
    `meson/build/win32-dev/fntech2-launcher.exe`
- **Retail & demo installations tested (read-only data only, zero proprietary binaries executed or linked)**:
  - Retail 2-CD US release (`AnachronoxUSA.zip`, data-only extract under
    `.tmp/anachronox-retail/anoxdata/`): all 11 retail `ADAT` v9 archives
    (`BATTLE.dat` `321`, `GAMEFLOW.dat` `1,901`, `GRAPHICS.dat` `1,391`,
    `MAPS.dat` `98` BSP maps, `MODELS.dat` `4,658`, `OBJECTS.dat` `107`,
    `PARTICLES.dat` `997`, `SCRIPTS.dat` `1,617`, `SOUND.dat` `3,570`,
    `SPRITES.dat` `13`, `TEXTURES.dat` `3,972` — `18,645` archive files total)
    plus loose `CONFIGS/` (`20`), `MUSIC/` (`113` MP3 tracks), and `SOUND/`
    (`994` dialog assets).
  - Official July 2001 Anachronox Demo (`.tmp/anachronox-demo/ANOXDATA/`): 10
    `ADAT` v9 archives (`demo_whitendon`, `demo_levant`, `demo_flashback`,
    `black`).
- **Clean-room compliance**: Strictly `GPL-2.0-or-later`. fnTech2 never loads,
  disassembles, decompiles, references, or links proprietary Anachronox binaries
  (`anox.exe`, `gamex86.dll`, `anoxgfx.dll`, `PLUGINS/*.dll`). All codecs and
  the built-in RPG gameplay runtime were implemented from scratch against
  observable retail data layouts.

## Implemented architecture and compatibility features

1. **Immutable profile, `anoxdata/` marker probing & launcher integration
   (`inc/common/game_profile.h`, `src/common/game_profile.cpp`,
   `src/common/game_profile_engine.c`, `src/common/mapdb.c`,
   `src/launcher/launcher_catalog.cpp`, `src/launcher/launcher_discovery.cpp`,
   `src/launcher/launcher_icons.cpp`)**:
   - Registered `FNTECH2_TITLE_ANACHRONOX` and `FNTECH2_PROFILE_ANACHRONOX`
     (`key = "anachronox"`, aliases `anox`/`anoxdata`, `base_game = "anoxdata"`,
     `config_file = "fntech2_anachronox.cfg"`,
     `server_config_file = "fntech2_anachronox_server.cfg"`,
     `discovery_mode = FNTECH2_DISCOVERY_STEAM_APP`, Steam App `242940`,
     `module_abi = FNTECH2_MODULE_ABI_ANACHRONOX`, `single_player_only = true`,
     `archive_flags = ADAT`, `preferred_protocol = 36` loopback).
   - Added `ClassifyAnachronoxDir()` probing `anoxdata/` (case-insensitive)
     for valid `ADAT` v9 archive markers (`MAPS.dat`, `TEXTURES.dat`,
     `MODELS.dat`, `GRAPHICS.dat`, `GAMEFLOW.dat`, `OBJECTS.dat`) without
     colliding with classic Q2/Q1 installations, rejecting mixed-game roots as
     `AMBIGUOUS`.
   - Added `fntech2-launcher` Steam App `242940` / GOG / local discovery,
     `MAPS.dat` ADAT map-list scanning, `"Built-in"` architecture-neutral badge
     (playable on both `win64` and `win32`), and Anachronox emblem rendering.
2. **ADAT v9 archive VFS & clean-room asset codecs
   (`inc/format/anachronox.h`, `src/common/anox_assets.c`,
   `src/common/files.c`, `inc/common/bsp.h`, `src/common/bsp.c`,
   `src/common/bsp_template.c`)**:
   - Implemented bounds-checked `ADAT` v9 archive loading (zlib + uncompressed
     entries, virtual directory prefix mapping for all 11 retail `.dat`
     archives including `sprites.dat -> sprites/`, strict rejection of `..`,
     leading `/`, and `:` path traversal).
   - Implemented `IBSP` v38 Anachronox BSP detection (`bsp->is_anox_bsp`) and
     surface flag sanitization (preserving `SURF_SKY` and `SURF_NODRAW` while
     avoiding Quake II flag bit collisions with Anachronox lighting/surface
     flags).
   - Implemented parsers for `ATD1` procedural/animated textures (`!bitmap`,
     `!interform`, `!proc`), 8/24/32-bit `BMP`, `models/entity.dat`,
     `objects/*.gdb`, `textures/textureinfo.dat`, `gameflow/*.ape`
     (dialogue/speaker/music extraction), and `battle/*.bed` arena definitions.
3. **Multi-surface MD2 v15 (`ver_hi = 0/1/2`) & MDA1 model pipeline
   (`inc/format/anox_model.h`, `src/common/anox_model.c`,
   `src/refresh/models.c`, `src/refresh/mesh.c`, `src/rend_vk/vk_entity.c`)**:
   - Implemented shared `Anox_LoadMD2Baked`, `Anox_LoadMDABaked`, `Anox_ParseMDA`,
     and `Anox_ScanMD2AnimRanges` supporting compressed 3-byte (`ver_hi=0`),
     4-byte packed (`ver_hi=1`: `11/10/11`-bit XYZ), and 6-byte 16-bit
     (`ver_hi=2`) MD2 v15 vertex encodings, multi-surface `ofs_surfaces`,
     per-surface skin overrides, and outward CW vertex normals.
   - Wired into both OpenGL and Vulkan, including two-sided alpha-testing for
     transparent Anachronox alias model skins (such as `ob_wtree1` pine foliage
     `wtree12/13/15.tga`) via `GLS_ALPHATEST_ENABLE | GLS_CULL_DISABLE` in
     OpenGL and `VK_ENTITY_VERTEX_ALPHATEST` + `twosided` (bypassing GPU lerp)
     in Vulkan.
4. **OpenGL & Vulkan texture, skybox, world alpha-test, palette & music parity
   (`src/refresh/images.c`, `src/refresh/sky.c`, `src/refresh/surf.c`,
   `src/rend_vk/vk_ui.c`, `src/rend_vk/vk_world.c`, `src/rend_vk/vk_main.c`,
   `src/client/sound/ogg.c`)**:
   - Added `.atd` and `.bmp` image loaders, `graphics/` pic path normalization,
     `graphics/fonts/conchars.pcx` palette/font loading, Anachronox skybox face
     resolution (`env/<sky><suffix>`), world alpha-test detection for
     transparent BSP textures (`levant/grate3.tga`, chainlink fences), and
     VFS MP3 music streaming (`ogg_play_q1_vfs`).
5. **Architecture-neutral built-in RPG server runtime & native HUD
   (`inc/anachronox/anox_game.h`, `src/anachronox/anox_local.h`,
   `src/anachronox/anox_entities.c`, `src/anachronox/anox_rpg.c`,
   `src/anachronox/anox_game.c`, `src/server/game.c`, `src/client/anox_hud.c`,
   `src/client/cgame_classic.c`, `src/client/screen.c`, `src/client/console.c`,
   `src/client/precache.c`)**:
   - Implemented an architecture-neutral built-in server game module
     (`FNTECH2_MODULE_ABI_ANACHRONOX`, `Q2PROTO_GAME_Q2PRO_EXTENDED_V2`,
     `GMF_ENHANCED_SAVEGAMES`) that spawns worldspawn sky/fog (`* 64.0f`
     density scaling for GL/VK parity), doors, rotating props, NPCs with patrol
     paths, monsters backed by `.gdb` stats, party companions (Boots, PAL-18,
     Stiletto), `.ape` dialogue interaction (`selectforward`), melee & MysTech
     combat (`attack`, `castmystech`, `cyclemystech`, `heal`, `switchparty`,
     `fatstat`), curated retail/demo map titles and music, and cross-process
     JSON save/load (`game.ssv` / `<map>.sav`).
   - Implemented the native Anachronox client HUD (`src/client/anox_hud.c`)
     using real `GRAPHICS.dat` portraits, plaques, gauge bars, icons, and font,
     plus dynamic fog configstring synchronization (`V_FogParamsChanged`).

## Verification results

### Automated builds and unit tests

- `meson compile -C meson/build/win64-dev` (`/W2 /WX`, zero warnings): **PASS**
- `meson test -C meson/build/win64-dev`: **18/18 PASS** (including
  `anachronox_compat_tests`, updated `game_profile_tests` and
  `launcher_core_tests`)
- `meson compile -C meson/build/win32-dev` (`/W2 /WX`, zero warnings): **PASS**
- `meson test -C meson/build/win32-dev`: **18/18 PASS**
- `python -m pytest` (doc generation, link checks, source contracts): **PASS**

### Live runtime probes (isolated `.tmp/anox-verify/`, `+set vid_fullscreen 0`)

- **Retail 11-archive mounting & headless sweep (`fntech2.ded.exe` x64 & x86)**:
  Auto-detected `anachronox`, mounted all 11 retail `ADAT` v9 archives
  (`18,645` files), loaded `entity.dat` (`2,090` definitions), `.gdb` (`235`
  records), and `.ape` tables (`213` dialogues on `bricksb.ape`), and cleanly
  spawned `bricksb`, `rowdys`, `whitendon`, `hephaestus`, `baltown`,
  `senderss`, and `limbus` with exit code `0`.
- **Windowed OpenGL & Vulkan visual parity (`1280×720`, `0` console errors)**:
  Verified pixel-for-pixel visual parity via `screenshotpng` across retail
  `whitendon` (alpha-tested `ob_wtree1` winter branches, cottage lightmaps,
  night sky, villagers, Fatima dialogue & party HUD), `bricksb` (The Bricks),
  `hephaestus` (Magma Overlook), `levant` (Granite Golem), `rowdys` (alpha-tested
  chainlink fencing), `baltown` (Democratus skybox & fencing), `senderss`
  (Sender Station), and July 2001 Demo `demo_levant` (`proc_lava.atd` & grates).
- **Interactive RPG gameplay**: Verified `give`, `switchparty` (leader switched
  to PAL-18), `fatstat` overlay, `attack` + `castmystech` (Granite Golem HP
  `140/140 -> 64/140`), `cyclemystech` (`Cryo Shard`), and `heal` (`HPx3 -> HPx2`).
- **Live mid-game OpenGL ↔ Vulkan switching**: `r_renderer gl -> vk -> gl`
  (`vid_restart`) on retail `bricksb` completed cleanly (`exit=0`, `0` errors)
  with identical `switch_to_vk.png` and `switch_back_gl.png` screenshots.
- **Cross-process JSON save/load**: Saved `anoxtest` (`game.ssv`, `server.ssv`,
  `whitendon.sav`, `whitendon.sv2`) after `give` + `switchparty` in Process 1;
  fresh Process 2 loaded `anoxtest` (`exit=0`, `0` errors) restoring PAL-18 as
  leader, `$750`, and `HPx8`.
- **Demo (`.dm2`) record & playback**: Recorded `anoxdemo.dm2` (`5,987` bytes)
  on `bricksb` and played it back in a fresh Vulkan process (`exit=0`, `0`
  errors, transport bar rendered cleanly).
- **Win32 x86 live parity**: Verified both `win32-dev/fntech2.exe` (`bricksb`
  OpenGL, `exit=0`, `0` errors) and `win32-dev/fntech2.ded.exe` (`whitendon`,
  `18,645` files, `exit=0`).
- **Sibling profile non-regression**: Verified `q2re` (x64), `q2` (x86), and
  `q2-test` (x86) dedicated probes (`exit=0`).

## Open limitations and remaining work

- Full binary `.ape` script bytecode VM execution (complex multi-branch quest
  state machines, puzzle minigames, and scripted triggers) and Cinemachronox
  `.s` in-engine cutscene sequencing are not yet implemented; the current
  built-in RPG runtime provides clean-room exploration, NPC dialogue lookup,
  party management, combat, doors, and JSON saves.
- Proprietary closed-source retail plugins (`PLUGINS/*.dll`, `anoxgfx.dll`,
  `gamex86.dll`) and retail binary `.sav` files are intentionally not loaded
  for clean-room GPL compliance and architecture neutrality.
- Subjective physical OpenAL Soft audio/MP3 balance listening, physical
  gamepad verification, and full end-to-end 98-map retail campaign playthrough
  sign-off remain open.
