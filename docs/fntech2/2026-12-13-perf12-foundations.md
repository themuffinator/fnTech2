# 2026-12-13 — PERF-12 Foundations: Bounded Parallel Job System, Hardware Capability Ladder & Renderer Hardening

> **Development status:** This record captures measured Windows x64 and x86 build, unit-test, validation, and runtime verification for `PERF-12` against the `0.1.0` development tree. See [`COMPATIBILITY.md`](COMPATIBILITY.md) for overall profile status.

## Summary

`PERF-12` establishes the clean-room concurrency, hardware-tiering, memory-safety, and structural foundations required by `PERF-08`–`PERF-11` and future `REND-09`–`REND-12` work:

1. **Bounded Portable Parallel Job System (`inc/common/jobs.h`, `src/common/jobs.c`, `src/common/async.c`):**
   - Replaced the single-worker `src/common/async.c` runner with a bounded N-worker job scheduler (`jobs_enable`, `jobs_deterministic` defaulting `1` on `fntech2.ded`, `jobs_threads`, `jobs_queue_capacity`) featuring fixed pre-reserved capacities, explicit retryable `JOB_SUBMIT_QUEUE_FULL` saturation, cycle-free chronological DAG dependencies, starvation-preventing priority aging, zero-spin condition-variable waits, cooperative cancellation tokens, per-worker scratch arenas, post-load `Sys_ReleaseFreeHeapMemory()`, `jobsStats`, `jobsSelfTest`, and clean shutdown quiescence.
   - Wired parallel PVS2 cluster building (`src/common/bsp.c`), multi-threaded Vulkan secondary shadow command-buffer recording (`VK_Shadow_Record` per-worker `VkCommandPool` + `r_vk_mt_record`, verified `0` VUIDs), and parallel loading/pipeline workers (`PERF-08`/`PERF-11`).
2. **Truthful 4-Tier Hardware Capability Ladder (`inc/renderer/hw_caps.h`, `src/renderer/hw_caps.c`, `src/client/presets.c`):**
   - Replaced fabricated discrete-GPU / `2048 MiB` fallback assumptions with real OpenGL and Vulkan adapter-class, VRAM budget (`VK_EXT_memory_budget` / GL memory queries), 32-bit VA, and extension probing (`r_renderTier`: `auto|legacy|baseline|modern|gpu_driven`).
   - Fixed dead `r_shadow_res` preset targets to `r_shadowmap_size` (preserving alias sync via `src/renderer/cvar_sync.c`) and exposed explicit Tier 0–3 capability contracts and decline reasons in `gfxInfo`.
3. **32-bit VA / Low-VRAM Hardening & Idle Reclamation:**
   - Eliminated the unconditional 64 MiB static BSS `lm_buffer` in `src/refresh/surf.c` via map-sized dynamic allocation freed in `LM_FreeBuffers()`.
   - Adapted `src/rend_vk/vk_alloc.c` slab sizing for 32-bit x86 and `<= 2 GiB` VRAM (`8 MiB` device / `4 MiB` host vs. `32 / 16 MiB` on 64-bit discrete GPUs) and added 30-second periodic idle reclamation (`VK_Alloc_ReclaimIdleBlocks`, `R_RG_PoolEvictIdle`).
4. **Breaking Structural Ceilings (`glProgramKey_t`, Render-Graph, Tier 2+ SSBO Scaling, Unified Cvar Sync):**
   - Replaced 64-bit `glStateBits_t` shader keys with versioned `glProgramKey_t` (`GL_SHADER_CACHE_VERSION` bumped to preserve binary cache isolation).
   - Added a zero-allocation GL/VK frame render-graph & LRU transient target pool (`inc/renderer/render_graph.h`, `src/renderer/render_graph.c`) plus optional `VK_KHR_dynamic_rendering` with automatic Vulkan 1.0 `VkRenderPass` fallback.
   - Expanded Tier 2+ dynamic lights to 256-light SSBOs (`R_LIGHT_CLUSTER_MAX_LIGHTS_SSBO`, `2048 px` shadow pages) while preserving exact Tier 1 64-light UBO fallback, and consolidated cvar alias synchronization onto `src/renderer/cvar_sync.c`.

## Verification Evidence

- **Clean Builds (`/W2 /WX`, `-Dwerror=true`):**
  - Windows x64 (`meson/build/win64-dev`): `0` warnings, `0` errors; `20 / 20` Meson unit tests pass (including `jobs_tests`, `presets_tests`, `renderer_tests`).
  - Windows x86 (`meson/build/win32-dev`): `0` warnings, `0` errors; `20 / 20` Meson unit tests pass.
  - Python contract suite (`pytest -q`): `91 passed`.
  - Embedded SPIR-V verification (`python scripts/gen_vk_shaders.py --check`): `79` modules fresh and valid across `8` headers.
- **Runtime & Validation (Windows x64 & x86, `1280x720` windowed, `+set vid_fullscreen 0`):**
  - `jobsSelfTest`: `PASS` on both threaded (`jobs_enable 1`) and deterministic inline (`jobs_enable 0`) modes; clean shutdown quiescence (`initialized=0 queued=0 running=0`).
  - Vulkan `VK_LAYER_KHRONOS_validation` (`error,warn`): `0` validation errors/warnings with `r_vk_mt_record 1` secondary shadow recording and Tier 3 RTX 4060 / Tier 2 Iris Xe probing.
  - OpenGL `gl_showerrors 2`: `0` GL errors.
  - `PERF-01` 12-case final benchmark (`q2re base1` RTX 4060 Vulkan CPU `3.43 -> 1.79 ms` `-47.8%`; Intel Iris Xe OpenGL CPU `2.36 -> 1.57 ms` `-33.5%`; `qwi=0` across all 12 cases).

## Rollback & Fallbacks

- `jobs_enable 0` or `jobs_deterministic 1`: deterministic inline execution with zero worker threads.
- `r_renderTier legacy|baseline|modern|gpu_driven`: explicit tier override down to Tier 0/1 fallbacks.
- `r_vk_mt_record 0`: single-threaded primary shadow command recording.
