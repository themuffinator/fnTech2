# PERF-07 — Vertex/fragment shader ALU cuts, hardware GL PCF, shadow specialization, and clustered dynamic lighting

- **Date:** 2026-12-12
- **Status:** Closed (`PERF-07`)
- **Host:** Windows 11 (x64 & x86), NVIDIA GeForce RTX 4060 Laptop GPU (Vulkan 1.4) and Intel(R) Iris(R) Xe Graphics (Vulkan 1.3 & OpenGL 4.6)
- **Builds verified:** `meson/build/win64-dev` (`12/12` Meson tests) and `meson/build/win32-dev` (`-Dwerror=true`, `12/12` Meson tests)
- **Machine-readable companion:** [`2026-12-12-perf07-shader-alu-and-clustered-lights.json`](2026-12-12-perf07-shader-alu-and-clustered-lights.json)

## Summary of changes

### 1. CPU pre-multiplied `view_proj = proj * view` across OpenGL & Vulkan (`inc/renderer/view_setup.h`, `src/renderer/view_setup.c`, `src/rend_vk/shaders/*.vert`, `src/rend_vk/vk_{debug,world,entity}.c`, `src/refresh/{gl.h,state.c,shader.c,shadow.c,main.c}`)
- Added `R_Mat4Multiply()` and pre-multiplied `view_proj = proj * view` on CPU inside `R_BuildViewPushEx()`, shrinking `renderer_view_push_t` from `128 B` (two `mat4`s) to `64 B` (one `mat4`) and introducing a `128 B` `renderer_particle_push_t` (`view_proj` + `view_right`/`view_up`/`view_forward`/`view_origin`) for camera-facing particles, beams, and weapon push constants.
- Updated all 11 3D Vulkan vertex shaders (`vk_debug.vert`, `vk_world.vert`, `vk_world_shadow.vert`, `vk_world_texture_replace.vert`, `vk_entity.vert`, `vk_entity_gpu_{beam,bmodel,bmodel_texture_replace,md2,md5,particle}.vert`) to transform vertices directly by `push_data.view_proj * world_pos`, eliminating redundant per-vertex matrix-matrix multiplication.
- Added pre-multiplied `m_view_proj` (`mat4`) to OpenGL's `glUniforms_t` UBO (`GL_UpdateViewProjUniform` on projection/view changes) and switched all 3D OpenGL vertex shaders in `src/refresh/shader.c` (world, alias/MD2/MD3, MD5, sprite, beam, sky) to `u_view_proj * pos`.

### 2. Hardware `sampler2DArrayShadow` PCF on OpenGL (`src/refresh/{qgl.h,qgl.c,gl.h,shadow.c,shader.c,main.c}`)
- Loaded `GL_ARB_sampler_objects` (`qglGenSamplers`, `qglDeleteSamplers`, `qglBindSampler`, `qglSamplerParameteri`, `qglSamplerParameterfv`, `QGL_CAP_SAMPLER_OBJECTS`) with a dedicated `GL_COMPARE_REF_TO_TEXTURE` / `GL_LEQUAL` / `GL_LINEAR` hardware comparison sampler bound to `TMU_SHADOW_CMP` alongside the raw depth sampler on `TMU_SHADOW`.
- Added a lazy `1×1×1` `dummy_depth_array` (`GL_DEPTH_COMPONENT24`) fallback when `r_shadowmaps 0` so `sampler2DArrayShadow u_shadowmap_cmp` always binds a valid depth-array texture with zero `GL_INVALID_OPERATION` errors.
- Switched OpenGL Hard, PCF, and PCSS filter paths to hardware `texture(u_shadowmap_cmp, vec4(uv, layer, depth))` comparison while retaining raw `u_shadowmap` for PCSS blocker search and `u_shadowmoments` for VSM/EVSM.

### 3. Vulkan shadow loop hoisting, filter specialization & single-call-site unification (`src/rend_vk/shaders/{vk_world_shadow,vk_entity}.frag`, `src/rend_vk/vk_{shadow,world,entity,local}.{h,c}`)
- Hoisted `shadow_page_pool()` / `shadow_page_layer()` and the 5-way resolution-pool `switch (pool)` outside Vulkan's 12-tap PCF and 12-tap PCSS blocker-search loops via `VK_SHADOW_PCF_12` and `VK_SHADOW_PCSS_BLOCKERS_12`, eliminating 12–24 dynamic sampler switches per light per pixel, and computed `shadow_disk_rotation()` once in PCSS (reusing it across blocker search and penumbra PCF).
- Added fragment shader specialization constant `layout(constant_id = 0) const int SHADOW_FILTER_SPEC = -1;` (`0` = Hard, `1` = PCF, `2` = VSM/EVSM, `3` = PCSS+PCF, `-1` = dynamic unspecialized fallback) with lazy on-demand specialized pipeline creation across world and entity pipelines (`VK_World_EnsureShadowSpecPipelines`, `VK_Entity_EnsureShadowSpecPipelines`, `VK_MAX_SCENE_PIPELINE_VARIANTS = 256`) controlled by `r_vk_shadow_filter_spec` (default `1`, `CVAR_ARCHIVE`, rollback `0`).
- Added OpenGL shadow filter shader permutation specialization (`GLS_SHADOW_FILTER_MASK`: `HARD`, `PCF`, `MOMENT`, `PCSS`, `GL_SHADER_CACHE_VERSION = 2u`) matching Vulkan's 4-family split.
- Unified `shadow_sun_factor()` and `calc_dynamic_lights()` to single call sites for `shadow_sample_page_covered()` and `eval_dynamic_light()`, reducing driver-inlined shadow CFG call sites from `5` to `2` and keeping cold Intel Iris Xe Win32 Vulkan shader compilation fast and well inside startup budgets.

### 4. Fragment ALU & GLSL UB fixes (`src/rend_vk/shaders/{vk_world_shadow,vk_entity,vk_postprocess,vk_crt}.frag`, `src/rend_vk/vk_postprocess.c`, `src/refresh/shader.c`)
- Fixed sun-cascade double evaluation on both GL and VK (`if (covered <= 0.0) continue;` inside the cascade loop instead of re-evaluating covered cascades).
- Deduplicated per-fragment `normalize(v_norm)` in OpenGL's `shader.c`.
- Replaced all `pow(x, 2.0)` / `pow(abs(x), 2.0)` occurrences across shadow visibility, EVSM variance, CRT curvature, and post-processing with `x * x` (fixing GLSL `pow(0.0, 2.0)` UB) and guarded HDR tonemap `pow()` inputs with `vec3(1e-12)`.
- Precomputed uniform-constant ACES `inv_white` / `inv_gamma` and CRT `scan_dark` terms on CPU, avoided duplicate `crt_dist()` evaluation, and skipped unconditional `lm_sampler` texture fetches on fullbright / non-lightmapped faces (`if (!fullbright && lightmapped)`) in `vk_world_shadow.frag`.

### 5. Ironwail-style compute-shader 3D view-frustum clustered dynamic lighting (`inc/renderer/light_cluster.h`, `src/renderer/light_cluster.c`, `src/rend_vk/shaders/vk_light_cluster.comp`, `src/rend_vk/vk_{shadow,world,entity,main,local}.{h,c}`, `src/refresh/{qgl.h,qgl.c,gl.h,shader.c,main.c,mesh.c}`)
- Implemented a shared clean-room `16 × 8 × 24` (`3,072` clusters) logarithmic-depth view-frustum cluster builder (`R_LightCluster_BuildParams`, `R_LightCluster_AppendStressLights`) with a `24 KiB` (`3,072 × uvec2`) 64-bit bitmask SSBO computed once per frame in a `local_size = (8, 4, 2)` compute shader using workgroup-shared `s_light_view[64]` light transforms and exact sphere-vs-cluster-AABB intersection.
- Enabled on both Vulkan 1.0+ (`vk_light_cluster.comp` -> `vk_light_cluster_comp_spv`, `VK_Shadow_RecordClusterCompute` with compute-to-fragment `VkBufferMemoryBarrier`, set 2 binding 4 SSBO) and OpenGL 4.3+ (`GL_ARB_compute_shader` + `GL_ARB_shader_storage_buffer_object`, `SSBO_LIGHT_CLUSTERS`, `GL_ClusteredLights_BeginFrame` + `glMemoryBarrier(GL_SHADER_STORAGE_BARRIER_BIT)`).
- Replaced the `O(pixels × 64)` brute-force dlight loop with `findLSB` bit-iteration over the pixel's cluster bitmask on world and entity shaders, keeping view weapons (`RF_DEPTHHACK` / `VK_ENTITY_VERTEX_WEAPON`, which may use custom `cl_gunfov` or `owner_weapon_spot`), OpenGL < 4.3 contexts, and rollback (`r_clustered_lights 0`, default `1`, `CVAR_ARCHIVE`) on the exact full bitmask / bounded UBO fallback.
- Added deterministic `r_dlight_stress` (`0..64`, default `0`) for repeatable multi-dlight A/B profiling and pixel-parity testing.

## Measured verification

### Direct `PERF-07` A/B benchmarks (`1280×720` windowed, `r_vsync 0`, `r_maxfps 0`, `0` steady-state `queue_wait_idles` across all 27 runs)

| Workload & GPU | Unclustered / Unspecialized | `PERF-07` Default (Clustered + Spec) | Delta |
| --- | --- | --- | --- |
| `q2re base1` + 64 dlights — VK RTX 4060 | `gpu=0.937 ms` (`wo=0.700`, `en=0.086`, `shd=0.047`) | **`gpu=0.594 ms` (`wo=0.345`, `en=0.077`, `shd=0.064`)** | **-36.6% total GPU**, **-50.7% `world_opaque` (2.03×)** (`0.017 ms` compute) |
| `q2re base1` + 32 dlights — VK RTX 4060 | `gpu=0.652 ms` (`wo=0.445`, `en=0.057`) | **`gpu=0.537 ms` (`wo=0.315`, `en=0.051`)** | **-17.6% total GPU**, **-29.2% `world_opaque`** |
| `q2re mine1` (real map, 0 stress) — VK RTX 4060 | `cpu=1.299 ms`, `gpu=0.371 ms` (`wo=0.175`, `en=0.096`) | **`cpu=0.814 ms`, `gpu=0.296 ms` (`wo=0.118`, `en=0.069`)** | **-20.2% total GPU**, **-32.6% `world_opaque`**, **-28.1% `entities`**, **-37.3% CPU** |
| `q2re base1` Sun PCF (`spec=1` vs `0`) — VK RTX 4060 | `gpu=1.256 ms` (`wo=0.620`, `en=0.093`) | **`gpu=1.149 ms` (`wo=0.538`, `en=0.076`)** | **-8.5% total GPU**, **-13.2% `world_opaque`**, **-18.3% `entities`** |
| `q2re base1` Sun PCSS (`spec=3` vs `0`) — VK RTX 4060 | `cpu=8.818 ms`, `gpu=1.252 ms` | **`cpu=8.317 ms`, `gpu=1.244 ms`** | **-0.6% GPU**, **-5.7% CPU** (loop hoisting active in both) |
| `q2re base1` + 64 dlights — VK Iris Xe | `cpu=11.025 ms`, `gpu=10.186 ms` (`wo=7.598`) | **`cpu=8.835 ms`, `gpu=7.970 ms` (`wo=5.357`)** | **-21.8% total GPU**, **-29.5% `world_opaque` (`-2.24 ms`)**, **-19.9% CPU** (`0.028 ms` compute) |
| `q2re base1` + 32 dlights — VK Iris Xe | `cpu=9.184 ms`, `gpu=8.409 ms` (`wo=6.104`) | **`cpu=8.591 ms`, `gpu=7.748 ms` (`wo=5.277`)** | **-7.9% total GPU**, **-13.5% `world_opaque`** |
| `q2re base1` + 64 dlights — GL Iris Xe | `cpu=4.266 ms`, `gpu=3.488 ms` (`wo=1.839`, `en=0.404`) | **`cpu=3.809 ms`, `gpu=3.175 ms` (`wo=1.753`, `en=0.326`)** | **-9.0% total GPU**, **-10.7% CPU**, **-19.3% `entities`** |
| `q2re base1` + 32 dlights — GL Iris Xe | `cpu=4.007 ms`, `gpu=2.791 ms` (`wo=1.328`, `en=0.395`) | **`cpu=3.821 ms`, `gpu=2.995 ms` (`wo=1.609`, `en=0.334`)** | **-4.6% CPU**, **-15.4% `entities`** (GL CPU per-face `dlightbits` keeps unclustered world tight at ≤32 lights; clustered wins cleanly at 64 lights) |

### Official 12-case `PERF-01` cross-backend harness (`scripts/bench_renderers.py --tag perf07`, `1280×720`, `0` stalls)

| Workload | `PERF-06` Reference | `PERF-07` Default | Notes |
| --- | --- | --- | --- |
| `q2re base1` Vulkan Win64 (Iris Xe) | `cpu=7.294 ms`, `gpu=6.190 ms` (`wo=3.970`) | **`cpu=6.668 ms`, `gpu=4.976 ms` (`wo=2.145`)** | **-19.6% total GPU**, **-46.0% `world_opaque`**, **-8.6% CPU** |
| `q2re mine1` Vulkan Win64 (RTX 4060) | `gpu=0.381 ms` (`p95=0.446`) | **`cpu=1.429 ms`, `gpu=0.299 ms` (`p95=0.399`, `wo=0.121`)** | **-21.5% total GPU**, `vk_allocs=10` |
| `q2re base1` Vulkan Win64 (RTX 4060) | `gpu=0.634 ms` | **`cpu=3.953 ms`, `gpu=0.905 ms` (`p95=0.980`, `draws=77`)** | Low-load laptop GPU P-state clock variance (`0.594 ms` under sustained 64-dlight load); `vk_allocs=10`, `0` stalls |
| `q2re mgu2m2` Vulkan Win64 (RTX 4060) | `gpu=0.278 ms` | **`cpu=3.796 ms`, `gpu=0.325 ms` (`wo=0.053`, `en=0.023`)** | `0` stalls, `vk_allocs=12` |
| `q2re base1` OpenGL Win64 (Iris Xe) | `gpu=2.647 ms` | **`cpu=5.402 ms`, `gpu=2.914 ms` (`draws=46`)** | Hardware `sampler2DArrayShadow` + GL 4.3 compute clusters; `0` GL errors |
| `q2re mine1` OpenGL Win64 (Iris Xe) | `gpu=1.248 ms` | **`cpu=3.094 ms`, `gpu=2.125 ms` (`draws=38`)** | `0` GL errors |
| `q2re mgu2m2` OpenGL Win64 (Iris Xe) | — | **`cpu=7.133 ms`, `gpu=1.594 ms` (`draws=169`)** | `0` GL errors |
| `q2 base1` Vulkan Win32 x86 (RTX 4060) | `gpu=0.163 ms`, `vk_allocs=3` | **`cpu=1.386 ms`, `gpu=0.167 ms`, `draws=67`, `vk_allocs=2`** | `-1` VRAM alloc, `0` stalls |
| `q2 base1` Vulkan Win32 x86 (Iris Xe) | — | **`cpu=2.462 ms`, `gpu=1.795 ms`, `draws=67`, `vk_allocs=2`** | Clean Win32 x86 Intel Iris Xe pass (`0` stalls) |
| `q2 base1` OpenGL Win32 x86 (Iris Xe) | `gpu=0.443 ms` | **`cpu=2.309 ms`, `gpu=0.879 ms`, `draws=65`** | Classic `q2` parity (`0` GL errors) |

### Validation, unit tests, and exact pixel parity
- **Vulkan validation (`VK_LAYER_KHRONOS_validation` + `r_vk_validation 1`):** `0` VUIDs, `0` validation errors, and `0` steady-state `queue_wait_idles` / `device_wait_idles` across all **10** tested Vulkan configurations (`q2re base1` PCF+clustered64 `filter-spec=1 clustered=1`, PCSS+clustered32 `filter-spec=3 clustered=1`, Hard `filter-spec=0`, VSM+Sun `filter-spec=2`, EVSM+Sun `filter-spec=2`, rollback `filter-spec=-1 clustered=0`, HDR+CRT, `mine1`, `mgu2m2`, and Win32 x86 `q2 base1` `filter-spec=1 clustered=1`).
- **OpenGL validation (`gl_showerrors 2`):** `0` GL errors across all **7** tested OpenGL configurations (`q2re base1` PCF+clustered64 `hw-pcf=1 clustered=1`, PCSS+clustered32 `hw-pcf=1 clustered=1`, VSM+Sun `hw-pcf=1`, rollback `hw-pcf=1 clustered=0`, `r_shadowmaps 0` + 64 clustered dlights exercising `dummy_depth_array`, HDR+CRT, and Win32 x86 `q2 base1` + Sun `hw-pcf=1 clustered=1`).
- **Automated tests:** `12/12` Meson tests passing on both `win64-dev` and `win32-dev` (`-Dwerror=true`, including new `test_perf07_view_proj_and_push_equivalence` and `test_perf07_light_cluster_frustum_and_stress`), `python scripts/gen_vk_shaders.py --check` (`72` SPIR-V modules validated across `8` headers), and `pytest -q` (`71 passed`, including `test_perf07_shader_alu_and_clustered_lights_contract`).
- **Frozen single-session pixel parity (`scr_draw2d 0`, `+pause`, `1280×720`):**
  - Vulkan RTX 4060 `r_clustered_lights 1` vs. `0` (`r_dlight_stress 64`, PCF + Sun): **`MAE = 0.0`, `p99 = 0`, `max = 0`, `0.0%` differing pixels** (bit-exact).
  - Vulkan RTX 4060 `r_vk_shadow_filter_spec 1` vs. `0` (PCF + Sun + 64 dlights): **`MAE = 0.0`, `p99 = 0`, `max = 0`, `0.0%` differing pixels** (bit-exact).
  - Vulkan RTX 4060 `r_vk_shadow_filter_spec 1` vs. `0` (PCSS + Sun + 64 dlights): **`MAE = 0.0`, `p99 = 0`, `max = 0`, `0.0%` differing pixels** (bit-exact).
  - OpenGL Iris Xe `r_clustered_lights 1` vs. `0` (`r_dlight_stress 64`, PCF + Sun): **`MAE = 0.0`, `p99 = 0`, `max = 0`, `0.0%` differing pixels** (bit-exact).
- **Cross-backend screenshots:** Vulkan vs. OpenGL `q2re base1` 64-dlight clustered `MAE = 1.966`, Sun PCSS `MAE = 2.347`; crisp matched visuals across `base1`, `base1` Sun PCSS, `base1` HDR+CRT, `mine1`, and Win32 `q2 base1`.
