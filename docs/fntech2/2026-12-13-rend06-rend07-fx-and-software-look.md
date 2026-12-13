# REND-06 & REND-07: Optional Combat/Atmospheric FX Suite, 1997 Software-Look GPU Pipeline, `gl_zfix`, & OpenGL ES 3.0 / `llvmpipe` Qualification

> **Development status:** This record verifies the closure of post-1.0 roadmap
> tasks `REND-06` and `REND-07` across Windows x64 (`q2re`, `q1`), Windows x86
> (`q2`, `-Dwerror=true`), and Linux x64 Mesa `llvmpipe` (OpenGL 4.5 + OpenGL ES
> 3.2 via `gl_profile es3.0`). Physical AMD GPU and native Linux hardware driver
> breadth remain tracked in `REND-05` and `PLAT-01`.

- **Date:** 13 December 2026
- **Tasks closed:** `REND-06`, `REND-07`
- **Platforms & architectures verified:**
  - Windows 11 x64 (`meson/build/win64-dev/fntech2.exe`, `q2re` & `q1`)
  - Windows 11 x86 (`meson/build/win32-dev/fntech2.exe`, `-Dwerror=true`, classic `q2`)
  - WSL2 Ubuntu Linux x64 (`fntech2`, `-Drmlui=disabled`, `q1` on Mesa 25.2.8 `llvmpipe` LLVM 20.1.2 under `Xvfb`)
- **GPUs / drivers verified:**
  - NVIDIA GeForce RTX 4060 Laptop GPU (OpenGL 4.6 debug + WGL OpenGL ES 3.0; Vulkan API `1.4.325` under `VK_LAYER_KHRONOS_validation`)
  - Mesa 25.2.8 `llvmpipe (LLVM 20.1.2, 256 bits)` CPU software-GL (OpenGL 4.5 Compatibility Profile + OpenGL ES 3.2 via `gl_profile es3.0`)

## Summary of implementation

### REND-06: Optional atmospheric & combat visual FX suite (dual OpenGL / Vulkan)

All features are strictly opt-in and incur zero runtime cost when disabled in the *Vanilla / Purist*, *Software (1997)*, *Low Power*, and *Competitive* presets.

1. **Lit BSP-Clipped World Decals (`r_decals`, `r_decal_max`, `r_decal_time`):**
   - Added clean-room Sutherland-Hodgman BSP brush-face polygon clipper and bounded circular ring buffer in [`inc/renderer/decals.h`](../../inc/renderer/decals.h) and [`src/renderer/decals.c`](../../src/renderer/decals.c), clipping decals strictly to convex BSP brush faces (zero wall-corner overhang, backface and off-plane rejection) with a zero-retail-asset `256×128` 5-tile procedural RGBA decal atlas (`bullet`, `scorch`, `blaster`, `rail`, `blood`).
   - Wired combat impact emission in [`src/client/tent.c`](../../src/client/tent.c) (`q2`/`q2re`/`kmq2`) and [`src/q1/q1_cl_parse.c`](../../src/q1/q1_cl_parse.c) (`q1`/`q1re`).
   - Rendered lit decals shaded by underlying face lightmaps, clustered dynamic lights, and shadowmaps with hardware depth bias (zero Z-fighting) across both OpenGL (`GL_DrawDecals` in [`src/refresh/tess.c`](../../src/refresh/tess.c)) and Vulkan (`VK_World_RecordDecals` in [`src/rend_vk/vk_world.c`](../../src/rend_vk/vk_world.c)).
2. **Tiered Procedural GPU Particle FX (`r_particles_style`: `classic` | `soft` | `enhanced`):**
   - Added zero-retail-asset procedural particle generator (`classic` crisp square, `soft` radial anti-aliased disc, and `enhanced` `256×64` 4-tile atlas: `ember`, `smoke`, `spark`, `bubble`) and deterministic cross-renderer classifier (`R_Particle_ClassifyEnhanced`) in [`inc/renderer/fx_atlas.h`](../../inc/renderer/fx_atlas.h) and [`src/renderer/fx_atlas.c`](../../src/renderer/fx_atlas.c).
   - Wired across OpenGL ([`src/refresh/texture.c`](../../src/refresh/texture.c), [`src/refresh/tess.c`](../../src/refresh/tess.c)) and Vulkan ([`src/rend_vk/vk_entity.c`](../../src/rend_vk/vk_entity.c)), including velocity-stretched directional spark quads and soft smoke plumes.
3. **Single-Pass Analytical Underwater Caustics (`r_caustics`):**
   - Tagged submerged BSP faces (`DSURF_UNDERWATER` in [`inc/common/bsp.h`](../../inc/common/bsp.h)) at map load across OpenGL ([`src/refresh/surf.c`](../../src/refresh/surf.c)) and Vulkan ([`src/rend_vk/vk_world.c`](../../src/rend_vk/vk_world.c)).
   - Added single-pass dual-layer analytical chromatic caustics with normal-up weighting and distance attenuation directly in world/entity fragment shaders ([`src/refresh/shader.c`](../../src/refresh/shader.c), [`src/rend_vk/shaders/vk_world_shadow.frag`](../../src/rend_vk/shaders/vk_world_shadow.frag), [`src/rend_vk/shaders/vk_entity.frag`](../../src/rend_vk/shaders/vk_entity.frag)) with zero extra geometry passes.
4. **Single-Bounce Planar Reflections (`func_reflect` / `r_reflectivewater` / `r_reflectivewater_scale`):**
   - Added shared reflection matrix and Lengyel oblique near-plane clipping projection helpers (`R_PlanarReflect_BuildMatrix`, `R_PlanarReflect_ObliqueProjectionGL`, `R_PlanarReflect_ObliqueProjectionVK`) in [`inc/renderer/planar_reflect.h`](../../inc/renderer/planar_reflect.h).
   - Implemented strict 1-plane, resolution-scaled single-bounce reflection passes with Fresnel water blending and `DSURF_REFLECT` mirror support across OpenGL (`GL_RenderPlanarReflection` in [`src/refresh/main.c`](../../src/refresh/main.c), `FBO_REFLECT` / `TEXNUM_PP_REFLECT` in [`src/refresh/texture.c`](../../src/refresh/texture.c)) and Vulkan (`VK_EnsureReflectResources` in [`src/rend_vk/vk_main.c`](../../src/rend_vk/vk_main.c), `VK_World_RecordReflectionOpaque` in [`src/rend_vk/vk_world.c`](../../src/rend_vk/vk_world.c), `reflect_sampler` in `vk_world_shadow.frag`).
5. **Classic-`q2` Dynamic-Light Shadowmaps (`r_shadowmaps_classic_dlights`):**
   - Extended the shared shadow frontend ([`inc/renderer/shadow_frontend.h`](../../inc/renderer/shadow_frontend.h), [`src/renderer/shadow_frontend.c`](../../src/renderer/shadow_frontend.c)) so bright classic-`q2` `DL_SHADOW_NONE` dynamic lights (`radius >= 96`, `lum >= 0.08`) are opt-in promoted to GPU cubemap shadow casters through fnTech2's existing shadowmap pipeline with quantized spatial stability keys and zero CPU silhouette extraction.

### REND-07: Authentic 1997 Software-Look GPU pipeline, `gl_zfix`, & OpenGL ES 3.0 / `llvmpipe` fallback

1. **Cross-Profile `Software (1997)` Pipeline Parity:**
   - Added nearest-sampled lightmap toggle (`r_lightmap_nearest`) across OpenGL (`LM_UploadBlock` + bindless-safe `GL_UpdateLightmapFilter` with `lm_nearest_sampler` in [`src/refresh/surf.c`](../../src/refresh/surf.c)) and Vulkan (`VK_UI_SetImageFilterOverride` in [`src/rend_vk/vk_ui.c`](../../src/rend_vk/vk_ui.c) and [`src/rend_vk/vk_world.c`](../../src/rend_vk/vk_world.c)).
   - Archived and exposed unfiltered 2D pics/chars (`gl_bilerp_pics`, `gl_bilerp_chars`) alongside `r_lightmap_nearest` and all `REND-06` controls in both Classic (`src/client/ui/q2pro.menu`) and Modern RmlUi (`src/client/ui_rmlui/rml_runtime.cpp`) menus, and updated [`src/client/presets.c`](../../src/client/presets.c) and [`tests/presets_tests.c`](../../tests/presets_tests.c).
2. **`gl_zfix` Coplanar Z-Fighting Mitigation & Non-Cheat Clamped `gl_znear`:**
   - Added `R_ZNEAR_MIN` (`0.5f`), `R_ZNEAR_MAX` (`8.0f`), `R_ZNEAR_DEFAULT` (`2.0f`), and `R_ClampZNear()` in [`inc/renderer/render_scale.h`](../../inc/renderer/render_scale.h), lifting `gl_znear` from `CVAR_CHEAT` to `CVAR_ARCHIVE` across OpenGL and Vulkan.
   - Implemented opt-in hardware depth-bias Z-fighting mitigation (`gl_zfix`) for inline brush models and translucent world faces across OpenGL (`GL_POLYGON_OFFSET_FILL` in [`src/refresh/world.c`](../../src/refresh/world.c), [`src/refresh/tess.c`](../../src/refresh/tess.c)) and Vulkan (`VK_DYNAMIC_STATE_DEPTH_BIAS` in [`src/rend_vk/vk_world.c`](../../src/rend_vk/vk_world.c), [`src/rend_vk/vk_entity.c`](../../src/rend_vk/vk_entity.c)).
3. **OpenGL ES 3.0 Shader Hardening & CPU Software-GL (`llvmpipe`) Qualification:**
   - Fixed real GLSL ES 3.00 shader defects surfaced during `gl_profile es3.0` testing in [`src/refresh/shader.c`](../../src/refresh/shader.c): explicit `precision highp` declarations for `float`, `int`, `sampler2D`, `sampler2DArray`, `sampler2DArrayShadow`, `sampler3D`, `samplerCube`, `sampler2DShadow`, and `samplerCubeShadow`, plus floating-point `#define DLIGHT_CUTOFF 64.0` (eliminating `C7573` and `C7011` compilation failures).
   - Fixed a Vulkan texture batch upload ordering bug in [`src/rend_vk/vk_ui.c`](../../src/rend_vk/vk_ui.c) (flushing pending batched `UNDEFINED -> SHADER_READ_ONLY_OPTIMAL` uploads before any immediate texture update on the same image, eliminating `VUID-vkCmdDraw-None-09600` on `q1` inline bmodels).

## Verification evidence

### Build & automated unit tests

- `meson compile -C meson/build/win64-dev fntech2 renderer_tests presets_tests` — **PASS** (`0` warnings/errors).
- `meson compile -C meson/build/win32-dev fntech2 renderer_tests presets_tests` (VS 2022 x86, `-Dwerror=true`) — **PASS** (`0` warnings/errors).
- `renderer_tests.exe` (including new `test_rend06_rend07_decals_particles_reflect_shadows_znear`) — **PASS** on Windows x64 and Windows x86.
- `presets_tests.exe` — **PASS** on Windows x64 and Windows x86.
- `python -m pytest -q` — **`122 passed`** (including `roadmap_contract_tests.py`, `generate_docs_tests.py`, `renderer_spec_telemetry_tests.py`).
- WSL2 Ubuntu Linux x64 (`meson setup ... -Drmlui=disabled -Dlauncher=disabled -Dtests=false`, GCC 13.3.0) — **PASS** (`fntech2` linked cleanly).

### Live windowed verification matrix (`21 / 21` PASS: 19 Windows GL/VK/ES3 + 2 Linux `llvmpipe`)

| Case | Renderer / Profile | Platform / Arch | Output PNG | GL / VK errors |
| --- | --- | --- | --- | ---: |
| `rend06_fx_off_{opengl,vulkan}` | GL & VK / `q2re` `base1` | Win64 x64 | `1280×720` | `0` |
| `rend06_decals_particles_{opengl,vulkan}` (decals + enhanced particles + caustics + reflective water) | GL & VK / `q2re` `base1` | Win64 x64 | `1280×720` | `0` |
| `rend06_caustics_reflect_q1_{opengl,vulkan}` | GL & VK / `q1` `e1m1` | Win64 x64 | `1280×720` | `0` |
| `rend07_software1997_q2re_{opengl,vulkan}` (`Software (1997)` + `r_lightmap_nearest 1`) | GL & VK / `q2re` `base1` | Win64 x64 | `1280×720` | `0` |
| `rend07_software1997_q1_{opengl,vulkan}` (`Software (1997)` + `r_lightmap_nearest 1`) | GL & VK / `q1` `start` | Win64 x64 | `1280×720` | `0` |
| `rend07_zfix_{off,on}_bunk1_{opengl,vulkan}` (`gl_zfix 0/1`, non-cheat `gl_znear 1.0/0.5`) | GL & VK / `q2re` `bunk1` | Win64 x64 | `1280×720` | `0` |
| `rend07_wgl_es30_q2re` (`gl_profile es3.0` + decals + caustics + bloom) | WGL ES 3.0 / `q2re` `base1` | Win64 x64 | `1280×720` | `0` |
| `rend06_classic_q2_dlight_shadows_{opengl,vulkan}` (`r_shadowmaps_classic_dlights 1` + full REND-06 FX) | GL & VK / classic `q2` `base1` | Win32 x86 | `1280×720` | `0` |
| `rend07_software1997_q2_win32_{opengl,vulkan}` (`Software (1997)` + `r_lightmap_nearest 1`) | GL & VK / classic `q2` `base1` | Win32 x86 | `1280×720` | `0` |
| `wsl_llvmpipe_core` (Mesa 25.2.8 `llvmpipe` LLVM 20.1.2, OpenGL 4.5, `com_headless 2`) | CPU GL / `q1` `start` | Linux x64 (WSL2) | `640×360` | `0` |
| `wsl_llvmpipe_es3.0` (Mesa 25.2.8 `llvmpipe` LLVM 20.1.2, OpenGL ES 3.2 via `gl_profile es3.0`) | CPU GLES / `q1` `start` | Linux x64 (WSL2) | `640×360` | `0` |

### `PERF-01` disabled-vs-enabled overhead verification (`q2re` `base1`, `1280×720`, RTX 4060)

| Mode | Renderer | GPU frame (ms) | CPU frame (ms) | Notes |
| --- | --- | ---: | ---: | --- |
| All REND-06 FX disabled | OpenGL | `0.542` | `2.799` | `transparent = 0.002 ms`, `effects = 0.001 ms`, `sync_wait = 0.0 ms` |
| All REND-06 FX enabled (decals + enhanced particles + caustics + `0.5×` reflective water) | OpenGL | `0.548` | `2.137` | `+0.006 ms` GPU delta, `0` sync stalls |
| All REND-06 FX disabled | Vulkan | `0.497` | `1.378` | `world_opaque = 0.257 ms`, `scene = 0.321 ms` |
| All REND-06 FX enabled (decals + enhanced particles + caustics + `0.5×` reflective water) | Vulkan | `0.721` | `3.093` | `+0.224 ms` GPU delta (includes half-res reflection pass + decals + caustics) |
