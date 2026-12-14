# PERF-13: Progressive Texture Mip Streaming, Unified Asset Residency, and Adaptive / Per-Face / Copy-Free Dual-Cube Point Shadows

- **Date:** 14 December 2026
- **Gate:** `PERF-13` (closed)
- **Branch / Commit:** `feat/rend-perf-gates` (`20d3b4c1`)
- **Host / Hardware:** Windows 11, NVIDIA GeForce RTX 4060 Laptop GPU (`8 GiB` VRAM, discrete) + Intel(R) Iris(R) Xe Graphics (`vendor=0x8086`, Vulkan `1.3.284`), Vulkan SDK `1.4.313.1`, MSVC 19.44 (`RelWithDebInfo`, `-Dwerror=true`), plus WSL2 Ubuntu Linux GCC 13.3.0 (`-Wall -Werror`)
- **Architectures verified:** Windows x64 (`win64-dev`), Windows x86 (`win32-dev`), and Linux x64 (`linux64-dev` GCC compile & unit tests)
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
- **Tight-budget mip-streaming upgrade/demote thrash & main-thread decode stalls (`inc/renderer/asset_residency.h`, `src/renderer/asset_residency.c`, `src/refresh/texture.c`, `src/rend_vk/vk_ui.c`)**: `R_MipStream_PopNextUpgrade` previously popped upgrades without checking remaining budget headroom or recent demotions, causing `51–191` cyclic evictions under tight budgets, and decoded upgrade files synchronously on the render thread. Replaced with `R_MipStream_PopNextUpgradeBudgeted` (92% headroom ceiling + 120-frame demotion cooldown + accounting for in-flight `STREAMING` entries), added bounded 2-slot async `PERF-12` worker decode (`Jobs_SubmitList` / `JOB_PRIORITY_LOW` with clean drain on unload/shutdown), wired visibility `Touch` calls on world faces and entity skins in both GL and VK, and bumped demotion caps to 8/frame. Live `128 -> 64 MiB` runtime budget probes confirmed `demotions=3` (GL, steady across 37,712 frames) and `demotions=2` (VK, steady with `0` VUIDs).
- **OpenGL `models` VRAM under-reporting under `use_gpu_lerp` (`src/refresh/models.c`)**: `MOD_UpdateAssetResidency` previously read `model->hunk.cursize` (which is `0` once GPU buffers are uploaded via `use_gpu_lerp`), reporting `0.00 MB` model VRAM. Fixed to account `model->hunk.mapped` and skeletal RAM (`11.93 MB` standard / `38.61 MB` at `r_model_subdivision 2` on `base1`).
- **Vulkan `dual_cube` dynamic layer hard-edge mismatch (`src/rend_vk/shaders/vk_world_shadow.frag`, `vk_entity.frag`)**: Upgraded the Vulkan dynamic cube layer (`dyn_layer >= 0`) from 1-tap hard shadow lookup to a compact 4-tap `2×2` PCF when `SHADOW_FILTER_SPEC != 0`, matching OpenGL's soft dynamic shadows.

## 3. Automated & Live Verification Evidence

### Build & Automated Tests
- **SPIR-V shaders:** `python scripts/gen_vk_shaders.py --check` — `93/93` modules validated across `10` headers.
- **Win64 x64 (`meson/build/win64-dev`, `-Dwerror=true`):** `33/33` Meson tests passed (including `renderer_tests` covering 120-frame zero-thrash tight-budget mip streaming, `CancelUpgrade`, dual-watermark tier hysteresis, and per-face hash invalidation, plus `presets_tests`).
- **Win32 x86 (`meson/build/win32-dev`, `-Dwerror=true`):** `33/33` Meson tests passed.
- **WSL2 Linux x64 (`meson/build/linux64-dev`, GCC 13.3.0, `-Wall -Werror`):** All modified `src/renderer/*`, `src/refresh/*`, and `src/rend_vk/*` translation units compiled with `0` warnings/errors; `renderer_tests` and `presets_tests` passed.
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
| `adv_perf13_mip_budget_opengl` | win64 `q2re` | OpenGL | `base1` (`128->64 MB`) | `gl_showerrors 2` | 4.590 | 1.226 | 140+ | on (`258 / 92 / 3`, zero thrash) | 97.35 (`models=11.93`) | `0` / — |
| `adv_perf13_mip_budget_vulkan` | win64 `q2re` | Vulkan | `base1` (`128->64 MB`) | `vk_validation 1` | 1.374 | 1.044 | 140+ | on (`370 / 141 / 2`, zero thrash) | 136.96 (`models=30.19`) | — / `0` |
| `adv_q1_point_shadows_opengl` | win64 `q1` | OpenGL | `e1m1` (`realtime` point cubes) | `gl_showerrors 2` | 0.798 | 1.946 | 192 | `perface reused=27 dirty=2`, `dual_cube copyfree=2` | — | `0` / — |
| `adv_q1_point_shadows_vulkan` | win64 `q1` | Vulkan | `e1m1` (`realtime` point cubes) | `vk_validation 1` | 0.837 | 1.507 | 328 | `perface reused=27 dirty=2`, `dual_cube copyfree=2` | — | — / `0` |
| `adv_intel_iris_xe_vk_q1` | win64 `q1` | Vulkan (Intel Iris Xe) | `e1m1` (`realtime` point cubes) | `vk_validation 1` | — | — | 30+ | `perface reused=27 dirty=2`, `dual_cube copyfree=2`, `mipStream=1` | 205.20 | — / `0` |

Observed highlights:
- `r_shadow_report` confirmed `0` auto-budget cache-thrash transitions (`trans=0`) across all OpenGL and Vulkan runs, AND live nonzero point-cube invalidation/reuse counters (`perface=1(reused=27 dirty=2) dual_cube=1(copyfree=2)`) identically across NVIDIA OpenGL, NVIDIA Vulkan, and Intel(R) Iris(R) Xe Vulkan (`vendor=0x8086`, `api=1.3.284`) with `0` GL errors and `0` Vulkan validation VUIDs.
- Under runtime budget tightening (`r_textureMemoryLimit 128 -> 64`), progressive async mip streaming executed bounded one-shot demotions (`demotions=3` on OpenGL, remaining constant across 37,712 frames; `demotions=2` on Vulkan with `0` VUIDs) with zero cyclic thrashing.
- OpenGL ES 3.2 (`gl_profile es3.0`) ran cleanly with `0` GL errors, reporting `models VRAM=38.61 MB` at `r_model_subdivision 2` and `filter=cas` in `gfxinfo`.
- On Win32 x86 classic Quake II (`gamex86.dll`, `base1`), full `PERF-13` + `REND-14..18` ran cleanly on both OpenGL (`0` errors) and Vulkan (`0` VUIDs).
- Paused rollback (`0 -> enabled -> 0`) verified `0.000000` (`max = 0`) static-scene diff (`99.68%` whole-frame exact match) and `0 B` transient VRAM on both OpenGL and Vulkan.

## 4. Residual Limits

- Multi-vendor AMD GPU and native Linux X11/Wayland hardware verification remains tracked under `REND-05` / `PLAT-01` (this host has NVIDIA RTX 4060 Laptop GPU + Intel Iris Xe on Windows 11).
