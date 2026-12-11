# 2026-12-11 — Renderer spec fixes (`REND-05` code) and `PERF-01` baseline benchmark

Machine-readable companion:
[`2026-12-11-renderer-performance-baseline.json`](2026-12-11-renderer-performance-baseline.json).

## Summary

Resolved every code-level correctness and Vulkan 1.0 specification defect
cataloged in the [2026-12-11 renderer performance audit](2026-12-11-renderer-performance-audit.md)
(`REND-05`), implemented unified cross-backend OpenGL/Vulkan GPU+CPU telemetry
(`FNTECH2_PERF_JSON` via `r_perf_log`), fixed OpenGL profiling distortion bugs,
and ran the repeatable `scripts/bench_renderers.py` benchmark harness across
**NVIDIA GeForce RTX 4060 Laptop GPU** and **Intel(R) Iris(R) Xe Graphics** to
establish `PERF-01` baseline measurements and optimization budgets.

## `REND-05` correctness and Vulkan 1.0 spec fixes landed

1. **64-bit `mface_t::statebits`** (`inc/common/bsp.h`): widened from 32-bit
   `int` to `uint64_t`, restoring OpenGL `GLS_REFRACT_ENABLE` (`BIT_ULL(38)`).
2. **OpenGL shadow FBO draw-buffer guard** (`src/refresh/{gl.h,shader.c,shadow.c}`):
   added `glr.shadow_pass_active` so `shader_state_bits` never clobbers
   `gl_shadow.fbo`'s `GL_NONE` draw buffer when `GLS_BLOOM_GENERATE` transitions.
3. **OpenGL `RDF_NOWORLDMODEL` FBO/blur thrash & DoF stencil** (`src/refresh/{main.c,texture.c}`):
   excluded `RDF_NOWORLDMODEL` viewports from `postfx_enabled`, defaulted
   `r_dof_allow_stencil` to `1`, and prioritized `GL_DEPTH24_STENCIL8` /
   `GL_DEPTH32F_STENCIL8` ahead of depth-only formats so stencil outlines and
   planar shadows stay intact under default `r_dof 1`.
4. **Vulkan 1.0 128-byte shadow push constants** (`src/rend_vk/{vk_shadow.c,shaders/vk_shadow*}`):
   pre-multiplied `proj * view` on CPU (`view_proj[16]`), shrinking
   `vk_shadow_push_t` from 144 bytes to **80 bytes** with a `_Static_assert(<= 128)`.
5. **Vulkan in-flight synchronization & spec fixes**:
   - Synchronized `VK_R_EndRegistration` via `VK_WaitForSubmittedFrames` before freeing model/world GPU buffers.
   - Replaced the single shared flare occlusion `VkQueryPool` with per-frame `flare_query_pools[VK_MAX_FRAMES_IN_FLIGHT]` (`src/rend_vk/vk_entity.c`).
   - Added `VK_PIPELINE_STAGE_TRANSFER_BIT` to `submit_info.pWaitDstStageMask` and the scaled presentation blit barrier (`src/rend_vk/vk_main.c`).
   - Removed duplicate `VK_PostProcess_DestroySwapchainResources` calls right before `VK_DestroySwapchain`.
   - Enabled Vulkan liquid refraction under `linear_scene` when `linear_scene_copy_image` is available without requiring CRT (`src/rend_vk/vk_world.c`).
6. **Discrete GPU preference & `r_vk_device`** (`src/rend_vk/vk_main.c`):
   updated `VK_SelectPhysicalDevice` to rank `VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU`
   ahead of integrated/virtual/CPU GPUs (tie-broken by device-local VRAM) and
   added `r_vk_device` (index or substring selector) for reproducible multi-GPU testing.

## `PERF-01` baseline measurements (windowed `1280x720`, uncapped, defaults)

Collected via `python scripts/bench_renderers.py --tag baseline --warmup 20 --samples 80`:

| Profile | Map | Backend | GPU | CPU med (p95) | GPU med (p95) | CPU world / shadow | GPU world / post | Draws | `vkQueueWaitIdle` |
| --- | --- | --- | --- | ---: | ---: | ---: | ---: | ---: | ---: |
| `q2re` | `base1` | OpenGL | Intel Iris Xe | 5.99 ms (8.84) | 2.81 ms (2.96) | 0.83 / 2.02 ms | 1.57 / 0.17 ms | 61 | 0 |
| `q2re` | `base1` | Vulkan | NVIDIA RTX 4060 | **13.77 ms (17.80)** | 1.36 ms (1.64) | **8.88** / 2.64 ms | 0.72 / 0.06 ms | **5,376** | **87** |
| `q2re` | `base1` | Vulkan | Intel Iris Xe | **15.27 ms (21.34)** | **7.30 ms (7.80)** | **9.21** / 2.55 ms | **5.50** / 0.28 ms | **5,376** | **87** |
| `q2re` | `mine1` | OpenGL | Intel Iris Xe | 2.90 ms (4.87) | 1.63 ms (1.78) | 0.34 / 1.28 ms | 0.45 / 0.15 ms | 42 | 0 |
| `q2re` | `mine1` | Vulkan | NVIDIA RTX 4060 | 3.83 ms (5.54) | 0.74 ms (0.90) | 0.47 / 1.71 ms | 0.27 / 0.06 ms | **4,641** | 0 |
| `q2re` | `mine1` | Vulkan | Intel Iris Xe | 5.49 ms (7.50) | 3.98 ms (4.16) | 0.28 / 1.70 ms | 2.26 / 0.28 ms | **4,641** | 0 |
| `q2re` | `mgu2m2` | OpenGL | Intel Iris Xe | 3.91 ms (7.55) | 1.18 ms (1.42) | 1.32 / 0.22 ms | 0.28 / 0.21 ms | 176 | 0 |
| `q2re` | `mgu2m2` | Vulkan | NVIDIA RTX 4060 | 3.27 ms (5.98) | 0.55 ms (1.54) | 0.82 / 0.20 ms | 0.22 / 0.06 ms | **9,637** | 0 |
| `q2re` | `mgu2m2` | Vulkan | Intel Iris Xe | 5.14 ms (8.26) | 2.52 ms (2.88) | 0.97 / 0.25 ms | 1.52 / 0.27 ms | **9,636** | 0 |
| `q2` | `base1` | OpenGL | Intel Iris Xe | 0.70 ms (1.82) | 0.47 ms (0.58) | 0.22 / 0.04 ms | 0.18 / 0.15 ms | 68 | 0 |
| `q2` | `base1` | Vulkan | NVIDIA RTX 4060 | 3.04 ms (4.28) | 0.16 ms (0.19) | **2.24** / 0.04 ms | 0.05 / 0.05 ms | **2,952** | **354** |
| `q2` | `base1` | Vulkan | Intel Iris Xe | 4.48 ms (6.92) | 1.11 ms (1.30) | **3.11** / 0.06 ms | 0.55 / 0.26 ms | **2,952** | **280** |

## Declared target budgets (`PERF-02`–`PERF-07`)

- **Mid-frame GPU stalls**: `0` mid-frame `vkQueueWaitIdle` / `vkDeviceWaitIdle` calls during steady-state gameplay (`PERF-02`).
- **Vulkan world draw calls**: reduce `q2re base1` (`5,376`), `mine1` (`4,641`), `mgu2m2` (`9,637`), and `q2 base1` (`2,952`) by `>= 80%` via PVS/areabits/frustum culling, indexed geometry, and material sorting (`PERF-04`).
- **CPU frame time (`1280x720`, default settings)**: `<= 3.0 ms` median on `q2re base1`/`mine1`/`mgu2m2` and `<= 1.0 ms` on classic `q2 base1` across both OpenGL and Vulkan.
- **GPU frame time (`1280x720`, default settings)**: `<= 1.0 ms` on discrete RTX 4060 and `<= 3.0 ms` on integrated Intel Iris Xe on `q2re base1` (`PERF-04`–`PERF-07`).

## Verification

- **Builds**: `win64-dev` and `win32-dev` (`-Dwerror=true`) built cleanly; `scripts/gen_vk_shaders.py --check` passed (`49` embedded modules).
- **Automated tests**: `10/10` Win64 Meson, `10/10` Win32 Meson, `54/54` pytest.
- **Vulkan validation**: `VK_LAYER_KHRONOS_validation` on **NVIDIA GeForce RTX 4060 Laptop GPU** (`q2re mine1`, `r_shadowmaps 1`, `1280x720`) exited `0` with `0` VUIDs and wrote `slice2_nv_mine1.png`.
- **Limits**: Physical AMD GPU and Linux X11/Wayland driver breadth remain open under `REND-05`.
