# REND-03 & REND-04: True MSAA with GLSL Post-Processing, Vulkan MSAA Continuity, Unified Render Scaling & Supersampling

> **Development status:** This record verifies the closure of roadmap tasks
> `REND-03` (1.0 gate, GitHub `#25`) and `REND-04` (post-1.0, GitHub `#26`) on
> Windows x64 (`q2re`) and Windows x86 (`q2`). Full multi-vendor AMD/Linux
> driver breadth remains tracked in `REND-05` and `PLAT-01`.

- **Date:** 13 December 2026
- **Tasks closed:** `REND-03` (`#25`), `REND-04` (`#26`)
- **Platforms & architectures verified:** Windows 11 x64 (`meson/build/win64-dev/fntech2.exe`, `q2re`), Windows 11 x86 (`meson/build/win32-dev/fntech2.exe`, `-Dwerror=true`, classic `q2`)
- **GPU verified:** NVIDIA GeForce RTX 4060 Laptop GPU (OpenGL 4.6 debug context + `gl_showerrors 2`; Vulkan API `1.4.325` under `VK_LAYER_KHRONOS_validation`)

## Summary of implementation

### Shared math & sanitization (`inc/renderer/render_scale.h`)

- Added header-only shared math consumed identically by OpenGL and Vulkan:
  - `R_RESOLUTION_SCALE_MIN` (`0.1f`), `R_RESOLUTION_SCALE_MAX` (`2.0f`), and `R_RESOLUTION_SCALE_ADAPTIVE_MAX` (`1.0f`).
  - `R_ResolutionScale_Clamp()` / `R_ResolutionScale_ClampAdaptive()` with NaN/Inf guards.
  - `R_ResolutionScale_CalcExtent()` computing scaled/supersampled render targets with aspect-preserving clamping against hardware limits (`min(GL_MAX_TEXTURE_SIZE, GL_MAX_RENDERBUFFER_SIZE)` on OpenGL; `min(maxImageDimension2D, maxFramebufferWidth/Height)` on Vulkan).
  - `R_ResolutionScale_UseNearestUpscale()` enabling crisp nearest-neighbor upscaling strictly for sub-native rendering while keeping linear filtering for supersampling (`> 1.0`).
  - `R_Msaa_SanitizeSamples()` clamping and power-of-two sanitizing MSAA sample counts against device limits.
- Added unit test `test_rend03_rend04_msaa_and_render_scale()` in [`tests/renderer_tests.c`](../../tests/renderer_tests.c).

### REND-03: True MSAA with GLSL post-processing (`#25`) & Vulkan MSAA continuity

- **OpenGL (`src/refresh/qgl.h`, `qgl.c`, `gl.h`, `texture.c`, `main.c`, `tess.c`, `surf.c`):**
  - Loaded `glRenderbufferStorageMultisample` (GL 3.0 / ES 3.0) and `glTexImage2DMultisample` (GL 3.2 / `GL_ARB_texture_multisample`) alongside existing `glBlitFramebuffer`, and queried `GL_MAX_SAMPLES` / `GL_MAX_RENDERBUFFER_SIZE` at startup.
  - Added `FBO_SCENE_RESOLVE` (`FBO_COUNT = 17`) and lazily created multisampled renderbuffers (`msaa_color_rbo`, `msaa_bloom_rbo`, `msaa_depth_rbo`, `msaa_stencil_rbo`).
  - Updated `GL_InitFramebuffersWithFormat()` so `FBO_SCENE` renders into multisampled color, optional bloom MRT (`GL_COLOR_ATTACHMENT1`), and format-matched depth/stencil attachments when `r_multisamples >= 2` (with automatic power-of-two fallback on driver limits), while keeping the single-sample path strictly zero-overhead when `r_multisamples == 0`.
  - Added `GL_ResolveSceneFramebuffer(resolve_color, resolve_bloom, resolve_depth)` using scissor-safe `glBlitFramebuffer(..., GL_NEAREST)` to resolve color, bloom MRT, and depth into `TEXNUM_PP_SCENE` / `TEXNUM_PP_BLOOM` / `TEXNUM_PP_DEPTH` before DOF, bloom, auto-exposure, water refraction (`GL_UpdateRefractionTexture`), and Hi-Z depth pyramid builds (`GL_WorldMdi_BuildHiZ`).
- **Vulkan (`src/rend_vk/vk_main.c`, `vk_local.h`):**
  - Extracted `VK_DestroySceneDepthAndMsaaResources()` and `VK_CreateSceneDepthAndMsaaResources()` and decoupled `presentation_depth_image` whenever an offscreen scene target is active so swapchain presentation framebuffers never alias scene depth.
  - Fixed `VK_RecreateSceneTargets()` to rebuild scene depth, depth sample views / rim bloom depth descriptors, and MSAA color/depth attachments at the new `scene_extent` without recreating the swapchain.
  - Removed the forced single-sample fallback under DOF and resolution scaling (`scene_single_sample_active = false`), preserving continuous native `vkCreateRenderPass2` color + `VK_KHR_depth_stencil_resolve` MSAA across bloom, color correction, DOF, stencil outlines, liquid refraction, and resolution scaling (downscale and supersampling).

### REND-04: Unified render scaling, supersampling (`#26`), upscale filtering, Vulkan `renderArea` & GL GPU-timer adaptive scaling

- **Unified `gl_resolution_scale` & `r_resolutionscale_filter` (`src/refresh/main.c`, `src/rend_vk/vk_main.c`, `src/client/ui/q2pro.menu`, `src/client/ui_rmlui/rml_runtime.cpp`):**
  - Exposed archived `gl_resolution_scale` (`0.1`–`2.0`, default `1.0`) bidirectionally bridged with `r_resolutionscale` and `r_resolutionscale_fixedscale_{w,h}`, plus `r_resolutionscale_filter` (`0` linear, `1` nearest) across both renderers and in both Classic (`q2pro.menu`) and Modern RmlUi (`rml_runtime.cpp`) Video Setup menus.
  - Lifted scale ceiling to `2.0x` (4× supersampling) safely clamped to hardware limits.
  - Implemented crisp nearest vs. linear upscale filtering on OpenGL (`GL_DrawPostProcess` scoped `GL_NEAREST` on `base_tex` preserving linear sampling for bloom/DOF/auto-exposure) and Vulkan (`VK_BlitScaledSceneToPresentation` `VK_FILTER_NEAREST`/`VK_FILTER_LINEAR` and `VK_UI_CreateExternalImageTripleDescriptorEx` `sampler_nearest_clamp` in `VK_PostProcess`).
- **Vulkan scaled-scene `renderArea` & view-rect scaling (`src/rend_vk/vk_main.c`, `vk_entity.c`):**
  - Prevented `VK_UI_RecordScene` from executing inside scaled offscreen `linear_scene` framebuffers and ensured scaled-scene blit/post-process, CRT, and UI overlays always execute at full `swapchain.extent`.
  - Scaled `RDF_NOWORLDMODEL` entity view rects from swapchain pixels to `scene_extent` in `vk_entity.c`.
  - Synchronized `VK_UpdateResolutionScale` inside `VK_CreateSwapchain` so initial startup honors `+set gl_resolution_scale` immediately on frame 0.
- **OpenGL adaptive mode (`src/refresh/profile.c`, `src/refresh/main.c`, `src/refresh/texture.c`):**
  - Automatically enabled lightweight `PERF-01` `glQueryCounter` GPU frame timing when `r_resolutionscale == 2` and added `GL_ProfileGpuTimingSupported()` / `GL_ProfileGetLastGpuFrameTime()` (with sub-millisecond `Sys_Microseconds()` fallback when timer queries are unavailable).
  - Avoided redundant FBO/attachment thrashing on scale steps by preserving 1×1 exposure/luma targets when format is unchanged, skipping bloom mip reallocation when downscaled pyramid extents match, never tearing down blur shaders (UBO-driven), and excluding `RDF_NOWORLDMODEL` subviews from world resolution-scale state.

## Verification evidence

### Build & automated unit tests

- `meson compile -C meson/build/win64-dev fntech2 renderer_tests` — **PASS** (`0` warnings/errors).
- `meson compile -C meson/build/win32-dev fntech2 renderer_tests` (VS 2022 x86, `-Dwerror=true`) — **PASS** (`0` warnings/errors).
- `renderer_tests.exe` (including new `test_rend03_rend04_msaa_and_render_scale`) — **PASS** on both Windows x64 and Windows x86.
- `meson test -C meson/build/win64-dev` — `32 / 33` pass (all renderer, presets, RmlUi, profile, and core tests pass; 1 unrelated pre-existing failure in `q1_compat_tests:2765` from uncommitted working-tree changes outside this scope).

### Live paired OpenGL & Vulkan runtime matrix (`24 / 24` PASS)

Executed windowed at `1280×720` on `base1` (`q2re` on Win64; classic `q2` on Win32) with OpenGL debug (`gl_debug 1`, `gl_showerrors 2`) and Vulkan validation (`VK_INSTANCE_LAYERS=VK_LAYER_KHRONOS_validation`, `VK_LOADER_DEBUG=error`):

| Case | Renderer | Profile / Arch | Internal target | Output PNG | GL / VK errors |
| --- | --- | --- | --- | --- | ---: |
| `rend03_opengl_msaa0/2/4/8` (bloom + CC + DOF + stencil cel) | OpenGL | `q2re` / Win64 | `1280×720` (`0×/2×/4×/8×`) | `1280×720` | `0` |
| `rend03_vulkan_msaa0/2/4/8` (bloom + CC + DOF + stencil cel) | Vulkan | `q2re` / Win64 | `1280×720` (`1×/2×/4×/8×`) | `1280×720` | `0` VUIDs |
| `rend04_opengl_scale05_{linear,nearest}` | OpenGL | `q2re` / Win64 | `640×360` (`0.50×`) | `1280×720` | `0` |
| `rend04_vulkan_scale05_{linear,nearest}` | Vulkan | `q2re` / Win64 | `640×360` (`0.50×`) | `1280×720` | `0` VUIDs |
| `rend04_vulkan_blit_scale05_{linear,nearest}` (`vk_bloom 0`) | Vulkan | `q2re` / Win64 | `640×360` (`0.50×` blit) | `1280×720` | `0` VUIDs |
| `rend04_opengl_ssaa15_msaa4_dof` | OpenGL | `q2re` / Win64 | `1920×1080` (`1.50×`, `4×` MSAA) | `1280×720` | `0` |
| `rend04_vulkan_ssaa15_msaa4_dof` | Vulkan | `q2re` / Win64 | `1920×1080` (`1.50×`, `4×` MSAA) | `1280×720` | `0` VUIDs |
| `rend04_opengl_scale05_msaa4_dof_crt` | OpenGL | `q2re` / Win64 | `640×360` (`0.50×` nearest, `4×` MSAA, CRT) | `1280×720` | `0` |
| `rend04_vulkan_scale05_msaa4_dof_crt` | Vulkan | `q2re` / Win64 | `640×360` (`0.50×` nearest, `4×` MSAA, CRT) | `1280×720` | `0` VUIDs |
| `rend03_04_{opengl,vulkan}_dynamic_resize` (`1.0→0.5→1.5→1.0` w/ `4×` MSAA + DOF) | GL & VK | `q2re` / Win64 | Dynamic `1280→640→1920→1280` | `1280×720` | `0` |
| `rend04_{opengl,vulkan}_adaptive_gpu_timer` (`r_resolutionscale 2`) | GL & VK | `q2re` / Win64 | Adaptive GPU-timed (`gpu_ms.valid=true`) | `1280×720` | `0` |
| `win32_q2_{opengl,vulkan}_msaa4_ssaa15` | GL & VK | `q2` / Win32 x86 | `1920×1080` (`1.50×`, `4×` MSAA) | `1280×720` | `0` |

### Measured image differentiation (confirming real MSAA & nearest vs. linear filtering)

- OpenGL MSAA (`0×` vs `2×`/`4×`/`8×` under bloom + CC + DOF + stencil outlines): RMS `5.675` / `5.753` / `6.018` (`53.3%` / `55.5%` / `59.0%` pixels anti-aliased).
- Vulkan MSAA (`0×` vs `2×`/`4×`/`8×` under bloom + CC + DOF + stencil outlines): RMS `2.638` / `1.673` / `1.705` (`27.6%` / `23.8%` / `26.4%` pixels anti-aliased).
- Sub-native `0.5×` Linear vs. Nearest upscale:
  - OpenGL: RMS `5.746` (`83.16%` pixels differ).
  - Vulkan post-process path: RMS `3.908` (`83.33%` pixels differ).
  - Vulkan native blit path: RMS `3.928` (`82.87%` pixels differ).
