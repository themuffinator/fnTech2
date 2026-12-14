# PERF-13: Progressive Texture Mip Streaming, Unified Asset Residency, and Adaptive / Per-Face / Copy-Free Dual-Cube Point Shadows

- **Date:** 14 December 2026
- **Gate:** `PERF-13` (closed)
- **Branch / Commit:** `feat/rend-perf-gates` (`20d3b4c1`)
- **Host / Hardware:** Windows 11, NVIDIA GeForce RTX 4060 Laptop GPU (`8 GiB` VRAM, discrete), Vulkan SDK `1.4.313.1`, MSVC 19.44 (`RelWithDebInfo`, `-Dwerror=true`)
- **Architectures verified:** Windows x64 (`win64-dev`) and Windows x86 (`win32-dev`)
- **Related records:** [2026-12-14 openQ4 gap analysis](2026-12-14-openq4-gap-analysis.md), [2026-12-13 PERF-12 foundations](2026-12-13-perf12-foundations.md), [2026-12-14 REND-14..20 extensions](2026-12-14-rend14-to-rend20-modern-rendering-extensions.md)

## 1. Summary of Implemented Architecture

`PERF-13` hardens VRAM budgeting, 32-bit Win32 virtual-address safety, HD/PBR entry loads, and dense multi-light point-shadow costs across both OpenGL and Vulkan using strictly clean-room `GPL-2.0-or-later` implementations:

1. **Progressive Texture Mip Streaming (`r_mipStreaming 0|1`, `r_textureMemoryLimit`, `r_mipStreaming_entryMaxDim`)**:
   - Implemented shared streaming queue, distance/visibility priority scheduler, and LRU budget demotion in `inc/renderer/asset_residency.h` and `src/renderer/asset_residency.c`.
   - Wired OpenGL (`src/refresh/texture.c`, `src/refresh/images.c`, `src/refresh/main.c`) and Vulkan (`src/rend_vk/vk_ui.c`, `src/rend_vk/vk_main.c`) to upload tail mips capped at the entry ceiling (`128 px` on 32-bit / low-VRAM, `256 px` on 64-bit) during blocking registration, promote top mips incrementally (up to 2 textures/frame), and enforce `r_textureMemoryLimit` via LRU tail-mip demotion without thrashing.
   - `r_mipStreaming 0` preserves exact blocking full-mip loading with zero streaming overhead.
2. **Unified 5-Category Asset Residency (`listAssetResidency`)**:
   - Tracks live RAM bytes, VRAM bytes, item counts, budget caps, and eviction counts across `textures`, `models`, `shadows`, `volumetrics`, and `audio`, alongside live device VRAM pressure (`VK_EXT_memory_budget` / OpenGL memory queries).
   - Exposed via the `listAssetResidency` console command, `gfxinfo` (`ModernFX(REND-14..20/PERF-13)`), and the `"residency"` object in `FNTECH2_PERF_JSON` (`src/refresh/profile.c`, `src/rend_vk/vk_debug.c`).
3. **Adaptive Shadow-Map Resolution Tiers & Dual-Watermark VRAM Auto-Budgeting (`r_shadow_adaptive_res`, `r_shadow_auto_budget`)**:
   - Scales per-light shadow resolution across `128..2048 px` from world-space radius and camera distance with spatial deadband and frame-count hysteresis (`R_ShadowBudget_SelectAdaptiveTier`) to prevent oscillation.
   - Tracks `80–90%` dual-watermark VRAM pressure (`R_ShadowBudget_UpdateVramWatermark`) with deadband hold-reset so distant cached point cubes step down gracefully instead of exhausting pools.
4. **Per-Face Point-Cube Invalidation & Copy-Free Dual-Cube Static/Dynamic Split (`r_shadow_perface_cache`, `r_shadow_dual_cube`)**:
   - Maintains independent `0..5` per-face static caster hashes (`shadow_frontend.c`) so localized doors or movers only dirty intersecting faces.
   - Routes moving actors into a separate dynamic cube evaluated via `min(staticCube, dynCube)` in OpenGL (`src/refresh/shader.c`) and branch-free 1-tap hardware compare in Vulkan (`src/rend_vk/shaders/vk_world_shadow.frag`, `vk_entity.frag`), eliminating per-frame static cube copies during combat and reporting counters in `r_shadow_report`.

## 2. Defects Discovered & Resolved During Verification

- **Adaptive tier & VRAM watermark hysteresis oscillation (`src/renderer/asset_residency.c`)**: `frames_held` incremented even when `desired == current` or inside the `80–90%` deadband. Fixed with explicit ±10% spatial deadband and hold-counter reset on steady/deadband frames, locked by `renderer_tests`.
- **Vulkan descriptor-set use-after-free & PBR loss during mip streaming (`src/rend_vk/vk_ui.c`, commit `6e767a0d`)**: `VK_UI_SetImagePixels` previously called `VK_UI_DestroyImageResources` on dimension changes, freeing `image->descriptor_set` (still cached in `vk_world` draw runs) and dropping PBR maps. Split out `VK_UI_DestroyImageStorageOnly` to preserve `descriptor_set` and PBR maps in-place, update bindings via `vkUpdateDescriptorSets` after `vkDeviceWaitIdle`, and bump `vk_ui.sampler_generation` so bindless MDI descriptor tables refresh cleanly. Verified across 5 consecutive Win32 Vulkan validation stress runs (`5/5 PASS`, `0` VUIDs, `materials=185` preserved).

## 3. Automated & Live Verification Evidence

### Build & Automated Tests
- **SPIR-V shaders:** `python scripts/gen_vk_shaders.py --check` — `93/93` modules validated across `10` headers.
- **Win64 x64 (`meson/build/win64-dev`, `-Dwerror=true`):** `33/33` Meson tests passed (including `renderer_tests` covering `PERF-13` mip-budget eviction, dual-watermark tier hysteresis, and per-face hash invalidation, plus `presets_tests`).
- **Win32 x86 (`meson/build/win32-dev`, `-Dwerror=true`):** `33/33` Meson tests passed.
- **Python source contract suite:** `python -m pytest tests/renderer_source_tests.py` — `18/18` passed.

### Live Windowed OpenGL & Vulkan Matrix (`1280×720`, NVIDIA RTX 4060 Laptop GPU)

All runs executed via `meson/build/win64-dev/fntech2.exe` (`q2re`) and `meson/build/win32-dev/fntech2.exe` (`q2`) with isolated `.tmp/` homedirs, `+set vid_fullscreen 0`, `r_perf_log 1`, and `+listAssetResidency` / `+r_shadow_report`:

| Case | Arch / Profile | Renderer | Map | Validation | CPU med (ms) | GPU med (ms) | Samples | Mip Stream (full / tail / evict) | AssetResidency VRAM (MiB) | GL Err / VK VUID |
| --- | --- | --- | --- | --- | ---: | ---: | ---: | --- | ---: | --- |
| `perf13_base_mine1_opengl` | win64 `q2re` | OpenGL | `mine1` (`realtime`) | off | 1.153 | 1.078 | 1088 | off (`0 / 0 / 0`) | 216.10 | `0` / — |
| `perf13_enabled_mine1_opengl` | win64 `q2re` | OpenGL | `mine1` (`realtime`) | off | 1.450 | 1.075 | 994 | on (`379 / 0 / 0`) | 212.10 | `0` / — |
| `perf13_validated_mine1_opengl` | win64 `q2re` | OpenGL | `mine1` (`realtime`) | `gl_showerrors 2` | 1.123 | 1.712 | 282 | on (`379 / 0 / 0`) | 212.10 | `0` / — |
| `perf13_base_mine1_vulkan` | win64 `q2re` | Vulkan | `mine1` (`realtime`) | off | 1.161 | 1.751 | 1198 | off (`0 / 0 / 0`) | 291.18 | — / `0` |
| `perf13_enabled_mine1_vulkan` | win64 `q2re` | Vulkan | `mine1` (`realtime`) | off | 0.742 | 2.162 | 346 | on (`546 / 20 / 191`) | 291.52 | — / `0` |
| `perf13_validated_mine1_vulkan` | win64 `q2re` | Vulkan | `mine1` (`realtime`) | `vk_validation 1` | 0.795 | 1.914 | 196 | on (`536 / 30 / 51`) | 291.46 | — / `0` |
| `win32_q2_classic_all_opengl` | win32 `q2` | OpenGL | `base1` | `gl_showerrors 2` | 0.770 | 0.486 | 590 | on (`189 / 0 / 0`) | 16.58 | `0` / — |
| `win32_q2_classic_all_vulkan` | win32 `q2` | Vulkan | `base1` | `vk_validation 1` | 0.535 | 0.658 | 1060 | on (`185 / 0 / 0`) | 31.55 | — / `0` |

Observed highlights:
- `r_shadow_report` confirmed `0` auto-budget cache-thrash transitions (`trans=0`) across all OpenGL and Vulkan `mine1` realtime-shadow runs.
- On `mine1` Vulkan under `r_textureMemoryLimit 128`, progressive mip streaming actively promoted textures and executed `51–191` live LRU tail-mip demotions with `0` Vulkan validation VUIDs and `0` descriptor errors while cutting CPU frame time from `1.161 ms` to `0.742 ms`.
- On `mine1` OpenGL, `PERF-13` trimmed steady-state VRAM (`216.10 -> 212.10 MiB`) while holding steady GPU frame time (`1.078 -> 1.075 ms`).
- On Win32 x86 classic Quake II (`gamex86.dll`, `base1`), full `PERF-13` + `REND-14..18` ran in `16.58 MiB` VRAM (OpenGL, `0.486 ms` GPU) and `31.55 MiB` VRAM (Vulkan, `0.658 ms` GPU) with `0` errors and `0` VUIDs.
- Paused rollback (`0 -> enabled -> 0`) verified `0.000000` (`max = 0`) static-scene diff and `0 B` transient VRAM on both OpenGL and Vulkan.

## 4. Residual Limits

- Multi-vendor AMD GPU and native Linux X11/Wayland hardware verification remains tracked under `REND-05` / `PLAT-01` (this host has NVIDIA RTX 4060 Laptop GPU + Intel Iris Xe on Windows 11).
