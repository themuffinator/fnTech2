# 2026-12-15: PLAT-01 & PLAT-02 cross-platform CI, Linux x64/ARM64 qualification, and native POSIX companion game libraries

- **Record ID:** `2026-12-15-plat01-plat02-cross-platform-qualification`
- **Date:** 2026-12-15
- **Roadmap tasks advanced:** `PLAT-01` (`Partial`, ~90%), `PLAT-02` (`Partial`, ~85%)
- **Base commit:** `7f722ef8` (`feat/plat-qualification` branch)
- **Host environment:** Windows 11 x64 (`MSVC 19.44.35222`, x64 + x86) & WSL2 Ubuntu 24.04 (`GCC 13.3.0`, `Clang 18.1.3`, `aarch64-linux-gnu-gcc 13.3.0`, `qemu-aarch64`, WSLg X11/Wayland, Mesa 25.2.8 `llvmpipe`/`lavapipe`, `/usr/bin/spirv-val`)

## Summary

This pass brings fnTech2's cross-platform build, test, runtime, and native POSIX companion-module stack to clean `-Dwerror=true` health across **five verified build configurations** (Windows x64 MSVC, Windows x86 MSVC, Linux x64 GCC 13, Linux x64 Clang 18, and Linux ARM64 `aarch64-linux-gnu-gcc 13` + `qemu-aarch64`), resolves **four real Linux/cross-platform defects** uncovered during live graphical and `MALLOC_PERTURB_` runs, ships the opt-in POSIX companion game-library workflow (`scripts/build_companion_games.py`) with aligned engine+launcher discovery and automatic 1-click `x64 GPL` Play readiness, captures live Linux x64 OpenGL and Vulkan screenshots across all three window backends (`x11`, `wayland`, `sdl`) for both classic `q2` (`gamex86_64.so`) and `q2re` (`game_x86_64.so`) without Windows DLLs, and publishes the authoritative Platform Support Tiers matrix ([`docs/PLATFORMS.md`](../PLATFORMS.md)).

Per [`AGENTS.md`](../../AGENTS.md), both `PLAT-01` and `PLAT-02` remain **honestly `Partial`** because hosted GitHub Actions CI runs on a pushed commit and physical bare-metal Linux GPU, physical Steam Deck (RADV/Gamescope/gamepad), physical macOS Apple Silicon (MoltenVK/Cocoa), and physical Linux ARM64 hardware executions cannot be completed from a single Windows + WSL2 host.

## Key implementation changes

1. **Linux GCC 13 & Clang 18 `-Dwerror=true` clean build parity:**
   - Fixed all 47 Linux GCC 13 `-Dwerror=true` errors and all 5 Clang 18 `-Dwerror=true` errors across core, client, server proxies, Quake 1 / HexenWorld, Daikatana, Anachronox, SoF, UFO:AI, and tests (block-comment nesting, real UB `-Werror=sequence-point` in `src/q1/q1_bsp.c`, missing prototypes in `inc/client/client.h` / `inc/shared/kingpin_game.h` / `src/common/mdx.c`, callback pointer constness in `kingpin_client.c`, tautological range comparisons in `parse.c`/`map_lights.c`/`kingpin_client.c`, Clang `-Wstring-plus-int` in `tests/q1_compat_tests.c`, temporary address in `tests/ufoai_compat_tests.cpp`, `-Wignored-reference-qualifiers` in `src/ufoai/shared/sharedptr.h`, and upstream warning scoping in `src/ufoai/meson.build`).
   - Fixed Linux `zlib 1.3` vs Windows `zlib-ng` compressed-length padding mismatch in `tests/relight_tests.c` (corrupting the midpoint of stored metadata payload instead of hardcoded `bad.len - 17`).
   - Fixed POSIX/WSL2 SPIR-V validator selection in `scripts/gen_vk_shaders.py` (`locate_sdk_tool()` only probes `.exe` on `os.name == "nt"`), validating all **99 embedded SPIR-V modules across 10 headers** with Linux `/usr/bin/spirv-val`.
2. **Real cross-platform runtime defects uncovered and fixed during live Linux qualification:**
   - **Native X11 & Wayland infinite recursion deadlock (`src/unix/video/x11.c`, `src/unix/video/wayland.c`, `src/common/common.c`):** Both `x11.c::is_headless()` and `wayland.c::is_headless()` called `Com_IsWindowless()` → `Com_HeadlessMode()` → `vid->is_headless()`, causing an infinite tail-call loop at 100% CPU on every normal (`com_headless 0`) native X11 and native Wayland client launch. Fixed both drivers to return `false`, added a re-entrancy guard in `Com_HeadlessMode()`, and added a source regression test in `tests/platform_support_tests.py`.
   - **Mesa software/virtual OpenGL & CPU Vulkan (`lavapipe`) startup stalls and memory blowup (`src/refresh/shader.c`, `src/rend_vk/vk_main.c`, `src/rend_vk/vk_world.c`, `src/rend_vk/vk_entity.c`):**
     - Skipped eager 11-uber-shader synchronous prewarm in `shader_init()` on software/virtual/`D3D12` Mesa OpenGL drivers (shaders still compile lazily on first use).
     - Disabled multi-threaded Vulkan pipeline compilation on `VK_PHYSICAL_DEVICE_TYPE_CPU` unless explicitly forced (`vk_r_parallel_pipelines >= 2`), preventing `lavapipe` from spawning 16 concurrent LLVM JIT instances (>11.4 GB RSS).
     - Skipped ~70 optional optimization/FX Vulkan swapchain pipelines on `VK_PHYSICAL_DEVICE_TYPE_CPU` (retaining full CPU/general fallbacks), routed zero-color-write `VK_ENTITY_BLEND_OCCLUSION` to the lightweight unlit fragment shader on all GPUs, and specialized base pipelines to `SHADOW_FILTER_SPEC = 0` on `VK_PHYSICAL_DEVICE_TYPE_CPU` so NIR/LLVM dead-code-eliminates the unrolled multi-pool 12/16-tap PCF/PCSS/EVSM switch blocks. Result: `lavapipe` peak RSS dropped from >11.4 GB (timeout) to **1.26 GB** and completed full 1280×720 3D captures cleanly (`rc=0`).
   - **Linux `fntech2-launcher` per-frame disk scan stutter & automatic POSIX Companion GPL readiness (`src/launcher/launcher_app.hpp`, `src/launcher/launcher_app.cpp`):** Cached per-install engine resolution (`resolveCache_`) and companion discovery (`companionModulesCache_`) instead of repeating `fs::FindChild` directory walks every frame, and automatically fell back to discovered native POSIX companion GPL modules (`x64 GPL`) so Linux/Steam Deck/macOS players immediately get 1-click Play for `q2` and `q2re` without manual per-install edits.
   - **HexenWorld player physics macro side-effect bug (`src/q1/hw_pmove.c:351`):** `MALLOC_PERTURB_=94` during Linux `meson test` exposed `VectorCopy(trace.plane.normal, planes[numplanes++])` triple-evaluating `numplanes++`, corrupting `planes[0][1..2]` with uninitialized stack bytes (`NaN` origins). Fixed to copy then increment; verified `0 / 127` failures across `MALLOC_PERTURB_ = 1..127`.
3. **Native POSIX companion libraries, Steam Deck, ARM64 cross-compile, CI & docs (`PLAT-02`):**
   - Added [`scripts/build_companion_games.py`](../../scripts/build_companion_games.py) to build opt-in native 64-bit GPL classic `q2` (`gamex86_64.so` / `gameaarch64.so`) and `q2re` (`game_x86_64.so` / `game_arm64.so`) modules and stage them (`0644`) into OS-standard `fntech2/modules/baseq2/` directories without altering engine-only release packages.
   - Aligned `src/common/gamedll.c` and `src/launcher/launcher_catalog.cpp` search roots (`<exe_dir>/modules`, `$XDG_DATA_HOME/fntech2/modules`, `~/.local/share/fntech2/modules`, macOS `Application Support` & `.app` bundle, Flatpak `/app/lib/fntech2`, multiarch, multi-entry `FNTECH2_GAMELIB_DIR` splitting, and strict classic-only `yamagi-quake2` ABI isolation tested in `tests/launcher_core_tests.cpp`).
   - Added Steam Deck microSD library discovery (`/run/media/mmcblk0p1`, `/run/media/deck/*`, `/run/media/$USER/*`) in `src/launcher/launcher_discovery.cpp` and DMI `board_name`/`product_name` detection (`Jupiter`/`Galileo`/`Steam Deck`) plus `/app/share/fntech2` in `src/unix/system.c`.
   - Hardened [`.github/workflows/build.yml`](../../.github/workflows/build.yml) (`rmlui,freetype2` wrap fallbacks, `-Drmlui=enabled -Dvulkan=enabled`, ALSA/PulseAudio dev packages, subproject `werror=false`), added [`.ci/aarch64-linux-gnu.txt`](../../.ci/aarch64-linux-gnu.txt), authored [`docs/PLATFORMS.md`](../PLATFORMS.md), updated [`BUILD.md`](../../BUILD.md) and [`docs/README.md`](../README.md), and added [`tests/platform_support_tests.py`](../../tests/platform_support_tests.py).

## Verified build & test matrix

| Configuration | Compiler / Flags | Targets Built | Automated Suite | Result |
| --- | --- | --- | --- | --- |
| Windows x64 | MSVC `19.44.35222` (`-Dwerror=true`) | `2,137 / 2,137` | `40 / 40` (`39` fnTech2 + `libpng:pngtest`) | **PASS** |
| Windows x86 | MSVC `19.44.35222` (`-Dwerror=true`) | `2,158 / 2,158` | `40 / 40` (`39` fnTech2 + `libpng:pngtest`) | **PASS** |
| Linux x64 (GCC) | GCC `13.3.0` (`-Dwerror=true`, all features incl. `avcodec`, `launcher`, `rmlui`, `sdl3`, `vulkan`, `wayland`, `x11`) | Full client + ded + launcher + tests | `39 / 39` (`meson test`) + `127/127` `MALLOC_PERTURB_` `hw_compat_tests` | **PASS** |
| Linux x64 (Clang) | Clang `18.1.3` (`-Dwerror=true`, GL + VK + X11 + Wayland + OpenAL + libcurl) | Full client + ded + tests | `36 / 36` (`meson test`) | **PASS** |
| Linux ARM64 (cross) | `aarch64-linux-gnu-gcc 13.3.0` (`-Dwerror=true`, `.ci/aarch64-linux-gnu.txt`) | `285 / 285` (`fntech2.ded` + all tests) | `35 / 35` under `qemu-aarch64` | **PASS** |
| Python & SPIR-V | Python 3.11 + Linux `/usr/bin/spirv-val` | `99` SPIR-V modules (`10` headers) | `163 / 163` `pytest` (`platform_support_tests.py` `5/5`) | **PASS** |

## Live runtime probes

1. **Windows x64 (`win64-plat` `fntech2.ded.exe`):** Booted `q2re` against Steam `Quake 2\rerelease` (`game_x64.dll`), spawned `base1`, ran `status`, clean shutdown (`rc=0`).
2. **Windows x86 (`win32-plat` `fntech2.ded.exe`):** Booted `q2` against `E:\Games\q2Clean` (`gamex86.dll`), spawned `base1`, ran `status`, clean shutdown (`rc=0`).
3. **Linux x64 native POSIX companion libraries (`scripts/build_companion_games.py --all`):**
   - Built `gamex86_64.so` (`1.9 MB`, `0644`, classic `q2`) and `game_x86_64.so` (`28.2 MB`, `0644`, `q2re`).
   - Dedicated `q2re` probe via `FNTECH2_GAMELIB_DIR` against Steam `Quake 2/rerelease`: loaded `game_x86_64.so`, spawned `base1`, ran `status`, clean exit (`rc=0`).
   - Dedicated `q2` probe via automatic `$XDG_DATA_HOME/fntech2/modules/baseq2/` discovery (no explicit `sys_gamelibpath`): loaded `gamex86_64.so`, spawned `base1`, ran `status`, clean exit (`rc=0`).
4. **Linux x64 graphical OpenGL & Vulkan client probes (WSLg, windowed `1280×720`, isolated `homedir`, engine `screenshotpng`):**
   - `q2` + `vid_driver x11` + `opengl` (`llvmpipe`, `gamex86_64.so`): `rc=0`, 9s, 854 KB PNG visually verified.
   - `q2` + `vid_driver x11` + `vulkan` (`lavapipe`, `gamex86_64.so`): `rc=0`, 91s, 826 KB PNG visually verified.
   - `q2` + `vid_driver wayland` + `opengl` (`llvmpipe`, `gamex86_64.so`): `rc=0`, 4s, 854 KB PNG visually verified.
   - `q2` + `vid_driver wayland` + `vulkan` (`lavapipe`, `gamex86_64.so`): `rc=0`, 161s, 845 KB PNG visually verified.
   - `q2re` + `vid_driver sdl` + `opengl` (`llvmpipe`, native `game_x86_64.so`): `rc=0`, 27s, 1.2 MB PNG visually verified (full Q2RE HD world, MD5 blaster, objectives HUD, KFont — zero Windows DLLs).
   - `q2re` + `vid_driver sdl` + `vulkan` (`lavapipe`, native `game_x86_64.so`): `rc=0`, 140s, 1.2 MB PNG visually verified (full Q2RE parity on native Vulkan — zero Windows DLLs).
5. **Linux x64 `fntech2-launcher`:** Discovered retail `Quake II` and `Quake II Rerelease`, automatically resolved both as playable `x64 GPL` via `FNTECH2_GAMELIB_DIR` with orange Play buttons, and captured `1280×800` PNG (`72 KB`, `rc=0`, 3.2 s scan).
6. **Steam Deck / SteamOS Gaming Mode probe (`SteamDeck=1 STEAM_GAMEPADUI=1 GAMESCOPE_WAYLAND_DISPLAY=gamescope-0`):** Live Linux `fntech2` client confirmed both `+openSaveFolder` (`File manager commands are disabled in SteamOS Gaming Mode.`) and `+pickScreenshotsFolder` (`Folder picker is disabled in SteamOS Gaming Mode.`) fail closed cleanly (`rc=0`).
7. **Linux ARM64 (`qemu-aarch64`):** Live `qemu-aarch64 /var/tmp/fntech2-plat-arm64/fntech2.ded` booted `q2re` against Steam `Quake 2/rerelease` (`14,663` PAK + `534` PKZ + `2,308` localization strings + `paths` verified).

## Honest remaining gaps

- **`PLAT-01` (`Partial`, ~90%):** Observe `.github/workflows/build.yml` green on hosted GitHub Actions runners after push/PR, and execute bare-metal Linux hardware GPU (Mesa RADV/ANV/NVIDIA, non-WSLg) OpenGL & Vulkan runtime sign-off.
- **`PLAT-02` (`Partial`, ~85%):** Execute physical Steam Deck (Wayland/Gamescope, Mesa RADV Vulkan, physical SDL3 gamepad/weapon wheel/gyro), physical macOS Apple Silicon (MoltenVK Vulkan + OpenGL + `.app` bundle + native `arm64` `.dylib`), and physical Linux ARM64 hardware runtime probes.
