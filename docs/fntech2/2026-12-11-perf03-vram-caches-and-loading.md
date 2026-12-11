# PERF-03 — VRAM suballocation, pipeline/shader caches, and load-time batching

- **Date:** 2026-12-11
- **Status:** Closed (`PERF-03`)
- **Host:** Windows 11 (x64 & x86), NVIDIA GeForce RTX 4060 Laptop GPU (Vulkan 1.4) and Intel Iris Xe Graphics (OpenGL 4.6)
- **Builds verified:** `meson/build/win64-dev` (`10/10` Meson tests) and `meson/build/win32-dev` (`-Dwerror=true`, `10/10` Meson tests)
- **Machine-readable companion:** [`2026-12-11-perf03-vram-caches-and-loading.json`](2026-12-11-perf03-vram-caches-and-loading.json)

## Summary of changes

### Vulkan (`src/rend_vk/`)
1. **Clean-room slab/pool VRAM suballocator (`vk_alloc.h`, `vk_alloc.c`)**:
   - Suballocates device-local (`32 MiB`) and host-visible (`16 MiB`) memory blocks with separate buffer and optimal-image slabs (preserving `bufferImageGranularity` by construction), persistent whole-block mapping for host-visible blocks, dedicated allocations for oversized resources (`> block/2`), first-fit coalescing free-lists, and 32/64-bit safe `VK_HANDLE_KEY` handle tracking.
   - Routed all buffer and image allocations across `vk_main.c`, `vk_ui.c`, `vk_world.c`, `vk_entity.c`, `vk_postprocess.c`, `vk_shadow.c`, and `vk_debug.c` through `vk_alloc`.
   - Total `vkAllocateMemory` calls dropped to **`11`** on full `q2re base1` (Win64, well below the `< 64` target) and **`5`** on classic `q2 base1` (Win32 x86).
2. **Disk-persisted `VkPipelineCache` (`r_vk_pipeline_cache`, default `1`, `0` rollback)**:
   - Loaded at device creation and saved on shutdown to `<gamedir>/vk_pipeline_cache.bin`, passed to every `vkCreateGraphicsPipelines` call across `vk_ui.c`, `vk_world.c`, `vk_entity.c`, `vk_postprocess.c`, `vk_shadow.c`, and `vk_debug.c` (eliminating all `VK_NULL_HANDLE` pipeline cache calls).
3. **Load-time batching and algorithmic fixes**:
   - Batched virgin image uploads during registration into a shared `16 MiB` transfer stream (`VK_UI_BeginUploadBatch` / `VK_UI_FlushUploadBatch`, flushed safely before sky copy, frame begin, destruction, and registration end), removing `vkDeviceWaitIdle` from virgin `VK_UI_SetImagePixels`.
   - Deferred global MD5 weight SSBO rebuilds to `VK_Entity_EndRegistration` (fixing `O(N^2)` uploads during registration).
   - Replaced `O(N^2)` MD2 vertex deduplication in `VK_Entity_LoadMD2` with an `O(N)` open-addressed hash table.
   - Replaced `O(N)` `VK_UI_FindImageByName` lookup with an `O(1)` open-addressed hash table (`VK_UI_NameTable*`).
   - Replaced per-pixel `pow()` in `VK_UI_ApplyTextureGamma` with a 256-entry LUT.

### OpenGL (`src/refresh/`)
1. **Disk-cached GL program binaries (`gl_shader_cache`, default `1`, `0` rollback) & parallel shader compilation**:
   - Loaded `GL_ARB_get_program_binary` (`qglGetProgramBinary`, `qglProgramBinary`, `qglProgramParameteri`) and `GL_KHR_parallel_shader_compile` (`qglMaxShaderCompilerThreadsKHR(0xFFFFFFFFu)`).
   - Persists compiled shader binaries to `<gamedir>/gl_program_cache.bin` keyed by GL vendor/renderer/version/architecture/caps/UBO-size fingerprint and exact per-program GLSL source hash, validates binary format before loading (zero GL errors across driver updates), and warms common 2D/world/mesh/blur/postfx permutations at init.
2. **Uniform-driven Gaussian blur (`UBO_BLUR` / `BlurKernel`)**:
   - Moved Gaussian blur offsets and weights from compile-time GLSL arrays into `UBO_BLUR` (`gl_static.blur_buffer`). Changing window size, resolution scale, or `gl_bloom_sigma` updates only 432 bytes of UBO data and triggers **zero** blur shader deletions or recompilations.
3. **O(N) MD2 vertex deduplication (`src/refresh/models.c`)**:
   - Replaced the `O(N^2)` vertex dedup loop in `MOD_LoadMD2` with an `O(N)` open-addressed hash table producing identical vertex ordering and index remapping.

## Measured verification

| Workload (1280×720 windowed, isolated homedir) | Cold wall-clock | Warm wall-clock | Cache / VRAM stats | Validation / steady-state |
| --- | ---: | ---: | --- | --- |
| `q2re base1` Vulkan Win64 (RTX 4060) | `4.646 s` | `4.133 s` (**-11.0%**) | `vkAllocateMemory=11` (`320.0 MiB` in 11 slabs), `vk_pipeline_cache.bin` = `1,316,720 B` | `0` VUIDs (`VK_LAYER_KHRONOS_validation`), `0` `queue_wait_idles`/`device_wait_idles`, `cpu_med=8.166 ms`, `gpu_med=2.639 ms` |
| `q2re base1` OpenGL Win64 (Iris Xe, bloom + sigma changes `14->6`) | `4.298 s` | `3.768 s` (**-12.3%**) | `gl_program_cache.bin` = `882,441 B`, **`23 hits / 0 misses`** (0 blur recompiles) | `0` GL errors (`gl_showerrors 2`), `cpu_med=5.079 ms`, `gpu_med=2.312 ms` |
| `q2 base1` Vulkan Win32 x86 (RTX 4060) | `5.195 s` *(with validation)* | `3.987 s` | `vkAllocateMemory=5` (`128.0 MiB` in 5 slabs), pipeline cache loaded | `0` VUIDs, `0` wait-idles, `cpu_med=0.580 ms`, `gpu_med=0.167 ms` |
| `q2 base1` OpenGL Win32 x86 (Iris Xe) | `10.003 s` | `2.175 s` (**4.60× faster**) | **`16 hits / 0 misses`** | `0` GL errors, `cpu_med=1.171 ms`, `gpu_med=0.460 ms` |

- **Rollback checks:** `r_vk_pipeline_cache 0` (`4.563 s`, no cache file written, `0` VUIDs) and `gl_shader_cache 0` (`2.803 s`, no cache file written, `0` GL errors) both passed cleanly.
- **Visual parity:** Paired OpenGL and Vulkan `q2re base1` screenshots inspected and verified pixel-consistent.
