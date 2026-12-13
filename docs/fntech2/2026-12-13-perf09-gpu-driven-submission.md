# 2026-12-13 — PERF-09 GPU-Driven Submission: Entity Sorting, GPU Instancing, Bindless MDI & Compute Culling

> **Development status:** This record captures measured Windows x64 and x86 verification for `PERF-09` against the `0.1.0` development tree. See [`COMPATIBILITY.md`](COMPATIBILITY.md) for overall profile status.

## Summary

`PERF-09` introduces Ironwail-style GPU-driven submission across both OpenGL and Vulkan while preserving automatic Tier 2/1 fallback to `PERF-04` indexed material-sorted batches on older or integrated hardware:

1. **Entity Sorting, `O(B)` Coalescing, GPU Instancing & Shader Shading Parity:**
   - **OpenGL (`src/refresh/main.c`, `mesh.c`, `tess.c`, `shader.c`):** Added opaque entity sorting (`r_entity_sort 1`) by `(model, skin, flags)`, GPU-instanced MD2/MD3 alias runs (`r_gl_instancing 1`) and GPU-instanced particles via `SSBO_INSTANCE_DATA`, and folded `gl_dotshading` / `RF_ITEM_COLORIZE` into GPU shaders.
   - **Vulkan (`src/rend_vk/vk_entity.c`, `vk_entity_gpu_md2.vert`, `vk_entity_gpu_md5.vert`):** Added opaque entity sorting (`r_entity_sort 1`), replaced `O(B^2)` bmodel batch coalescing in `VK_Entity_CoalesceGpuBmodelBatches` with an `O(B)` 2048-slot hash table, collapsed redundant 12-pass scans in `VK_Entity_RecordPhase` into a single-pass `O(B)` bucket classifier, and folded `gl_dotshading` (`VK_ENTITY_VERTEX_DOTSHADING`) & `RF_ITEM_COLORIZE` into GPU MD2/MD5 vertex shaders.
2. **Bindless Textures & Multi-Draw Indirect (`r_vk_mdi`, `r_gl_mdi`):**
   - **OpenGL (`src/refresh/surf.c`, `world.c`, `shader.c`, `qgl.h`, `qgl.c`, `gl.h`):** Built unified static world mega-VBO/IBO + material SSBOs using `GL_ARB_bindless_texture` and `glMultiDrawElementsIndirect` / GL 4.6 `glMultiDrawElementsIndirectCount`, with triple-buffered indirect/count/PVS/uniform SSBOs (`mdi_cmd_buf[3]`, `mdi_count_buf[3]`, `mdi_pvs_ssbo[3]`, `mdi_uniform_ssbo[3]`) on non-conflicting SSBO bindings (`0, 1, 4, 5, 7`). Defaults to `r_gl_mdi -1` (auto: enabled on Tier 3 discrete GPUs `R_TIER_GPU_DRIVEN && R_GPU_CLASS_DISCRETE`, skipped on iGPUs where bindless/compute barriers add driver overhead; `1` forces on any GL 4.6 bindless GPU with lazy on-demand build; `0` disables).
   - **Vulkan (`src/rend_vk/vk_world.c`, `vk_ui.c`, `vk_world_mdi.vert`, `vk_world_shadow.frag`):** Added descriptor-indexed bindless texture tables (`2048` diffuse + `2048` glow `COMBINED_IMAGE_SAMPLER` with `PARTIALLY_BOUND`) and `vkCmdDrawIndexedIndirectCountKHR` (`r_vk_mdi 1`, rollback `0`) with automatic Tier 2 classic indexed fallback on non-descriptor-indexing or non-Tier-3 adapters.
3. **Compute Frustum / Backface & Hi-Z Occlusion Culling (`r_gpu_cull 0|1|2`):**
   - **OpenGL (`src/refresh/surf.c`, `texture.c`):** Added compact PVS-visible surface ID upload + compute frustum/backface compaction via `atomicAdd` (`r_gpu_cull 1`) and Hi-Z occlusion pyramid generation from resolved `TEXNUM_PP_DEPTH` (`r_gpu_cull 2`, `0` = CPU-fed MDI). Fixed a pre-existing bug in `src/refresh/texture.c` where `GL_InitFramebuffersWithFormat(dof_active=true)` attached `TEXNUM_PP_DEPTH` to `GL_DEPTH_STENCIL_ATTACHMENT` and immediately detached `GL_DEPTH_ATTACHMENT`/`GL_STENCIL_ATTACHMENT` on the next two lines, leaving `FBO_SCENE` depthless.
   - **Vulkan (`src/rend_vk/shaders/vk_world_cull.comp`, `vk_world.c`):** Implemented compute frustum/backface (`r_gpu_cull 1`) and Hi-Z (`r_gpu_cull 2`) culling writing compacted indirect commands and draw counts consumed by `vkCmdDrawIndexedIndirectCountKHR` (`0` = CPU-fed MDI).

## Verification Evidence (13-Case Live Matrix + Final `PERF-01` Benchmarks)

All 13 live `PERF-09` matrix configurations (`1280x720` windowed, `+set vid_fullscreen 0`) exited `0` with **`0` GL errors** (`gl_showerrors 2`) and **`0` Vulkan validation VUIDs** (`VK_LAYER_KHRONOS_validation`, `error,warn`):

| Backend / Scene | Rollback Draws | GPU-Driven Draws | Draw Reduction | Parity MAE (`r_gpu_cull 0 / 1 / 2`) | Notes / Timings |
| --- | ---: | ---: | ---: | --- | --- |
| OpenGL `q2re base1` (`r_gl_mdi 1`, Iris Xe) | `43` | `9` | **-79.1%** | `0.57 / 0.49 / 1.19` | `0` GL errors; Hi-Z `MAE = 1.19` after `texture.c` FBO depth fix |
| OpenGL `q2re mgu2m2` (`r_gl_mdi 1`, Iris Xe) | `169` | `77` | **-54.4%** | `— / 0.35 / 0.33` | `0` GL errors; auto-off `r_gl_mdi -1` on iGPU keeps `cpu = 1.68 ms` (-45%) / `gpu = 1.25 ms` (-11%) with `r_gl_instancing 1 + r_entity_sort 1` |
| Vulkan `q2re base1` (RTX 4060) | `82` (`83`) | `48` (`49`) | **-41.5%** (`-41.0%`) | `0.58 / 0.54 / 0.65` | `0` VUIDs; final `PERF-01` CPU `3.43 -> 1.79 ms` (-47.8%), GPU `0.52 -> 0.49 ms` |
| Vulkan `q2re mgu2m2` (RTX 4060) | `611` | `545` (`544`) | **-10.8%** (`-11.0%`) | `— / 0.026 / —` | `0` VUIDs; A/B CPU `3.64 -> 2.84 ms` (-22.0%), GPU `0.50 -> 0.36 ms` (-28.0%), `qwi 2 -> 0` |
| Vulkan `q2 base1` Win32 (RTX 4060) | `74` | `43` | **-41.9%** | Verified | `0` VUIDs; final `PERF-01` CPU `0.532 -> 0.449 ms` (-15.6%) |
| Vulkan `q2re base1`/`mgu2m2` (Iris Xe) | `80` / `611` | `80` / `611` | Automatic Tier 2 fallback | Verified | `0` VUIDs, `qwi = 0` |

- **Automated & Shader Verification:** `20 / 20` Win64 & `20 / 20` Win32 Meson unit tests (`-Dwerror=true`), `91 / 91` `pytest`, and `79` SPIR-V modules validated (`python scripts/gen_vk_shaders.py --check`).

## Rollback & Fallbacks

- `r_entity_sort 0`: disables opaque entity sorting on OpenGL and Vulkan.
- `r_gl_instancing 0`: disables OpenGL alias/particle GPU instancing.
- `r_gl_mdi 0` / `r_vk_mdi 0`: exact `PERF-04` indexed material-sorted world batch fallback (`r_gl_mdi -1` automatically selects discrete Tier 3 GPUs).
- `r_gpu_cull 0`: CPU-fed MDI submission with zero compute culling (`1` = frustum+backface compute cull, `2` = Hi-Z occlusion pyramid).
