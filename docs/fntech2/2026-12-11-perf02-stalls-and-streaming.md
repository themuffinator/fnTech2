# PERF-02 — Mid-frame GPU stalls, GL stale `dlightbits`, and persistent ring streaming

> **Date:** 2026-12-11
> **Host:** Windows 11 x64 (`13th Gen Intel Core i7-13700H`, `NVIDIA GeForce RTX 4060 Laptop GPU` + `Intel(R) Iris(R) Xe Graphics`)
> **Builds verified:** `meson/build/win64-dev` (`10/10` Meson tests) and `meson/build/win32-dev` (`-Dwerror=true`, `10/10` Meson tests)
> **Roadmap tasks closed:** `PERF-02`

## Summary of changes

### Vulkan (`src/rend_vk/`)
1. **Per-frame persistently mapped image staging ring (`vk_ui.c`, `vk_ui.h`, `vk_world.c`)**:
   - Replaced mid-frame `VK_UI_EndImmediate` (`vkQueueWaitIdle`) in `VK_World_UpdateLightmapStyles` and `VK_UI_UpdateRawPic` with a per-frame (`VK_MAX_FRAMES_IN_FLIGHT`) persistently mapped staging ring recorded in `VK_UI_RecordUploads(cmd)` before scene render passes.
   - Added zero-malloc row staging (`VK_UI_UpdateImageRGBASubRectRows`) and batched consecutive `VkBufferImageCopy` regions targeting the same `VkImage` into one pre-copy barrier, one multi-region `vkCmdCopyBufferToImage`, and one post-copy barrier.
   - Pre-indexed animated lightmap faces (`vk_world.animated_lm_faces`, `vk_world.dirty_lm_faces`) at map load so animated lightstyle frames scan only faces referencing non-zero lightstyles and upload only dirty face rects instead of a full-atlas union bounding box (cutting `q2re base1` per-frame `upload_bytes` from `11.0 MB` to `5.0 MB` and `q2 base1` to `283 KB`).
2. **Deferred frame-fenced shadow pool retirement (`vk_shadow.c`)**:
   - Eliminated mid-frame `vkDeviceWaitIdle` during shadow resolution-pool auto-shrink by retiring drained pools into a frame-fenced retirement queue reaped after `VK_MAX_FRAMES_IN_FLIGHT` frames, paired with per-frame `descriptor_generation` syncing on `frame_resources[current_frame].descriptor_set`.
3. **Zero-reallocation auto-exposure descriptors (`vk_postprocess.c`)**:
   - Pre-allocated paired `auto_exposure_descriptor_sets[2]` for ping-pong indices `0` and `1` and removed `frame->descriptor_hdr_auto_active = false`, stopping the 9-set per-frame descriptor destroy/reallocate storm.
4. **MD5 set-3 deduplication (`vk_entity.c`)**:
   - Cached bound MD5 SSBO buffer/offset/range per frame slot in `VK_Entity_UpdateMd5DescriptorSets` and tracked `md5_set_bound` per record pass to avoid redundant `vkUpdateDescriptorSets` and `vkCmdBindDescriptorSets(..., 3, ...)` calls.

### OpenGL (`src/refresh/`)
1. **Fixed stale `surf->dlightbits` (`tess.c`, `world.c`, `gl.h`)**:
   - Added `glr.world_dlightframe` and `glr.active_dlightframe`, guarded `dlightframe` wrap-around, normalized queued alpha faces in `GL_AddAlphaFace` onto `glr.world_dlightframe` (zeroing stale bits), and gated `GL_DrawFace` on `surf->dlightframe == glr.active_dlightframe`.
2. **Ironwail-style triple-buffered persistent coherent streaming rings (`qgl.h`, `qgl.c`, `gl.h`, `tess.c`, `shader.c`, `mesh.c`, `shadow.c`, `main.c`)**:
   - Loaded `GL_ARB_buffer_storage` (`qglBufferStorage`) and `GL_ARB_map_buffer_range` (`qglMapBufferRange`, `qglUnmapBuffer`) and queried `GL_UNIFORM_BUFFER_OFFSET_ALIGNMENT`.
   - Added 3-slot `glStreamRing_t` rings (`vertex_ring`, `index_ring`, `uniform_ring`) synchronized via one per-frame `qglFenceSync` / `qglClientWaitSync` fence with Tier-2 `GL_MAP_UNSYNCHRONIZED_BIT` fallback and `gl_persistent_buffers` (`1` default, `0` rollback) toggle.
   - Routed `GL_LockArrays`, `GL_DrawIndexed`, `UBO_UNIFORMS`, `UBO_DLIGHTS`, `UBO_SKELETON`, and `UBO_SHADOWS` through the rings.
3. **In-place raw cinematic texture updates (`draw.c`, `gl.h`)**:
   - Switched `GL_R_UpdateRawPic` to `qglTexSubImage2D` whenever dimensions match `gl_static.raw_pic_width/height`.

## Verification evidence

- **Vulkan Khronos validation (`VK_LAYER_KHRONOS_validation`, NVIDIA GeForce RTX 4060 Laptop GPU)**:
  - `q2re base1` (`1280x720`, `r_shadowmaps 1`, `vk_hdr 1`, `vk_hdr_auto_exposure 1`, 1,492 batched lightmap dirty-rect uploads/frame): `ExitCode=0`, **`0` VUIDs**, `queue_wait_idles=0`, `device_wait_idles=0`, `vk_allocs=0`.
- **OpenGL debug check (`gl_showerrors 2`, Intel Iris Xe Graphics)**:
  - `q2re base1` (`1280x720`, `gl_persistent_buffers 1`): `ExitCode=0`, **`0` GL errors**.
- **Measured performance deltas (`1280x720`, uncapped, `PERF-01` baseline vs. `PERF-02`)**:
  - `q2 base1` Vulkan (RTX 4060): CPU median **`3.04 ms` -> `0.96 ms`** (`3.17×` faster, p95 `4.28 ms -> 2.09 ms`), `qwi`: **`354 -> 0`**, GPU `0.17 ms`.
  - `q2 base1` Vulkan (Iris Xe): CPU median **`4.48 ms` -> `3.46 ms`** (p95 `6.92 ms -> 5.81 ms`), `qwi`: **`280 -> 0`**.
  - `q2re base1` Vulkan (RTX 4060, with animated lightmap pre-index + per-face dirty rects): CPU **`13.77 ms` -> `7.55–9.70 ms`** (`world` CPU `8.88 ms -> 3.57 ms`), `qwi`: **`87 -> 0`**, `upload_bytes`: **`11.0 MB -> 5.0 MB`**, `world_opaque` GPU `0.71–0.73 ms`.
  - `q2re mine1` Vulkan (RTX 4060): CPU **`3.83 ms` -> `2.02–2.61 ms`**, GPU **`0.74 ms` -> `0.66 ms`**.
  - `q2re base1` & `mgu2m2` OpenGL (Iris Xe): `gpu` median `2.81 ms -> 2.78 ms` (`base1`), `1.18 ms -> 1.03 ms` (`mgu2m2`).
- **Paired screenshot parity**: inspected engine captures `.tmp/perf02_val_batched/baseq2/screenshots/perf02_vk_base1.png` and `.tmp/perf02_gl_parity/baseq2/screenshots/quake000.png` with clean geometry, animated lightmaps, shadows, bloom, MD5 viewmodel, and HUD.
