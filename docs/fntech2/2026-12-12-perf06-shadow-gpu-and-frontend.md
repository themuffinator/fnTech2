# PERF-06 — GPU-resident shadow casting, shadow frontend pruning, static/dynamic split, and planar-shadow deduplication

- **Date:** 2026-12-12
- **Status:** Closed (`PERF-06`)
- **Host:** Windows 11 (x64 & x86), NVIDIA GeForce RTX 4060 Laptop GPU (Vulkan 1.4) and Intel(R) Iris(R) Xe Graphics (Vulkan 1.3 & OpenGL 4.6)
- **Builds verified:** `meson/build/win64-dev` (`11/11` Meson tests) and `meson/build/win32-dev` (`-Dwerror=true`, `11/11` Meson tests)
- **Machine-readable companion:** [`2026-12-12-perf06-shadow-gpu-and-frontend.json`](2026-12-12-perf06-shadow-gpu-and-frontend.json)

## Summary of changes

### 1. Planar shadow deduplication & early frustum culling (`src/refresh/gl.h`, `shadow.c`, `mesh.c`, `src/rend_vk/vk_shadow.{h,c}`, `vk_entity.c`)
- Added `r_shadowmaps_skip_planar` (default `1`, `CVAR_ARCHIVE`, rollback `0`) with `GL_Shadow_SuppressPlanar()` and `VK_Shadow_SuppressPlanar()`: when `r_shadowmaps 1` has active shadow-map pages, redundant default `gl_shadows 2` CPU planar shadows are skipped automatically, while classic `q2` / `r_shadowmaps 0` / scenes with zero active shadow maps retain classic planar shadows unchanged.
- Moved frustum culling **before** `GL_LightPointEx` / `cull_shadow` / `setup_color` in `src/refresh/mesh.c` (eliminating duplicate `setup_color()` calls via `bool color_ready`) and moved planar suppression and shadow-column frustum rejection **before** `VK_World_GroundPoint()` in `src/rend_vk/vk_entity.c`.

### 2. Shared shadow frontend compaction & scheduling (`inc/renderer/shadow_frontend.h`, `src/renderer/shadow_frontend.c`, `src/refresh/main.c`, `src/rend_vk/vk_main.c`)
- **Memory compaction (~42 MiB dual BSS → `< 512 KiB` single dynamic active state, `0 B` inactive):** Replaced the two static ~21 MiB BSS `shadow_frontend_state_t` instances (`GL` + `VK`) with one dynamically allocated active-backend state whose light and caster visrow slabs allocate dynamically to `bsp->visrowsize`. Added `ShadowFrontend_Reset()` on `BeginRegistration` across both backends so stale map state is cleared immediately on level transitions.
- **CPU pruning & hash stability:**
  - Cached per-handle model exclusion and transient-no-shadow checks keyed by `qhandle_t` (invalidated on map/exclusion-list changes), removing 16 `Q_strcasestr` scans per entity per frame.
  - Cached frontend policy cvars (eliminating per-frame `sscanf` and 1 KiB/light policy copies), eliminated the 8.4 KiB/view stack copy, and skipped `ShadowFrontend_CollectCasters` completely when `selected_light_count == 0` or `SHADOW_CACHE_WORLD_ONLY`.
  - Deduplicated triple `BSP_BoxLeafs` queries into `ShadowFrontend_ProbeLightSphere` and computed each light's world PVS once across all 6 cube faces via `ShadowFrontend_PrepareLightWorldPvs`.
  - Replaced order-dependent hashing with order-independent 64-bit XOR+sum mixing (`static_caster_hash` and `dynamic_caster_hash`) so unstable sorting never invalidates static shadow pages.
  - Fixed `caster->animated = (ent->frame != ent->oldframe)` and gated `oldframe`/`backlerp` hashing on `frame != oldframe`, preventing Q2RE's per-frame `backlerp` sweep from marking stationary non-animating entities as animated (dropping `base1` dynamic casters from `29/29` to `5/29`, and `mine1` from `29/29` to `9/29`).
- **Static/dynamic split & scheduling controls:**
  - Partitioned each view's caster index slice into `[0 .. static_caster_count)` static casters and `[static_caster_count .. caster_count)` dynamic casters, setting `view->dynamic_only` whenever only dynamic casters changed.
  - Added camera-frustum cube-face culling (`r_shadow_cull_faces`, default `1`), frustum-biased light selection scoring, distance-based shadow resolution LOD (`r_shadow_lod`, default `1`, verified placing far `mine1` lights in the `256` pool and near lights in the `512` pool), and per-frame dynamic update staggering (`r_shadow_update_budget`, default `0` unlimited; positive values cap steady-state dynamic refreshes per frame while always rasterizing new/evicted/sun views immediately).

### 3. OpenGL GPU-resident shadow passes & VRAM cuts (`src/refresh/qgl.{h,c}`, `gl.h`, `models.c`, `tess.c`, `shadow.c`)
- **Zero duplicate CPU model shadow RAM:** Removed `model->shadow_vertex_data` and `model->shadow_index_data` from `model_t` (`gl.h`, `models.c`).
- **GPU-resident casters (`r_shadow_gpu_casters`, default `1`, rollback `0`):**
  - Static BSP world and inline bmodels render directly from `gl_static.world.buffer` / `gl_static.world.indices` via `GL_DrawWorldIndexSlice` (1 opaque indexed draw + texture-batched alpha cutouts instead of per-face program switches).
  - MD2/MD3 and MD5 entities render directly from `model->buffers[0]/[1]` using dedicated GPU shadow shaders (`md2_program`, `md5_program`, and moment variants, with SSBO + TBO fallback for MD5 joints).
- **Backface culling (`r_shadow_cull`, default `1`, rollback `0`):** Enabled `GL_CW`/`GL_BACK` culling on opaque point/spot shadow geometry while keeping cutouts and sun cascades two-sided by default (`r_shadow_cull 2` opts into sun culling) so void-stripped BSP ceilings never leak sunlight indoors.
- **VRAM, moment mips, static reuse & cleanup:** Switched moment arrays from `GL_RGBA16F` to `GL_RG16F` (halving VRAM and bandwidth, with `GL_RGBA16F` fallback) capped at 3 mip levels (`GL_TEXTURE_MAX_LEVEL = 2`); added pool resolution/capacity shrink (`120` frames / immediate on `r_shadow_res` drop); added static depth/moment layer blitting via `qglBlitFramebuffer`; removed per-frame `qglIsEnabled(GL_SCISSOR_TEST)` queries and redundant backend per-caster frustum re-culling.

### 4. Vulkan GPU-resident shadow passes, double-buffering & VRAM cuts (`src/rend_vk/vk_world.{h,c}`, `vk_entity.{h,c}`, `vk_shadow.{h,c}`, `shaders/vk_shadow_gpu_*.vert`, `vk_world_spv.h`, `scripts/gen_vk_shaders.py`)
- **GPU-resident shadow pipelines (`r_shadow_gpu_casters`, default `1`, rollback `0`):**
  - Added three dedicated GLSL vertex shaders (`vk_shadow_gpu_bmodel.vert`, `vk_shadow_gpu_md2.vert`, `vk_shadow_gpu_md5.vert`; `71/71` SPIR-V modules validated across 8 headers), plus indexed static world draws consuming `vk_world.vertex_buffer` directly.
  - Added per-frame mapped 64 B entity instance buffers and deduplicated per-frame MD5 joint palette SSBO uploads across all shadow views.
- **Backface culling (`r_shadow_cull`, default `1`, rollback `0`):** Added `VK_CULL_MODE_BACK_BIT` shadow pipelines (correct for Vulkan's positive-Y shadow viewport winding) alongside two-sided pipelines for cutouts, reflected meshes, and default sun cascades (`r_shadow_cull 1`).
- **Double-buffered shadow arrays & wait-idle-free reallocation (`r_vk_shadow_double_buffer`, default `1`, rollback `0`):**
  - Replaced single shared shadow image arrays with per-frame-in-flight double-buffered slots (`slots[2]`) and versioned `slot_version` / `slot_static_version` catch-up (avoiding Frame N → N+1 GPU serialization and ping-pong static rebuilds).
  - Replaced `vkDeviceWaitIdle` in `VK_Shadow_EnsureResources` with deferred frame-fenced retirement (`VK_Shadow_RetireResourceBundle`), verified at `0` `device_wait_idles` and `0` VUIDs across live `r_shadow_res 512 → 256 → 512` transitions.
- **Moments & static layer reuse:** Preferred `VK_FORMAT_R16G16_SFLOAT` moments capped at `3` mips (`0..2`, halving moment VRAM/blit traffic vs. 10-mip `R16G16B16A16F`), and added per-slot static depth/moment caching (`vkCmdCopyImage` + `LOAD_OP_LOAD` render pass) with proper depth+stencil aspect masks on combined formats.
- **Layered/multiview cubemap evaluation (deferred):** Evaluated `VK_KHR_multiview` (Vulkan 1.1+, outside core Vulkan 1.0) and geometry-shader `gl_Layer` amplification for 6-face point lights. Quake II Rerelease's scenes are dominated by single-face spotlights and camera-frustum-culled point faces that cache, evict, and LOD independently per `(light, face)` page across resolution pools; lockstep 6-face layered passes would forfeit per-face frustum culling, per-face static reuse, and Vulkan 1.0 baseline portability (while GS amplification degrades vertex throughput on desktop GPUs). With per-face static reuse (`world=0/0`) and GPU-resident draws already holding RTX 4060 shadow GPU cost to `0.034–0.046 ms`, layered/multiview cubemaps are intentionally deferred.

## Measured verification

### Official `PERF-01` cross-backend harness (`1280×720` windowed, `r_vsync 0`, `r_maxfps 0`)

| Workload | Before (`PERF-05`) | After (`PERF-06` default) | Delta vs. `PERF-05` |
| --- | --- | --- | --- |
| `q2re base1` Vulkan Win64 (RTX 4060) | `gpu=1.378 ms`, `wo=0.441 ms`, `en=0.058 ms`, `draws=106` | **`cpu=3.393 ms` (`shd=0.509`), `gpu=0.634 ms` (`p95=0.697`), `shd=0.046 ms`, `wo=0.433 ms`, `en=0.049 ms`, `pf=0.039 ms`, `draws=76`** | **-54.0% total GPU**, **-28.3% draws (`106 → 76`)**, `0` stalls |
| `q2re base1` Vulkan Win64 (Iris Xe) | `en=2.395 ms`, `scene=7.273 ms`, `draws=107` | **`cpu=7.294 ms` (`shd=0.619`), `gpu=6.190 ms`, `shd=0.182 ms`, `wo=3.970 ms`, `en=0.584 ms`, `draws=77`** | **-75.6% `entities` GPU**, **-28.0% draws (`107 → 77`)**, `0` stalls |
| `q2re mine1` Vulkan Win64 (RTX 4060) | — | **`cpu=0.669 ms` (`shd=0.159`), `gpu=0.381 ms` (`p95=0.446`), `shd=0.034 ms`, `draws=91`** | Clean GPU shadows + distance LOD (`256:4, 512:2`) |
| `q2re mine1` Vulkan Win64 (Iris Xe) | — | **`cpu=4.765 ms` (`shd=0.330`), `gpu=3.149 ms`, `shd=0.131 ms`, `draws=91`** | `0` stalls |
| `q2re mgu2m2` Vulkan Win64 (RTX 4060) | `gpu=0.282 ms`, `draws=603` | **`cpu=2.570 ms` (`shd=0.014`), `gpu=0.278 ms`, `shd=0.001 ms`, `draws=603`** | Parity (`0` shadow lights → `CollectCasters` skipped) |
| `q2re base1` OpenGL Win64 (Iris Xe) | `gpu=2.280 ms`, `draws=58` | **`cpu=3.924 ms` (`shd=0.849`), `gpu=2.647 ms` (`shd=0.185`), `draws=46`** | **-20.7% GL draws (`58 → 46`)**, `0` GL errors |
| `q2re mine1` OpenGL Win64 (Iris Xe) | — | **`cpu=1.425 ms` (`shd=0.455`), `gpu=1.248 ms` (`shd=0.118`), `draws=38`** | `0` GL errors |
| `q2 base1` Vulkan Win32 x86 (RTX 4060) | `draws=67`, `allocs=5` | **`cpu=1.075 ms` (`shd=0.015`), `gpu=0.163 ms`, `draws=67`, `vk_allocs=3`** | Classic planar shadows preserved; **-2 VRAM allocs** |
| `q2 base1` OpenGL Win32 x86 (Iris Xe) | `gpu=0.444 ms`, `draws=65` | **`cpu=0.847 ms`, `gpu=0.443 ms`, `draws=65`** | Exact classic parity (`0` GL errors) |

### Direct `PERF-06` A/B shadow ablation (default vs. full `PERF-06` rollback: `r_shadowmaps_skip_planar 0`, `r_shadow_gpu_casters 0`, `r_shadow_cull_faces 0`, `r_shadow_lod 0`, `r_shadow_cull 0`, `r_vk_shadow_double_buffer 0`)

| Workload (shadowmaps active) | Full `PERF-06` rollback | `PERF-06` default | Delta |
| --- | --- | --- | --- |
| `q2re base1` VK RTX 4060 (PCF, uncached `r_shadow_cache 0`) | `cpu=5.182 ms` (`shd=0.846`), `gpu=0.940 ms`, `draws=103` | **`cpu=3.313 ms` (`shd=0.562`), `gpu=0.629 ms`, `draws=77`** | **-36.1% CPU**, **-33.6% shadow CPU**, **-33.1% GPU**, **-25.2% draws** |
| `q2re base1` VK RTX 4060 (VSM `R16G16F` 3-mip, uncached) | `cpu=4.028 ms` (`shd=0.625`), `gpu=0.833 ms`, `draws=103` | **`cpu=3.383 ms` (`shd=0.556`), `gpu=0.573 ms`, `draws=77`** | **-16.0% CPU**, **-31.2% GPU**, **-25.2% draws** |
| `q2re mine1` VK RTX 4060 (PCF, cached steady-state) | `cpu=0.950 ms` (`shd=0.309`), `gpu=0.504 ms`, `draws=96` | **`cpu=0.577 ms` (`shd=0.138`), `gpu=0.374 ms`, `draws=91`** | **-39.3% CPU**, **-55.3% shadow CPU**, **-25.8% GPU** |
| `q2re mine1` VK RTX 4060 (PCF, uncached `r_shadow_cache 0`) | `cpu=1.627 ms` (`shd=0.390`), `gpu=0.561 ms`, `draws=96` | **`cpu=0.885 ms` (`shd=0.192`), `gpu=0.383 ms`, `draws=91`** | **-45.6% CPU**, **-50.8% shadow CPU**, **-31.7% GPU** |
| `q2re base1` VK Iris Xe (PCF, cached steady-state) | `cpu=6.802 ms` (`shd=0.805`), `gpu=5.927 ms`, `draws=103` | **`cpu=6.287 ms` (`shd=0.543`), `gpu=5.729 ms`, `draws=77`** | **-32.5% shadow CPU**, **-3.3% GPU**, **-25.2% draws** |
| `q2re mine1` VK Iris Xe (PCF, cached steady-state) | `cpu=3.530 ms` (`shd=0.493`), `gpu=3.172 ms`, `draws=96` | **`cpu=3.483 ms` (`shd=0.187`), `gpu=3.111 ms`, `draws=91`** | **-62.1% shadow CPU**, **-1.9% GPU** |
| `q2re base1` GL Iris Xe (PCF, cached steady-state) | `cpu=3.789 ms` (`shd=0.741`), `gpu=2.450 ms` | **`cpu=3.069 ms` (`shd=0.652`), `gpu=2.402 ms`** | **-19.0% CPU**, **-12.0% shadow CPU**, **-2.0% GPU** |
| `q2re base1` GL Iris Xe (PCF, uncached `r_shadow_cache 0`) | `cpu=4.205 ms` (`shd=0.794`), `gpu=2.694 ms` | **`cpu=3.519 ms` (`shd=0.733`), `gpu=2.508 ms`** | **-16.3% CPU**, **-6.9% GPU** |
| `q2re base1` GL Iris Xe (VSM `RG16F` 3-mip, uncached) | `cpu=4.123 ms` (`shd=0.855`), `gpu=2.747 ms` (`shd=0.511`) | **`cpu=3.010 ms` (`shd=0.722`), `gpu=2.425 ms` (`shd=0.457`)** | **-27.0% CPU**, **-11.7% GPU**, **-10.6% shadow GPU** |

### Validation, unit tests, and screenshot parity
- **Vulkan validation (`VK_LAYER_KHRONOS_validation`):** `0` VUIDs and `0` validation errors across all **14** tested configurations (`q2re base1` PCF, Hard, VSM `R16G16F` 3-mip, EVSM `R16G16F` 3-mip, PCSS, Sun cascade, CPU caster rollback, single-buffer rollback, no-cull rollback, planar rollback, live `r_shadow_res 512 → 256 → 512` resize; `mine1`; `mgu2m2`; and Win32 classic `q2 base1`).
- **Stalls & GL errors:** `0` steady-state `queue_wait_idles`, `0` `device_wait_idles` (including mid-run shadow pool resize), and `0` OpenGL errors under `gl_showerrors 2` across all **8** tested GL configurations (`q2re base1` PCF, VSM `RG16F` 3-mip, EVSM `RG16F` 3-mip, Sun, CPU rollback, live `r_shadow_res` shrink, `mine1`, and Win32 classic `q2 base1`).
- **Static layer caching verified via `r_shadow_dump`:** Steady-state `world=0/0` static face rebuilds and `allocations=0` on both Vulkan (`moment-fmt=R16G16F mips=3 slots=2`) and OpenGL (`moment 2d-array RG16F mips=3`), with `casters=29 dynamic=5` on `base1` and `casters=29 dynamic=9` on `mine1`.
- **Automated tests:** `11/11` Meson tests passing on both `win64-dev` and `win32-dev` (`-Dwerror=true`, including new `test_shadow_frontend_perf06_memory_and_hash_invariance` and `test_shadow_frontend_perf06_frustum_cull_lod_and_budget`), `python scripts/gen_vk_shaders.py --check` (`71` SPIR-V modules validated), and `pytest -q` (`64 passed`, including `test_perf06_shadow_gpu_and_frontend_contract`).
- **Clean engine screenshot parity:**
  - `q2re base1` Vulkan `PERF-06` default vs. full rollback: `MAE = 1.523`, `p99 = 15.0` (animated drop-pod strobe phase; identical strut, wall, girder, and barrel shadows).
  - `q2re base1` Vulkan vs. OpenGL PCF: `MAE = 3.947`; VSM (`R16G16F` vs. `RG16F`, 3 mips): `MAE = 4.003` (objective typewriter/icon phase; visually matched shadow silhouettes and softness).
  - `q2re base1` Vulkan `r_shadow_sun 1`: crisp angled sunlight through the ceiling breach with zero indoor ceiling light leaks.
  - Classic Win32 `q2 base1` Vulkan & OpenGL: planar `gl_shadows 2` preserved cleanly when zero shadow maps are active.
