# 2026-12-13 — PERF-11 Loading & Asset Pipeline Acceleration

> **Development status:** This record captures measured Windows x64 and x86 verification for `PERF-11` against the `0.1.0` development tree. See [`COMPATIBILITY.md`](COMPATIBILITY.md) for overall profile status.

## Summary

`PERF-11` brings fnTech3's accelerated loading and asset pipeline to fnTech2 across OpenGL and Vulkan:

1. **Opt-In Load-Stage Profiler (`inc/renderer/load_profiler.h`, `src/renderer/load_profiler.c`, `r_load_perf_log`):**
   - Instruments BSP load, image decode, GPU upload, model load, audio precache, pipeline warming, LRU hits/misses, and BSP cache hits per map transition with machine-readable `FNTECH2_LOAD_PERF_JSON` telemetry.
2. **O(1) Per-Searchpath File/Extension Index (`inc/common/fs_index.h`, `src/common/fs_index.c`, `fs_dir_index`) & Shared Local BSP Cache:**
   - Indexed loose filesystem searchpaths in memory (rebuilt on `FS_Restart` / mod switch) to eliminate OS `fopen`/`stat` miss storms during HD/glowmap/companion probing while preserving strict profile archive precedence.
   - Shared parsed BSP cache between local server `CM_LoadMap` and client `R_BeginRegistration` so mega-maps are never parsed twice (`bsp_cache_hits`).
3. **Cross-Map Texture LRU Retention (`inc/renderer/tex_lru.h`, `src/renderer/tex_lru.c`, `r_texture_lru_mb`) & KTX2 (`inc/renderer/ktx2.h`, `src/renderer/ktx2.c`):**
   - Retained textures across level transitions (`base1 -> base2 -> base1`) under an explicit VRAM/RSS budget (`r_texture_lru_mb`), immediately invalidated on mod, filesystem, or video restart.
   - Added bounds-checked KTX2 (BC1–BC7 + RGBA8) parser with corrupt-input rejection tests in `perf_loading_tests`.
4. **Thread-Safe Parallel Archive I/O (`fs_parallel_io`) & Multi-Threaded Cold Vulkan Pipeline Warming (`r_vk_parallel_pipelines`):**
   - Added read-only parallel archive prefetch + texture decoding via the `PERF-12` job system with per-worker handles / thread-local `z_stream` and deterministic `fs_parallel_io 0` rollback.
   - Parallelized cold Vulkan world and entity pipeline creation across worker-private `VkPipelineCache` instances merged via `vkMergePipelineCaches` (`r_vk_parallel_pipelines 1`, rollback `0`).

## Measured Cold & Warm Load-Time Results (`q2re` 5-map cycle, Win64)

| Backend / Scenario | Rollback (all off) | Accelerated (default on) | Speedup / Delta | Parity / Errors |
| --- | ---: | ---: | ---: | --- |
| OpenGL cold `base1` (`r_load_perf_log`) | `1,134.2 ms` | `778.4 ms` | **-31.4%** | `0` GL errors, `MAE = 2.16` |
| OpenGL warm `base1` (return via LRU) | `288.6 ms` | `49.8 ms` (`lru=367/0`) | **5.80× faster (-82.7%)** | `0` GL errors |
| Vulkan cold `base1` (no disk pipeline cache) | `20,829.8 ms` (wall `24,531 ms`) | `449.0 ms` (wall `2,499 ms`) | **46.4× faster** (pipeline warm) | `0` VUIDs, `MAE = 1.30` |
| Vulkan warm `base1` (return via LRU) | `4,456.4 ms` | `99.8 ms` | **44.7× faster** | `0` VUIDs |

## Automated & Validation Verification

- `perf_loading_tests` (`20 / 20` Win64 & `20 / 20` Win32 Meson tests, `-Dwerror=true`): concurrent archive decompression, `fs_index` precedence & invalidation, corrupt KTX2 rejection, LRU eviction & budget caps.
- `VK_LAYER_KHRONOS_validation` (`error,warn`): `0` validation errors/warnings across full 5-map cycle.
- OpenGL `gl_showerrors 2`: `0` GL errors across full 5-map cycle.

## Rollback & Fallbacks

- `fs_dir_index 0`, `fs_parallel_io 0`, `r_texture_lru_mb 0`, `r_vk_parallel_pipelines 0`: independent deterministic single-threaded / non-retained rollbacks.
