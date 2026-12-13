# 2026-12-13 — UFO: Alien Invasion 2.5 (`ufoai`) Full Support, Unified OpenGL/Vulkan `R_Mesh3D` Parity & Official 2.5 Verification

## Scope

Added immutable startup profile, `base/0*.pk3` marker probing and archive
mounting, launcher discovery and alien saucer emblem, unified OpenGL and Vulkan
`R_Mesh3D` rendering backend with live `r_renderer` switching, full UFO:AI 2.5
game runtime (`src/ufoai/`), official 32-bit `base/game.dll` API v10 hosting
with honest PE/ELF mismatch diagnostics on 64-bit, cross-process gzipped XML
`.savx` saves, FreeType 2 TrueType font rasterization, GNU `.mo` localization,
OpenAL Soft + FFmpeg audio, and bidirectional TCP Protocol `18` multiplayer
interoperability for **UFO: Alien Invasion 2.5** (`ufoai`, aliases `ufo`,
`ufo-ai`, `ufoalieninvasion`; standalone `base_game = "base"`).

- **Base commit**: `960ccb3d` (`q2proto` submodule clean at
  `17cdce41baa1032dee9e79cfe2f110a90f7b13e8`).
- **Host / toolchain**: Windows 11, Visual Studio 18 Insiders (MSVC
  `19.50.35724`, Meson `1.10.2` + Ninja), Intel(R) Iris(R) Xe Graphics
  (OpenGL) / NVIDIA GeForce RTX 4060 Laptop GPU (Vulkan), OpenAL Soft WASAPI.
- **Stable build executables**:
  - Windows x86 (`win32-dev`): `meson/build/win32-dev/fntech2.exe`,
    `meson/build/win32-dev/fntech2.ded.exe`,
    `meson/build/win32-dev/fntech2-launcher.exe`
  - Windows x64 (`win64-dev`): `meson/build/win64-dev/fntech2.exe`,
    `meson/build/win64-dev/fntech2.ded.exe`,
    `meson/build/win64-dev/fntech2-launcher.exe`
- **Official installation & permitted GPL reference**:
  - Official UFO: Alien Invasion 2.5 Windows release (read-only installation:
    `ufo.exe`, `ufoded.exe`, unmodified 32-bit x86 `base/game.dll`, and `11`
    valid `base/0*.pk3` archives totaling `8,092` files; `0videos.pk3` is empty
    in the base 2.5 Windows distribution and skipped cleanly).
  - Official GPL-2.0-or-later `ufoaiorg/ufoai` repository (`ufoai_2.5` branch,
    pinned at `59e97870caaab03960e4ea7d16b2de3c18898c94`), adapted with all
    original headers preserved and attributed in [`CREDITS.md`](../../CREDITS.md)
    and [`THIRD_PARTY_NOTICES.md`](../../THIRD_PARTY_NOTICES.md).

## Implemented architecture and compatibility fixes

1. **Immutable profile catalog, `base/0*.pk3` probing & launcher
   (`inc/common/game_profile.h`, `src/common/game_profile.cpp`,
   `src/common/game_profile_engine.c`, `src/launcher/`)**:
   - Registered `FNTECH2_TITLE_UFOAI` and `FNTECH2_PROFILE_UFOAI`
     (`key = "ufoai"`, aliases `ufo`/`ufo-ai`/`ufoalieninvasion`,
     `base_game = "base"`, `config_file = "fntech2_ufoai.cfg"`,
     `server_config_file = "fntech2_ufoai_server.cfg"`,
     `module_abi = FNTECH2_MODULE_ABI_UFOAI`, `archive_flags = PK3`,
     `preferred_protocol = 18`).
   - Added deterministic `base/` marker probing (`0base.pk3`, `0ufos.pk3`,
     `0maps.pk3`, `base/ufos/`, `base/game.dll`) without colliding with Quake 1
     or Quake II profiles, rejecting mixed installations as ambiguous.
   - Added `fntech2-launcher` UFO:AI card, emerald-green flying saucer emblem
     (`EmblemKind::UfoAI`), local installation scanning, and honest `x86` badge
     for official 32-bit `base/game.dll`.
2. **Unified OpenGL & Vulkan `R_Mesh3D` renderer bridge
   (`inc/refresh/refresh.h`, `src/refresh/mesh3d.c`, `src/rend_vk/vk_mesh3d.{h,c}`,
   `src/rend_vk/shaders/vk_mesh3d.{vert,frag}`, `src/ufoai/client/renderer/r_fntech2.cpp`)**:
   - Implemented symmetric `R_Mesh3D_BeginView`, `R_Mesh3D_Draw`,
     `R_Mesh3D_EndView`, and `R_Mesh3D_Compile` entry points across both OpenGL
     and Vulkan (`75` validated embedded SPIR-V modules across `9` headers),
     with zero direct OpenGL calls inside `src/ufoai/`.
   - Fixed OpenGL `GL_R_Mesh3D_EndView` VAO (`gl_static.array_object`), GLSL
     program (`gl_backend->clear_state()`), and `gls` state-cache restoration
     so 2D UI compositing stays synchronized after 3D draws.
   - Aligned OpenGL `qglFrontFace(GL_CW)` with Vulkan `VK_FRONT_FACE_CLOCKWISE`
     and UFO:AI's clockwise BSP polygon winding, fixed 3D orthographic depth
     ordering (`mat4_ortho(0, w, h, 0, -9999, 9999)` so `+Z` faces are nearer
     than `-Z` faces for the 3D Earth Geoscape and 3D UI models), aligned
     `R_DrawModelDirect` / `R_DrawAliasModel` with upstream `r_mesh.cpp` tag
     transforms and single-LOD `meshes[0]`, added bilinear `IT_WALL` lightmap
     atlas uploads preserving pre-shifted RMA tile `lmtexcoords`, and sourced
     BSP entity submodel arrays from `r_mapTiles[bsp->maptile]->bsp`.
   - Suppressed fnTech2's console strip popup on `CL_RestartRefresh` /
     `CL_RestartFilesystem` during live `r_renderer` switching (`src/client/main.c`).
3. **Full UFO:AI 2.5 runtime on fnTech2 modern shared systems
   (`inc/ufoai/ufoai_bridge.h`, `src/ufoai/`)**:
   - Adapted the complete `ufoai_2.5` runtime (`286` C++ units): BSP v78
     multi-tile loader, Random Map Assembly (`sv_rma`), 3D grid routing and
     tracing, `.ufo` script engine, TCP Protocol `18` server/client, Battlescape,
     Campaign (`HARD_LINKED_CGAME=1`: 3D Earth Geoscape, 2D flat map, PHALANX
     bases, facilities, research, aircraft, equipment, saves), Skirmish,
     Multiplayer, and declarative UI (`base/ufos/ui/*.ufo`).
   - Replaced legacy `SDL 1.2`, direct OpenGL, `SDL_mixer`, `SDL_ttf`, `mxml`,
     and `libintl` dependencies with fnTech2's shared OpenGL/Vulkan renderers,
     OpenAL Soft + FFmpeg OGG audio, FreeType 2 (`subprojects/freetype-2.15.0`)
     font rasterization, SDL3/native input loop, self-contained C++ XML DOM
     (`src/ufoai/common/xml.cpp`), and self-contained GNU `.mo` catalog reader
     (`src/ufoai/client/cl_i18n.cpp`) with `"en"` fallback for `*msgid:` strings.
   - Verified `GAME_API_VERSION = 10` (`sizeof(game_import_t) == 332`,
     `offsetof(game_import_t, Trace) == 0x2c` on Win32 x86) and PE/ELF
     architecture diagnostics (`Win32 error 193` clear mismatch message on Win64).
   - Fixed `R_LoadImage` pool allocation (`vid_imagePool` via
     `Mem_PoolAllocTypeN`) so `GEO_Shutdown -> Mem_Free(terrainPic)` frees
     cleanly with zero sentinel underflow or leaks.

## Automated tests and shader verification

- **Win64 (`meson/build/win64-dev`, all targets)**: `18 / 18` Meson tests `OK`
  (including `ufoai_compat_tests`, `game_profile_tests`, `launcher_core_tests`,
  `renderer_tests`, `rmlui_core_tests`, `bot_*_tests`, `online_provider_tests`).
- **Win32 (`meson/build/win32-dev`, all targets)**: `18 / 18` Meson tests `OK`
  (including 32-bit `static_assert(sizeof(game_import_t) == 332)` and
  `offsetof(game_import_t, Trace) == 0x2c` in `ufoai_compat_tests`).
- **Vulkan shaders**: `python scripts/gen_vk_shaders.py --check` passed
  (`native Vulkan shaders: fresh; validated 75 embedded modules across 9 headers`).
- **Python contract suites**: `python -m pytest` passed `86 / 86` (including
  `generate_docs_tests.py` and `docs_links_tests.py`).

## Live runtime and bidirectional interoperability evidence

All graphical runs used `+set vid_fullscreen 0` (windowed `1280×720`) with
isolated `.tmp/` `homedir` paths and engine-native `screenshotpng` captures
verified visually:

1. **Dedicated server (`win32-dev/fntech2.ded.exe`)**: Mounted all `11`
   `0*.pk3` archives (`8,092` files), parsed `58` `.ufo` scripts, loaded
   unmodified official 32-bit `base/game.dll`, assembled and routed the
   `26`-tile `+village2` RMA map in `1.0 s`, spawned `10` AI actors, clean
   exit `0`.
2. **Main Menu (OpenGL & Vulkan)**: Verified pixel-identical Main Menu UI,
   FreeType 2 typography, localized text, and cursor rendering across Intel
   Iris Xe OpenGL (`menu_gl.png`) and NVIDIA RTX 4060 Vulkan (`menu_vk.png`).
3. **Campaign — 3D Earth Geoscape, 2D Flat Map, PHALANX Base, Equipment, XML
   `.savx` Cross-Process Save/Load & Multi-Switch (`GL ↔ VK ↔ GL ↔ VK`)**:
   - Verified lit 3D Earth Globe with atmospheric halo, continents, starfield,
     nation labels, and HUD (`geoscape_3d_gl.png` & `geoscape_3d_vk.png`) with
     100% OpenGL ↔ Vulkan visual parity, plus 2D flat map and live VK → GL
     switch (`geoscape2d_vk.png`, `geoscape2d_live_gl.png`).
   - Verified PHALANX Base view (`base_gl.png`, `base_vk.png`) with facilities,
     credits, and employee counts matching across OpenGL and Vulkan.
   - Saved campaign to `slot0.savx` (`97,199 B` XML / `8,641 B` gzipped),
     restarted a fresh `fntech2.exe` process, restored all `21` campaign
     subsystems cleanly, and verified right-side-up 3D weapons/magazines/medikit
     in Equipment UI across OpenGL and Vulkan (`equip_fixed_gl.png`,
     `equip_fixed_vk.png`).
4. **3D Battlescape Tactical Combat (Official 32-bit `base/game.dll`)**:
   - Loaded `+africa` multi-tile BSP v78 tactical battle (`16,706` triangles)
     with smooth bilinear daylight lightmaps, zero RMA tile seams, BSP entity
     submodels, `7` PHALANX soldiers, spotted alien Ortnok
     (`"Enemy spotted: Ortnok!"`), tactical HUD (`Hans Zamora`, 8-level slicer,
     3D sniper rifle slot), and live `r_renderer vulkan` mid-mission switch
     (`showcase_battle_gl.png` & `showcase_battle_vk.png`), clean exit `0`.
5. **Bidirectional TCP Protocol `18` Multiplayer Interoperability**:
   - **Direction A (Official `ufoded.exe` on `127.0.0.1:27915` ↔ fnTech2 Win32
     Vulkan client)**: Protocol `18` handshake and map checksum verified,
     `26`-tile RMA `+village2` (`47,502` triangles) loaded,
     `FnTech2Client has joined team 2`, live Vulkan multiplayer lobby verified
     (`mp_dirA_vk.png`), clean disconnect, exit `0`.
   - **Direction B (fnTech2 Win32 `fntech2.ded.exe` on `127.0.0.1:27910`
     hosting official 32-bit `base/game.dll` ↔ Official Retail `ufo.exe`)**:
     `RetailUfoClient is connecting...`, `connection attempt from 127.0.0.1`,
     `RetailUfoClient has been randomly assigned to team 1`, clean disconnect,
     retail `ufo.exe` exited `0`.
6. **Win64 PE Architecture Mismatch Diagnostic (`win64-dev/fntech2.ded.exe`)**:
   - Logged honest, actionable rejection of 32-bit `base/game.dll` (`Win32 error
     193`) advising a matching 32-bit Win32 build, exited cleanly with code `1`
     without crashing.
7. **Launcher Discovery (`win32-dev/fntech2-launcher.exe`)**:
   - Discovered the read-only UFO:AI 2.5 folder via `--search-folder`,
     classified it as `UFO: Alien Invasion` (`Local folder`, `x86` badge), and
     rendered the custom alien saucer emblem (`launcher_ufoai.png`, exit `0`).
8. **Multi-profile non-regression**:
   - Verified `q2re` (`win64-dev`, `base1`, exit `0`), `q2` (`win32-dev`,
     `base1`, exit `0`), `q2-test` (`win32-dev`, `demo1`, exit `0`), and `q1`
     (`win64-dev`, `e1m1`, exit `0`) remain unaffected.

## Accepted differences and open limitations

- **Architecture boundary**: Official Windows UFO:AI 2.5 ships 32-bit x86
  `base/game.dll`, requiring `win32-dev` on Windows; `win64-dev` honestly
  rejects 32-bit DLLs and supports matching 64-bit `game.dll` / `game.so`.
- **Minor UI clip quirk**: In the Equipment screen, 3D weapons, magazines, and
  medikit render accurately, while the soldier preview body/head model is
  slightly vertically offset inside its UI clip rectangle.
- **Open verification items**: Full multi-month end-to-end campaign playthrough
  (Geoscape UFO interception, base defense, research tree completion, and alien
  base assault), subjective physical audio listening balance, and Linux/macOS
  live builds remain open.
- **Unrelated host issue noted**: `src/windows/debug.c:115` opens a blocking
  `MessageBoxA` on unhandled exceptions even when `Com_IsHeadless()` is true
  (unlike `src/windows/system.c:864`).
