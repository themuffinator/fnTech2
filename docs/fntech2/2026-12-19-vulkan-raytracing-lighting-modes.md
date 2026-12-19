# Vulkan Hybrid & Full Raytracing Lighting Modes (`rt_hybrid` / `rt_full`)

> **Date:** 2026-12-19
> **Scope:** Unified Vulkan raytracing lighting modes (`r_lighting_mode rt_hybrid` and `r_lighting_mode rt_full`) implemented cleanly inside `src/rend_vk/` with dual hardware (`VK_KHR_acceleration_structure` + `VK_KHR_ray_query`) and compute-shader binned-SAH BVH backends (`r_rt_backend 0|1|2`), SVGF temporal + edge-stopping À-Trous denoising, progressive still-camera accumulation, raytraced optical liquids, zero-VRAM inactive rollback, and clean OpenGL fallback to `realtime`.
> **Roadmap reference:** [`OPT-01`](roadmap/deferred-decisions.md#opt-decision-checkpoints), [`REND-11`](roadmap/rendering.md#rend-completion-checkpoints).

## Architecture Summary

1. **Lighting Mode Extension (`inc/renderer/map_lights.h`, `src/renderer/map_lights.c`, `src/refresh/main.c`)**:
   - Extended `r_lighting_mode_t` with `R_LIGHTING_RT_HYBRID = 3` (`rt_hybrid`, `hybrid_rt`, `rthybrid`, `3`) and `R_LIGHTING_RT_FULL = 4` (`rt_full`, `full_rt`, `rt`, `raytraced`, `pathtraced`, `4`), plus `R_LightingMode_IsRaytraced()`.
   - Kept `classic`, `hybrid`, and `realtime` completely unchanged with zero GPU memory allocation (`0.00 MiB` RT VRAM) and zero per-frame RT overhead when inactive.
   - OpenGL (`src/refresh/main.c`) detects raytraced lighting modes, emits a single warning (`OpenGL: r_lighting_mode '<mode>' requires the Vulkan renderer (r_renderer vulkan); falling back to realtime lighting.`), and falls back cleanly to `realtime`.
   - Exposed `Hybrid RT (Vulkan)` and `Full Raytraced (Vulkan)` in both Classic (`src/client/ui/q2pro.menu`) and Modern RmlUi (`src/client/ui_rmlui/rml_settings_catalog.cpp`) settings menus.

2. **Vulkan 1.2 Instance & Dual Tracing Backends (`src/rend_vk/vk_local.h`, `src/rend_vk/vk_main.c`, `src/rend_vk/vk_rt_bvh.{h,c}`, `src/rend_vk/vk_rt.{h,c}`)**:
   - Upgraded Vulkan instance API discovery (`vkEnumerateInstanceVersion`) up to Vulkan 1.2 when supported, while maintaining clean fallback on older 1.0/1.1 loaders.
   - Probes optional hardware raytracing extensions (`VK_KHR_acceleration_structure`, `VK_KHR_ray_query`, `VK_KHR_deferred_host_operations`, `VK_KHR_buffer_device_address`, `VK_KHR_spirv_1_4`, `VK_KHR_shader_float_controls`) and `VK_EXT_descriptor_indexing` (`UPDATE_AFTER_BIND_POOL` + `PARTIALLY_BOUND` for cross-vendor 2048-texture bindless limits including Intel Iris Xe).
   - **Hardware backend (`r_rt_backend 1` / auto on HW-RT x64 GPUs)**: static world BLAS built once per map, per-frame dynamic entity BLAS + 2-instance TLAS (`0` static world, `1` dynamic entities) built in-command-buffer, traversed via inline `rayQueryEXT` compute shaders.
   - **Compute SAH BVH fallback (`r_rt_backend 2` / auto on non-HW-RT GPUs and Win32 x86)**: clean-room pure-C 12-bin Surface Area Heuristic binary BVH (`vk_rt_bvh.c`, stack depth bounded `<= 44`) built once for the static BSP world and rebuilt per frame for dynamic entities, traversed in Vulkan compute shaders (`vk_rt_trace.glsl`) with identical material/lighting/denoising shaders.
   - Full live mode/backend switching and exact zero-VRAM teardown (`vk_rt_destroy_all_gpu`) upon returning to `classic`/`hybrid`/`realtime` or menu-only frames.

3. **Shaders & Pipelines (`src/rend_vk/shaders/vk_rt_*.{glsl,comp}`, `scripts/gen_vk_shaders.py`, `src/rend_vk/vk_rt_spv.h`)**:
   - **Hybrid RT (`vk_rt_hybrid.comp`)**: Raster primary visibility + depth unprojection -> exact RT material/normal/PBR/emissive lookup -> raytraced soft sun shadows + full-coverage stratified RIS (`M = 16`) soft local/emissive/dynamic light shadows -> 1-bounce colored diffuse GI + RTAO + calibrated hybrid baked lightmap anchor -> 1-bounce GGX VNDF off-screen glossy reflections.
   - **Full Path Tracing (`vk_rt_pathtrace.comp`)**: Primary camera rays + alpha-tested cutouts + raytraced optical liquids (`r_rt_liquids 1`: Fresnel reflection + Snell's-law refraction + Beer-Lambert depth absorption + incandescent lava) + NEE/RIS direct lighting + multi-bounce (`r_rt_bounces 0..4`) unbiased diffuse & specular GI with zero lightmaps, while compositing crisp depth-hack first-person viewmodels (`raw_d <= 0.305`) and raster transparent overlays/explosions/particles/HUD in a continuation pass.
   - **SVGF Denoiser & Composite (`vk_rt_denoise_temporal.comp`, `vk_rt_denoise_atrous.comp`, `vk_rt_composite.comp`)**: Depth/normal-aware 2×2 temporal reprojection + virtual specular reprojection + progressive unbiased still-camera Monte Carlo accumulation (`r_rt_accumulate 1`) + variance-guided edge-stopping À-Trous wavelet passes (`r_rt_denoise_iterations 0..6`) + energy-conserving composite with `GL_EXP2` fog, linear HDR / ACES filmic SDR output, and `r_rt_debug 1..6` diagnostic views.
   - **123 / 123** generated Vulkan SPIR-V modules validated cleanly with `spirv-val` (`python scripts/gen_vk_shaders.py --check`).

4. **Telemetry & Diagnostics (`src/rend_vk/vk_rt.c`, `src/rend_vk/vk_main.c`, `src/rend_vk/vk_debug.c`, `src/rend_vk/vk_postprocess.c`)**:
   - Added `r_rt_report` console command, `gfxinfo` raytracing summary, and `"raytracing"` object in `FNTECH2_PERF_JSON`.
   - Suppresses redundant screen-space SSAO, SSR, and contact shadows when raytracing is active while preserving HDR/bloom/color/DOF/CRT post-processing.

## Verification Evidence

All runtime captures were executed windowed (`+set vid_fullscreen 0`) with isolated `.tmp/vk_rt_verify/` homes, zero writes to retail directories, zero input injection, and engine-internal `screenshotpng` captures only.

### Automated Builds & Tests

| Check | Target / Environment | Result |
| --- | --- | --- |
| `python scripts/gen_vk_shaders.py --check` | 123 Vulkan SPIR-V modules (including 7 RT compute modules) | **PASS** (`123/123` `spirv-val` clean) |
| Win64 MSVC `-Dwerror=true` build | `fntech2`, `renderer_tests`, `presets_tests` (`cl 19.50`, x64) | **PASS** (`0` warnings, `0` errors) |
| Win64 unit tests | `presets_tests`, `renderer_tests` (incl. `test_vk_rt_sah_bvh_build_and_trace`) | **PASS** (`2/2 OK`) |
| Win32 x86 MSVC `-Dwerror=true` build | `fntech2`, `renderer_tests`, `presets_tests` (`cl 19.50`, x86) | **PASS** (`0` warnings, `0` errors) |
| Win32 x86 unit tests | `presets_tests`, `renderer_tests` (incl. SAH BVH exact brute-force parity) | **PASS** (`2/2 OK`) |
| Python contract suites | `renderer_source_tests.py`, `classic_menu_tree_tests.py`, `generate_docs_tests.py`, `roadmap_contract_tests.py`, `docs_links_tests.py` | **PASS** |

### Live Runtime & Validation Matrix

| Case | Arch / GPU | Profile & Map | Resolution | Backend | Validation (`VK_LAYER_KHRONOS_validation`) | Observed Telemetry & Outcome |
| --- | --- | --- | --- | --- | --- | --- |
| `rtx_q2re_base1` | Win64 / NVIDIA RTX 4060 Laptop | `q2re` `base1` | 1280×720 | HW `VK_KHR_ray_query` + forced Compute SAH BVH + rollback | **0 VUIDs / 0 errors** | `classic` `0.76 ms` (`0.00 MiB` RT); `rt_hybrid` HW `5.63 ms` (`149.13 MiB`, `4.57 ms` unvalidated); `rt_full` HW `9.81 ms` (`149.13 MiB`, `36,997` world + `27,310` dyn tris, `54` lights); rollback to `classic` -> `0.00 MiB`, `0` tris/lights; forced Compute SAH BVH (`24,913` world + `17,765` dyn nodes) matched HW visually. |
| `rtx_q1_e1m1` | Win64 / NVIDIA RTX 4060 Laptop | `q1` `e1m1` | 1280×720 | HW `VK_KHR_ray_query` | **0 VUIDs / 0 errors** | `rt_hybrid` `4.55 ms`, `rt_full` `8.22 ms` (`143.65 MiB`, `6,732` world + `1,470` dyn tris, `44` lights); clean soft shadows, bounced GI, and noise-free convergence. |
| `rtx_q1_start` | Win64 / NVIDIA RTX 4060 Laptop | `q1` `start` | 1280×720 | HW `VK_KHR_ray_query` | **0 VUIDs / 0 errors** | `rt_hybrid` `4.46 ms`, `rt_full` `7.66 ms` (`142.87 MiB`, `2,164` world + `3,608` dyn tris, `23` lights); sharp-to-soft diagonal courtyard sun shadow and blazing RGB fullbright torch flames. |
| `intel_q2re_base1` | Win64 / Intel Iris Xe Graphics | `q2re` `base1` | 800×450 | Auto Compute SAH BVH (`hw=no`) | **0 VUIDs / 0 errors** | Automatic non-HW-RT fallback verified (`24,913` world + `17,741` dyn BVH nodes, `bounces=1`, `61.85 MiB` RT VRAM, `26.43 ms` GPU in `rt_full`); caught and resolved `UPDATE_AFTER_BIND_POOL` bindless sampler limit compliance (`VUID-03016/06939/03028/03033/01687`). |
| `win32_q2_base1` | Win32 x86 / NVIDIA RTX 4060 Laptop | `q2` (`gamex86.dll`) `base1` | 1280×720 | Auto Compute SAH BVH (`hw=no`) | x86 validation layer not installed on host (Compute BVH validated 0 VUIDs on Win64) | Automatic x86 Compute SAH BVH verified (`20,253` world + `1,262` dyn tris, `13,029` world + `857` dyn BVH nodes, `90` lights, `145.68 MiB` RT VRAM, `rt_hybrid` `12.46 ms` GPU); raytraced optical water canal, floating pickup shadows, and clean skybox verified visually. |
| `gl_fallback` | Win64 / OpenGL (RTX 4060) | `q2re` `base1` | 1280×720 | OpenGL fallback | N/A | One-time fallback warning logged; renders cleanly in `realtime` mode (`0.00 MiB` RT VRAM). |

## Known Limitations & Follow-Ups

- Physical AMD GPU and native Linux/macOS Vulkan raytracing driver verification remain open alongside general driver breadth in `REND-05`.
- On Win32 x86 hosts, hardware `VK_KHR_ray_query` is intentionally bypassed in favor of the compute-shader SAH BVH fallback (`hw=no, compute=yes`) for broad driver stability and 32-bit VA safety.
- Optional future upgrades (e.g. `VK_KHR_ray_tracing_pipeline` SBT path, ReSTIR DI/GI temporal reservoirs, and adaptive auto-exposure) can layer cleanly onto `src/rend_vk/vk_rt.c` without altering the user-facing `r_lighting_mode` contract.
