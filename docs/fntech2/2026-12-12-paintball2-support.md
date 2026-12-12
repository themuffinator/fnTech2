# 2026-12-12 — Digital Paint: Paintball 2 (`paintball2`) Standalone Support, SKM1+SKP Baker, OpenGL/Vulkan Parity & Retail Build 48 Verification

## Scope

Added immutable startup profile, filesystem, SKM1+SKP skeletal model baker,
`hr4/` high-resolution texture pipeline, Paintball 2 Protocol `34` client
extensions, native HUD, launcher emblem/discovery, and OpenGL + Vulkan parity
support for **Digital Paint: Paintball 2** (`paintball2`, aliases `pb2`,
`pball`, `dpball`; standalone `base_game = "pball"`).

- **Base commit**: `b53505f9` (on top of `e95c9dbd`, `q2proto` submodule
  clean at `17cdce41baa1032dee9e79cfe2f110a90f7b13e8`).
- **Host / toolchain**: Windows 11, Visual Studio 18 Insiders (MSVC
  `19.50.35724`, Meson + Ninja), Intel Iris Xe (OpenGL) / NVIDIA GeForce
  RTX 4060 Laptop GPU (Vulkan), OpenAL Soft WASAPI.
- **Stable build executables**:
  - Windows x86 (`win32-dev`, `-Dwerror=true`):
    `meson/build/win32-dev/fntech2.exe`, `meson/build/win32-dev/fntech2.ded.exe`,
    `meson/build/win32-dev/fntech2-launcher.exe`
  - Windows x64 (`win64-dev`): `meson/build/win64-dev/fntech2.exe`,
    `meson/build/win64-dev/fntech2.ded.exe`,
    `meson/build/win64-dev/fntech2-launcher.exe`
- **Retail installation & permitted GPL reference**:
  - Official Digital Paint: Paintball 2.0 Alpha Build 48
    (`paintball2_build048_full.exe`, released 2026-04-03), installed read-only
    at `E:\Games\Paintball2` (`1,929` files, official 32-bit x86
    `pball\gamex86.dll` + `dp_botlib.dll` + `paintball2.exe`, 13 bundled maps,
    24 `.skm`/`.skp` skeletal models, 299 `hr4/` high-res textures).
  - Official GPL-2.0-or-later Build 49 source repository
    (`https://github.com/rorgoroth/DigitalPaintball2`) used as reference for
    SKM1+SKP binary format, HUD stat indices, `CS_SKY` fog suffix syntax,
    Protocol `34` `TE_PAINT_GRENADE`/`TE_DEBUG_LINE` and `PRINT_*` wire
    contracts (credited in `CREDITS.md` and `THIRD_PARTY_NOTICES.md`).

## Implemented architecture and compatibility fixes

1. **Profile catalog, deterministic `pball/` probing & ABI policy
   (`inc/common/game_profile.h`, `src/common/game_profile.cpp`,
   `src/common/game_profile_engine.c`)**:
   - Registered `FNTECH2_TITLE_PAINTBALL2` and `FNTECH2_PROFILE_PAINTBALL2`
     (`key = "paintball2"`, aliases `pb2`/`pball`/`dpball`, `base_game = "pball"`,
     `config_file = "fntech2_paintball2.cfg"`,
     `server_config_file = "fntech2_paintball2_server.cfg"`,
     `discovery_mode = FNTECH2_DISCOVERY_EXPLICIT`,
     `module_abi = FNTECH2_MODULE_ABI_PAINTBALL2`,
     `archive_flags = PAK | PKZ`, `preferred_protocol = 34`, allowing
     Protocol `34` and `36` plus `26`–`34` demos while strictly isolating
     `q1`, `q2-test`, `q2re`, and `tfol`).
   - Added `ClassifyPaintball2Dir()` probing loose `pball/` markers
     (`maps/pb2dm1.bsp`, `arenaball.bsp`, `midnight2.bsp`, `castle1.bsp`,
     `pics/mask_{r,b,p,y}.tga`, `players/male/tris.skm`, `players/male/pb2r.skin`,
     `configs/default.cfg`) and `.pak`/`.pkz` archive entries strictly when
     `baseq2/` yields no recognized markers — preserving classic Quake II +
     `pball/` mod installs as `q2` and flagging mixed standalone `dday/` +
     `pball/` or `action/` + `pball/` roots as `AMBIGUOUS`.
   - Stated the official module boundary honestly: retail Paintball 2 ships
     32-bit x86 `pball/gamex86.dll` (requires `win32-dev` on Windows).
2. **Filesystem, server, mapdb & `game3_proxy` (`src/common/files.c`,
   `src/common/mapdb.c`, `src/server/main.c`, `src/server/save.c`,
   `src/server/game3_proxy/game3_proxy.c`)**:
   - Executed `configs/default.cfg` during startup for `Com_GameIsPaintball2()`.
   - Added `MapDB_PopulatePaintball2Fallback()` (`pb2dm1`, `arenaball`,
     `midnight2`, `castle1`, `hca_fort`, `siegecastle`, `bombsaway`,
     `pball_shreds1`, plus dynamic `maps/*.bsp` scanning).
   - Defaulted `sv_fps` to stock `10 Hz` for `paintball2`, enabled classic
     save handling, and added `Com_GameIsPaintball2()` / `pball` to
     `game3_needs_basedir_cwd()` so `gamex86.dll`'s relative stdio calls
     (`pball/configs/rotation.txt`, `pball/maps/ent/*.ent`,
     `botnav/*.botnav`, `dp_botlib.dll`) resolve cleanly from any launch CWD.
3. **Shared SKM1+SKP skeletal baker & `hr4/` texture pipeline
   (`inc/format/skm.h`, `src/common/skm.c`, `src/refresh/models.c`,
   `src/refresh/images.c`, `src/rend_vk/vk_entity.c`, `src/rend_vk/vk_ui.c`,
   `src/rend_vk/vk_world.c`)**:
   - Implemented a bounds-checked hierarchical SKM1 + SKP pose baker
     (`SKM_BakeFromBuffers`, `SKM_LoadBaked`, `SKM_FreeBaked`) validating
     header filesize, bone hierarchy, vertex/weight/reference bounds, and
     supporting optional `<stem>.cfg` `import`, `<shader>.skinlist`,
     multi-mesh team `.skin` files (`pb2{r,b,p,y}.skin`), and extension-aware
     default skin path resolution (avoiding double `.tga.pcx`/`.jpg.pcx`
     extensions on `w_spyder.skm`, `w_autom.skm`, `w_trrac.skm`, `w_vm68.skm`).
   - Wired `.md2` → `.skm` automatic upgrade and multi-mesh per-mesh GPU
     rendering, shadows, and team skin selection (`clientinfo_t.skm_skinnum`)
     across **both** OpenGL (`MOD_LoadSKM`) and Vulkan (`VK_Entity_LoadSKM`).
   - Implemented Paintball 2 `hr4/` 4× high-resolution texture lookup
     (`Paintball2_BuildHr4Path`, dividing logical UV dimensions by 4) and
     logical dimension overrides (`Paintball2_OverrideLogicalDimensions` for
     `anum_0..9`, `*_flag1`, `ksplat2`) across both OpenGL and Vulkan.
   - Fixed Vulkan world sky portal culling (`VK_World_DrawableFace` in
     `src/rend_vk/vk_world.c`) to permit `SURF_SKY | SURF_NODRAW` (`0x85`)
     faces (matching OpenGL `src/refresh/surf.c`), fixing black skyboxes on
     Paintball 2 outdoor maps under Vulkan.
4. **Protocol `34` client extensions, remote download parity & native HUD
   (`src/client/main.c`, `src/client/parse.c`, `src/client/precache.c`,
   `src/client/download.c`, `src/client/tent.c`, `src/client/entities.c`,
   `src/client/screen.c`, `src/client/cgame_classic.c`)**:
   - Defaulted `skin` to `"male/pb2b"`, registered `build = "48"`
     (`CVAR_USERINFO | CVAR_SERVERINFO | CVAR_ROM`) to satisfy `gamex86.dll`'s
     `sv_minclientbuild` check, defaulted loopback to Protocol `34`, and added
     a clean `svextensions` command handler for retail Paintball 2 servers.
   - Stripped Paintball 2's `CS_SKY` fog suffix (`"pbsky4 fogd 0 0 0 0"` →
     `"pbsky4"`) in `CL_SetSky()` and `download.c` so both OpenGL and Vulkan
     load `1024×1024` `env/hr4/*.jpg` skyboxes.
   - Intercepted `TE_PAINT_GRENADE` (`123`) and `TE_DEBUG_LINE` (`124`) before
     `q2proto` (keeping `q2proto/` upstream-clean), registered Paintball 2
     splat models/sounds in `tent.c`, stripped Paintball 2 format codes
     (`133`–`136`) in prints/centerprints, formatted `PRINT_CHATN*` (`20`–`25`),
     and suppressed binary metadata prints (`PRINT_ITEM`, `PRINT_EVENT`,
     `PRINT_SCOREDATA`, `PRINT_PINGDATA`, `PRINT_MAPLISTDATA`, `PRINT_HUD_INFO`).
   - Added Paintball 2 local replacement checks in `download.c` (recognizing
     `.jpg`/`.tga`/`.png`/`hr4/`/`.skm`/`.skin` replacements and skipping
     Rerelease `tags/` and omitted Q2 sexed death/pain sounds) so joining a
     remote retail server completes with `0` spurious UDP downloads.
   - Implemented the native Paintball 2 HUD (`HUD_DrawPaintball2()`,
     `cl_hudstyle` default `1`) with `anum_0..9`/`anum_minus`, team mask, CO2
     canisters/bar, guntemp meter, barrel, hopper, paint count, grenades, alive
     indicators, team flag scores, kills/streak, player ID, and time left.
5. **Launcher, attribution & unit tests (`src/launcher/launcher_catalog.cpp`,
   `src/launcher/launcher_icons.cpp`, `tests/skm_tests.c`,
   `tests/game_profile_tests.cpp`, `tests/launcher_core_tests.cpp`,
   `CREDITS.md`, `THIRD_PARTY_NOTICES.md`)**:
   - Added procedural multi-team paintball splat + glossy yellow paintball
     emblem (`EmblemKind::Paintball2`) and `"Digital Paint: Paintball 2 (pball)"`
     mod display name.
   - Added `tests/skm_tests.c` covering valid multi-bone/multi-mesh SKM1+SKP
     baking, truncated/oversized/cyclic/bad-magic malformed input rejection,
     `Paintball2_BuildHr4Path()`, and `Paintball2_OverrideLogicalDimensions()`.

## Verification evidence

- **Automated tests**:
  - `win32-dev` (`-Dwerror=true`): `14 / 14` Meson C/C++ suites PASS
    (including `skm_tests`, `game_profile_tests` with `10` profiles / `8`
    titles, and `launcher_core_tests`).
  - `win64-dev`: `14 / 14` Meson C/C++ suites PASS.
  - `pytest tests/`: verified 100% pass after regenerating docs.
- **Live runtime, rendering, demo & interop probes** (all against read-only
  official Build 48 installation `E:\Games\Paintball2` with isolated `.tmp/`
  home directories, `+set vid_fullscreen 0 +set in_enable 0 +set in_nograb 1`,
  and engine `screenshotpng` captures):

| Probe | Build / Arch | Native Module | Outcome (observed) |
| --- | --- | --- | --- |
| Win32 dedicated 6-map sweep (`pb2dm1`, `arenaball`, `midnight2`, `castle1`, `hca_fort`, `siegecastle`, `com_gameProfile auto`) | `win32-dev` (x86) | Official `pball\gamex86.dll` + `dp_botlib.dll` | **PASS** (`EXIT=0`) — auto-detected `paintball2`, executed `configs/default.cfg`, loaded 54 CMDlist entries, 13 rotation maps, `.ent` overrides, and cycled all 6 maps cleanly. |
| Win32 OpenGL client (`arenaball`, `castle1`, `pb2dm1` + `DPBot01..04`) | `win32-dev` (x86) | Official `pball\gamex86.dll` | **PASS** (`EXIT=0`, Protocol `34`) — crisp `1024×1024` `env/hr4/pbsky4*.jpg` skybox, `hr4/` world textures, full 7-mesh SKM1+SKP skeletal player (`DPBot03`, `pb2b.skin`) + SKM world weapons, flying paintballs, native Paintball 2 HUD (`pb2_gl_arenaball.png`, `pb2_gl_castle1.png`). |
| Win32 Vulkan client (`arenaball`, `castle1` + `DPBot01..04`) | `win32-dev` (x86) | Official `pball\gamex86.dll` | **PASS** (`EXIT=0`, Protocol `34`) — RTX 4060 Vulkan parity matching OpenGL: `env/hr4/pbsky4*.jpg` skybox via `SURF_SKY \| SURF_NODRAW` fix, `hr4/` textures, SKM players/weapons, native Paintball 2 HUD (`pb2_vk_arenaball.png`, `pb2_vk_castle1.png`). |
| Protocol `34` `.dm2` demo record & playback (`arenaball`) | `win32-dev` (x86) | Official `pball\gamex86.dll` | **PASS** (`EXIT=0`) — recorded `8,727 B` `demos/pb2_test.dm2` and played back cleanly (`904,945 B` screenshot). |
| Interop Direction A: fnTech2 Win32 Vulkan client → Official retail `paintball2.exe` Build 48 dedicated server (`UDP 27922`, Protocol `34`) | `win32-dev` (x86) | Official `paintball2.exe` + `gamex86.dll` | **PASS** (`EXIT=0`) — instant Protocol `34` connection with `0` spurious UDP downloads, passed `build=48` check, rendered `arenaball` with HD skybox, MOTD, pickups, and live HUD (`pb2_interop_dirA.png`). |
| Live UDP Protocol `34` server check: fnTech2 Win32 OpenGL client ↔ fnTech2 Win32 `fntech2.ded.exe` (`UDP 27923`, `castle1`) | `win32-dev` (x86) | Official `pball\gamex86.dll` | **PASS** (`EXIT=0`) — `unnamed entered the game (build 48)`, team switch `*Blue -> *Red`, `status` confirmed UDP Protocol `34` client. |
| Interop Direction B: Official retail `paintball2.exe` Build 48 graphical client → `fntech2.ded.exe` (`UDP 27923`) | `win32-dev` (x86) | Official `paintball2.exe` | **BLOCKED ON HOST (RETAIL CLIENT)** — on this Windows 11 host, retail `paintball2.exe` in graphical client mode spins inside `Loading ref_pbgl.dll` (burning CPU without creating a window or reaching network init); left honestly open in the ledger. |
| Non-regression probes (`q2`, `q2-test`, `q2re`, `q1`) | `win32-dev` / `win64-dev` | Profile native modules / `progs.dat` | **PASS** (`EXIT=0`) — `auto` detection and map spawn verified cleanly across all checked profiles. |

## Honest limitations and observed upstream notes

- **Architecture boundary**: Official Paintball 2 Build 48 ships 32-bit x86
  `pball\gamex86.dll` (`dp_botlib.dll`), requiring the 32-bit `win32-dev` build
  on Windows. A 64-bit `win64-dev` build cannot load 32-bit `gamex86.dll`
  directly without a user-compiled 64-bit module.
- **Interop Direction B (retail graphical client → fnTech2 server)**: Could not
  be completed on this Windows 11 host because retail `paintball2.exe` stalls
  inside its own `ref_pbgl.dll` / `testw.dat` startup before reaching network
  initialization. Direction A (fnTech2 client → retail `paintball2.exe`
  dedicated server) and `fntech2.exe` ↔ `fntech2.ded.exe` UDP Protocol `34`
  are live-verified.
- **Paintball 2 client-side extras not yet implemented**: Interactive
  Paintball 2 custom `.txt` menu scripts, live scoreboard/maplist/vote UI from
  `PRINT_SCOREDATA`/`PRINT_PINGDATA`/`PRINT_MAPLISTDATA`, 3D world flag-cap
  indicators from `PRINT_HUD_INFO`, colored `char_colors.tga` text rendering
  (control codes are cleanly stripped instead), and `CS_SKY` volumetric fog
  activation (`fog`/`fogd` parameters are stripped so skyboxes load cleanly)
  remain open enhancements.
- **Benign upstream Build 48 `gamex86.dll` log notices**: Official Build 48
  `pball\gamex86.dll` emits `game leaked 40976 bytes of memory (1 object)` on
  map change/shutdown and `botnav/*.botnav version differs (1 != 3)` on some
  bundled maps; these originate inside the unmodified official Build 48 DLL.
