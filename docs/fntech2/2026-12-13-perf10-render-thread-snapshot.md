# 2026-12-13 — PERF-10 Render-Thread Decoupling & Double-Buffered Immutable Frame Snapshot

> **Development status:** This record captures measured Windows x64 and x86 verification for `PERF-10` and the final cumulative 12-case `PERF-01` benchmark sweep closing the entire `PERF` track (`PERF-01`–`PERF-12`) against the `0.1.0` development tree. See [`COMPATIBILITY.md`](COMPATIBILITY.md) for overall profile status.

## Summary

`PERF-10` resolves all five structural render-thread blockers cataloged in the [2026-12-11 renderer performance audit](2026-12-11-renderer-performance-audit.md) and introduces a double-buffered immutable render frame snapshot + command queue (`inc/renderer/frame_snapshot.h`, `src/renderer/frame_snapshot.c`, `src/renderer/renderer.c`) with deterministic single-threaded rollback (`r_render_thread 0`):

1. **Double-Buffered Immutable Frame Snapshot (`r_frame_snapshot_t`):**
   - Deep-copies `refdef_t`, entities, dynamic lights, lightstyles, particles, beams, flares, and cvar snapshots into pre-reserved double-buffered slots (`avg_capture_us = 1.1 us`), eliminating borrowed live client pointers and in-place mutations to client `entity_t::next` and `dlight_t::transformed`.
2. **Eliminating Mid-Frame Synchronous Client Callbacks:**
   - Added `R_RenderQueue_QueryCachedLightPoint` / `R_RenderQueue_CacheLightPoint` to decouple `V_SetLightLevel` (`R_LightPoint`) from synchronous backend queries (`99.4%–99.7%` cache hit rate, `1` miss per map load).
   - Moved `SCR_DrawStats()` out of `GL_R_EndFrame()` (`src/refresh/main.c`) into `SCR_UpdateScreen()` (`src/client/screen.c`) before `R_EndFrame()`.
   - Snapshotted backend-consumed cvars on the main thread prior to worker dispatch.
3. **Concurrent Vulkan Shadow + World Frontend Threading (`src/rend_vk/vk_main.c`, `vk_world.c`):**
   - When `r_render_thread 1` (default) is active on Vulkan, a dedicated render worker thread executes `ShadowFrontend_BuildFrame`, `VK_Shadow_UpdateDlights`, `VK_World_RenderFrame`, and `R_RenderQueue_CacheLightPoint` concurrently while the main thread prepares `VK_UI_DrawScreenBlend`, 2D HUD, RmlUi, and console overlays, joining cleanly in `VK_FinishPendingThreadedFrame()` before `VK_PostProcess_RenderFrame`, `VK_Entity_RenderFrame`, and `VK_DrawFrame`.
   - Exposed `renderQueueStats` console telemetry (`captured`, `threaded_frames`, `avg_capture_us`, `lp_hits`, `lp_misses`).
4. **Pre-Existing Multi-Map Vulkan `Md5Weights` Lifetime Fix (`src/rend_vk/vk_entity.c`, `vk_shadow.c`, `vk_main.c`, `vk_local.h`):**
   - Multi-map stress testing (`base1 -> base2 -> base1`) surfaced a pre-existing bug where `VK_Entity_UploadMd5WeightBuffer()` destroyed the previous `gpu_md5_weight_buffer` without waiting for submitted frames or updating all frame slots / invalidating `vk_shadow` MD5 descriptors, and `VK_Entity_BeginRegistration()` did not clear `vk_entity.frame_active`, triggering `VUID-vkCmdDrawIndexed-None-08114` during map transitions. Draining submitted frames before buffer replacement, updating all in-flight entity descriptor slots, adding `VK_Shadow_InvalidateMd5Descriptors()` + unconditional `VK_Shadow_SyncFrameMd5Descriptor()`, and resetting `vk_entity.frame_active` resolved it completely (`0` VUIDs across full 3-map cycle).

## `PERF-10` 10-Case Live Validation & Parity Matrix

All 10 live test runs (`1280x720` windowed, `+set vid_fullscreen 0`) exited `0` with **`0` GL errors** (`gl_showerrors 2`) and **`0` Vulkan validation VUIDs** (`VK_LAYER_KHRONOS_validation`, `error,warn`):

| Case | Mode | Parity (`rt1` vs `rt0` MAE) | Snapshot / Thread Telemetry | Validation |
| --- | --- | ---: | --- | --- |
| `GL q2re base1` | `r_render_thread 1` vs `0` | `1.22` | `avg_capture = 1.1 us`, `lp_hits = 335 / 336` (`99.7%`) | `0` GL errors |
| `GL q2re mgu2m2` | `r_render_thread 1` vs `0` | `0.36` | `lp_hits = 158 / 159` (`99.4%`) | `0` GL errors |
| `VK q2re base1` (RTX 4060) | `r_render_thread 1` vs `0` | `0.11` | `threaded = 285 / 286`, `avg_capture = 1.1 us`, `lp_hits = 285 / 286` (`99.7%`), CPU `3.00 -> 2.57 ms` (**-14.3%**) | `0` VUIDs |
| `VK q2re mgu2m2` (RTX 4060) | `r_render_thread 1` vs `0` | `0.015` | `threaded = 189 / 190`, `lp_hits = 189 / 190` (`99.5%`) | `0` VUIDs |
| `VK q2re 3-map cycle` (`base1 -> base2 -> base1`) | `r_render_thread 1` | Multi-map stress | `captured = 526`, `threaded = 523`, `lp_hits = 523`, `lp_misses = 3` (1/map) | `0` VUIDs |
| `GL q2re 3-map cycle` (`base1 -> base2 -> base1`) | `r_render_thread 1` | Multi-map stress | `captured = 559`, `lp_hits = 556`, `lp_misses = 3` (1/map) | `0` GL errors |

## Final Cumulative 12-Case `PERF-01` Benchmarks (`PERF-08`–`PERF-12` Combined)

Measured via `scripts/bench_renderers.py` (`1280x720` windowed, `+set vid_fullscreen 0`, idle GPU) comparing pre-`PERF-08..12` baseline (`c557d9fe`) to final combined tree (`qwi = 0` on all 12 cases):

| Profile / Map | Backend / GPU | CPU Median (Pre -> Post) | GPU Median (Pre -> Post) | Draws (Pre -> Post) | `qwi` (Pre -> Post) |
| --- | --- | ---: | ---: | ---: | ---: |
| `q2re base1` (Win64) | OpenGL (Intel Iris Xe) | `2.36 -> 1.57 ms` (**-33.5%**, p95 `-44.8%`) | `3.29 -> 2.85 ms` (**-13.4%**) | `43 -> 43` | `0 -> 0` |
| `q2re base1` (Win64) | Vulkan (NVIDIA RTX 4060) | `3.43 -> 1.79 ms` (**-47.8%**) | `0.52 -> 0.49 ms` (**-5.8%**) | `83 -> 49` (**-41.0%**) | `0 -> 0` |
| `q2re base1` (Win64) | Vulkan (Intel Iris Xe) | `10.96 ms` (Tier 2 fallback) | `8.70 ms` | `80` | `0` |
| `q2re mine1` (Win64) | OpenGL (Intel Iris Xe) | `1.08 -> 1.10 ms` | `2.31 -> 2.37 ms` | `38 -> 39` | `0 -> 0` |
| `q2re mine1` (Win64) | Vulkan (NVIDIA RTX 4060) | `0.66 -> 0.82 ms` | `0.35 -> 0.35 ms` (p95 `0.41 -> 0.38 ms`) | `98 -> 83` (**-15.3%**) | **`2 -> 0`** |
| `q2re mine1` (Win64) | Vulkan (Intel Iris Xe) | `21.26 ms` (Tier 2 fallback) | `18.86 ms` | `100` | `0` |
| `q2re mgu2m2` (Win64) | OpenGL (Intel Iris Xe) | `3.05 -> 4.54 ms` (isolated A/B: `1.68 ms`) | `1.41 -> 1.44 ms` (A/B: `1.25 ms`) | `169 -> 169` | `0 -> 0` |
| `q2re mgu2m2` (Win64) | Vulkan (NVIDIA RTX 4060) | `1.95 -> 1.82 ms` (**-6.7%**) | `0.33 -> 0.36 ms` | `611 -> 544` (**-11.0%**) | **`2 -> 0`** |
| `q2re mgu2m2` (Win64) | Vulkan (Intel Iris Xe) | `3.99 ms` (Tier 2 fallback) | `3.00 ms` | `611` | `0` |
| `q2 base1` (Win32) | OpenGL (Intel Iris Xe) | `0.62 -> 0.75 ms` | `0.88 -> 0.91 ms` | `65 -> 65` | `0 -> 0` |
| `q2 base1` (Win32) | Vulkan (NVIDIA RTX 4060) | `0.53 -> 0.45 ms` (**-15.6%**) | `0.20 -> 0.21 ms` | `74 -> 43` (**-41.9%**) | `0 -> 0` |
| `q2 base1` (Win32) | Vulkan (Intel Iris Xe) | `5.15 ms` (Tier 2 fallback) | `4.36 ms` | `73` | `0` |

## Automated & Cross-Arch Verification

- **Win64 (`meson/build/win64-dev`, `-Dwerror=true`):** `0` warnings, `0` errors, **`20 / 20`** Meson unit tests pass (including `frame_snapshot_tests`).
- **Win32 (`meson/build/win32-dev`, `-Dwerror=true`):** `0` warnings, `0` errors, **`20 / 20`** Meson unit tests pass.
- **SPIR-V & Contract Tests:** `python scripts/gen_vk_shaders.py --check` (`79` modules fresh across `8` headers); `pytest -q` (`91 passed`).

## Rollback & Fallbacks

- `r_render_thread 0`: deterministic single-threaded submission executing synchronously on the main thread with zero background render-thread wakeups.
