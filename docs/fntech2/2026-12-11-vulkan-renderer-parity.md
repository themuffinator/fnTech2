# 2026-12-11 — Vulkan renderer option & OpenGL/Vulkan parity

Machine-readable companion:
[`2026-12-11-vulkan-renderer-parity.json`](2026-12-11-vulkan-renderer-parity.json).

## Summary

Added a selectable **Vulkan** renderer (`r_renderer vulkan`, alongside default
`r_renderer opengl`) to **fnTech2** (`0.1.0`) behind an in-process
`refexport_t` dispatch boundary (`src/renderer/renderer.c`), adapted from
[WORR](https://github.com/DarkMatter-Productions/WORR) (`cae4f51b8c6a6cda5a18419ac54645c0a767adb9`,
`GPL-2.0-or-later`), and brought both OpenGL (`src/refresh/`) and Vulkan
(`src/rend_vk/`) backends to non-regressive parity across Windows x64 (`q2re`)
and Windows x86 (`q2`).

## Key implementation facts

- **Modular dispatch & live switching**:
  - `inc/renderer/renderer_backend.h` and `src/renderer/renderer.c` route all
    `R_*` entry points through the active `refexport_t` (`GL_GetRefAPI()` or
    `VK_GetRefAPI()`), selected by `r_renderer` (`CVAR_ARCHIVE | CVAR_REFRESH`,
    exposed in `src/client/ui/q2pro.menu` under **Video Setup -> renderer**).
  - Changing `r_renderer` at runtime triggers `CL_RestartRefresh(true)`
    (full teardown including `Z_LeakTest(TAG_RENDERER)` and clean re-init of
    the new backend and video driver). If Vulkan initialization fails or no
    Vulkan runtime is installed, `CL_InitRefresh()` falls back automatically to
    OpenGL.
- **Dynamic `VK_NO_PROTOTYPES` Vulkan loader (`src/rend_vk/qvk.{h,c}`)**:
  - Compiles against Vulkan C headers only (no static `vulkan-1.lib` linkage),
    loading `vulkan-1.dll` (Windows x64 `System32` and Windows x86 `SysWOW64`),
    `libvulkan.so.1` (Linux), or `libvulkan.1.dylib` (macOS) dynamically via
    `Sys_LoadLibrary`.
  - 48 embedded SPIR-V modules across 8 generated headers
    (`src/rend_vk/vk_*_spv.h`) compiled from 28 GLSL shaders under
    `src/rend_vk/shaders/` via `scripts/gen_vk_shaders.py` (`--write` /
    `--check`, validated with `glslangValidator --target-env vulkan1.0` and
    `spirv-val`).
- **OpenGL & Vulkan parity closures**:
  - Replaced WORR's vendored `stb_image*` dependency with shared
    `src/renderer/image_codec.c` backed by fnTech2's existing `libpng`,
    `libjpeg-turbo`, TGA, and DDS codecs.
  - Added logical `.wal`/`.pcx` dimension recovery (`VK_UI_ReadPalettedDimensions`)
    in `src/rend_vk/vk_ui.c` so high-resolution overrides (such as Q2RE `.png`/
    `.tga`/`.dds` replacements) preserve exact BSP world UV scale and 2D pic
    dimensions matching OpenGL.
  - Added `#if USE_MD3` multi-mesh MD3 loading/GPU-interpolation/shadow support,
    classic planar `gl_shadows` stencil projection (isolated on stencil bit 1 so
    `RF_OUTLINE` stencil bit 0 never collides), `gl_dotshading`, `r_fastsky`,
    and OpenGL-compatible `quakeXXX` auto-incrementing PNG/JPG/TGA screenshots.
  - Wired bidirectional `gl_*`/`vk_*`/`r_*` cvar synchronization
    (`src/renderer/cvar_sync.c`, `R_RegisterSharedCvarSync`) with exact pointer-
    identity connected-component propagation and callback preservation.
  - Fixed two upstream WORR Vulkan defects uncovered by visual verification:
    - Inverted backface culling (`VK_CULL_MODE_BACK_BIT` -> `VK_CULL_MODE_FRONT_BIT`
      with `VK_FRONT_FACE_COUNTER_CLOCKWISE` and negative viewport height) on
      `pipeline_fast_lit_opaque` and `pipeline_fast_lit_no_fog_opaque` in
      `src/rend_vk/vk_world.c`, which culled front-facing world walls in maps
      without dynamic lights (e.g., `q2dm1`).
    - `VK_SelectSceneSamples` in `src/rend_vk/vk_main.c` clamping `r_multisamples 0`
      to `"1"` (producing a bogus warning and `???` in Video Setup).
  - Fixed a Windows `_open` pmode bug in `IMG_OpenExclusive`
    (`src/refresh/images.c`) where `_S_IREAD | _S_IWRITE` was ORed into `oflag`
    instead of passed as the third `pmode` argument, creating read-only
    auto-numbered screenshots on Windows.
  - Decoupled `CL_SetModulateCheatFlags` (`src/client/main.c`) from OpenGL-owned
    global `cvar_t *` pointers so Vulkan does not dereference `NULL` globals on
    level start or shutdown.

## Verification

- **Host environment**: Windows 11, GPU `Intel(R) Iris(R) Xe Graphics`, Vulkan
  SDK `1.4.313.1` (`glslangValidator` + `spirv-val`), both 64-bit
  (`System32\vulkan-1.dll`) and 32-bit (`SysWOW64\vulkan-1.dll`) runtimes.
- **Base commit**: `01faf568be98b01e08e3f0db74cc26495559cefc`.
- **Clean builds & C unit tests**:
  - `meson/build/win64-dev` (x86_64, MSVC `19.50.35724`, `USE_VULKAN=1`):
    `fntech2.exe`, `fntech2.ded.exe`, and 5/5 `meson test` passing
    (`libpng:pngtest`, `aspect_tests`, `game_profile_tests`, `sdl3_tests`,
    `renderer_tests`).
  - `meson/build/win32-dev` (x86, MSVC `19.44.35222`, `-Dwerror=true`,
    `USE_VULKAN=1`): `fntech2.exe`, `fntech2.ded.exe`, and 5/5 `meson test`
    passing (including 32-bit `QVK_Init` / `SysWOW64\vulkan-1.dll` probe in
    `renderer_tests`).
- **Python suite (`python -m pytest`)**: 36/36 passed, including new
  `tests/renderer_source_tests.py` (`gen_vk_shaders.py --check`, no vendored
  `stb`, `VK_NO_PROTOTYPES` loader, video-driver `get_native_window` hooks,
  menu/dispatch contracts) and all existing regression/docs/aspect tests.
- **Windowed runtime visual parity & switching probes (`+set vid_fullscreen 0`,
  `1280x720`, `+set s_enable 0`, isolated `+set homedir .tmp/vk-parity-final/<case>`)**:
  - `q2re` (`base1`, Win64, retail `game_x64.dll`): OpenGL (`win32wgl`),
    Vulkan (`win32wgl`), and Vulkan (`sdl`) all exited `0`, `0` renderer leaks,
    and visually matched across walls, decals, bloom, MD5 weapon, KFont, HUD.
  - `q2re` (`q2dm1`, Win64): OpenGL and Vulkan matched after the fast-lit
    `VK_CULL_MODE_FRONT_BIT` fix (`rc=0`, `0` leaks).
  - `q2re` Video Setup menu (`+pushmenu video`, Win64 Vulkan): cleanly displays
    `renderer: Vulkan` and `anti-aliasing: no` (`rc=0`, `0` leaks).
  - `q2re` live switching (`q2re_live_switch`, Win64): single process ran
    OpenGL (`switch_01_gl.png`) -> live `r_renderer vulkan`
    (`switch_02_vk.png`) -> `gl_celshading 2` sync (`switch_03_vk_cel.png`) ->
    `screenshotjpg` (`switch_04_vk_jpg.jpg`, 274 KB) -> `screenshottga`
    (`switch_05_vk_tga.tga`, 2.76 MB) -> auto-numbered `screenshot`
    (`quake000.png`, 1.34 MB) -> live `r_renderer opengl`
    (`switch_06_gl_back.png`), exiting `0` with `0` `TAG_RENDERER` leaks.
  - Classic `q2` (`base1`, Win32 x86, retail `E:\Games\q2Clean\baseq2\gamex86.dll`):
    OpenGL and 32-bit Vulkan (`SysWOW64\vulkan-1.dll`) both exited `0` with
    `0` leaks and visually matched across `.wal` walls, classic MD2 blaster,
    barrel, blood decal, door glow, and classic HUD.
  - `q2-test` (`E:\Games\Q2TEST`, Win32 x86 Vulkan): initialized Vulkan on
    32-bit x86 and rendered the 1997 `Q2TEST` console background cleanly; map
    loading remains blocked on the unrelated open `q2-test` game-module gate
    (`gamex86.dll` located at root directory rather than `baseq2/`).

## Scope & limits

- Moves the `Rendering` gates for `q2` and `q2re` in
  [`COMPATIBILITY.md`](COMPATIBILITY.md) from `OPEN` to `PARTIAL`. Audio,
  input, full-campaign playthroughs, mission packs, `q2-demo`, `q2-test` module
  ABI, demos, savegames, and peer interoperability remain open.
- Linux Vulkan (`x11`/`wayland`/`sdl`) and macOS MoltenVK paths are source-
  integrated and checked via `tests/renderer_source_tests.py`, but runtime
  execution in this record was verified on Windows x64 and Windows x86 only.
