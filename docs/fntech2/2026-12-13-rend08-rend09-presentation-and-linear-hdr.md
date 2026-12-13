# REND-08 & REND-09: Modern Presentation & Visibility Suite, True Scene-Referred Linear HDR Pipeline, & OS HDR Output

> **Development status:** This record verifies the closure of post-1.0 roadmap
> tasks `REND-08` and `REND-09` across Windows x64 (`q2re`, `q1`) and Windows
> x86 (classic `q2`, `-Dwerror=true`) on both OpenGL and Vulkan. Physical HDR
> display panel sign-off (active Windows HDR10/scRGB monitor) is recorded
> transparently alongside verified `VK_EXT_swapchain_colorspace` /
> `VK_EXT_hdr_metadata` device probing, graceful SDR fallback on an SDR desktop,
> ST 2084 / scRGB / Rec. 2020 shader & C unit tests, and paired calibration &
> linear `.pfm` captures. Physical AMD GPU and native Linux hardware driver
> breadth remain tracked in `REND-05` and `PLAT-01`.

- **Date:** 13 December 2026
- **Tasks closed:** `REND-08`, `REND-09`
- **Platforms & architectures verified:**
  - Windows 11 x64 (`meson/build/win64-dev/fntech2.exe`, `q2re` & `q1`)
  - Windows 11 x86 (`meson/build/win32-dev/fntech2.exe`, VS 2022 x86 `-Dwerror=true`, classic `q2`)
- **GPU / drivers verified:**
  - NVIDIA GeForce RTX 4060 Laptop GPU (OpenGL 4.6 debug + Vulkan API `1.4.325` under `VK_LAYER_KHRONOS_validation`; `colorspace_ext=1`, `hdr_meta_ext=1`, laptop panel in SDR desktop mode)

## Summary of implementation

### REND-09: True scene-referred linear HDR pipeline & modern color/gamma management

All linear HDR, tone-mapping, exposure-guard, dithering, and HDR output paths are strictly opt-in via `r_colorPipeline` (`legacy` | `linear`) and `r_hdrDisplay`, keeping *Vanilla / Purist*, *Software (1997)*, *Retro*, *Low Power*, and *Competitive* presets on the exact `legacy` display-referred path with zero overhead.

1. **Shared Linear HDR & Display Output Math ([`inc/renderer/hdr_output.h`](../../inc/renderer/hdr_output.h)):**
   - Implemented header-only `r_color_pipeline_t` (`R_COLOR_PIPELINE_LEGACY` / `R_COLOR_PIPELINE_LINEAR`), `r_hdr_output_mode_t` (`SDR`, `SCRGB`, `HDR10_PQ`), SMPTE ST 2084 `R_Hdr_NitsToPQ` / `R_Hdr_PQToNits`, Rec. 709 → Rec. 2020 matrix `R_Hdr_Rec709ToRec2020`, shoulder peak-nit compression `R_Hdr_CompressPeakNits`, unified SDR/scRGB/HDR10 display encoder `R_Hdr_EncodeDisplaySignal`, 1-LSB triangular PDF dither `R_Hdr_TriangularDitherOffset`, exposure discontinuity detector `r_exposure_guard_t` / `R_ExposureGuard_ShouldSnap` (map load, >256u teleport, and domain switch), and diagnostic linear `.pfm` writer `R_Hdr_WritePFM`.
2. **Typed sRGB Texture Uploads, Linear CPU Mipgen, & Native HDR Lightmaps:**
   - OpenGL ([`src/refresh/texture.c`](../../src/refresh/texture.c), [`src/refresh/images.c`](../../src/refresh/images.c), [`src/refresh/surf.c`](../../src/refresh/surf.c), [`src/refresh/shader.c`](../../src/refresh/shader.c)) and Vulkan ([`src/rend_vk/vk_ui.c`](../../src/rend_vk/vk_ui.c), [`src/rend_vk/vk_world.c`](../../src/rend_vk/vk_world.c), [`src/rend_vk/shaders/vk_world_shadow.frag`](../../src/rend_vk/shaders/vk_world_shadow.frag), [`src/rend_vk/shaders/vk_entity.frag`](../../src/rend_vk/shaders/vk_entity.frag)): wired `IF_SRGB` to hardware `GL_SRGB8_ALPHA8` / `GL_COMPRESSED_SRGB_*` / `VK_FORMAT_R8G8B8A8_SRGB` / `VK_FORMAT_BC*_SRGB_BLOCK` with linear-space CPU mipmap generation (`IMG_MipMapSrgb` / `VK_UI_BoxDownsampleSrgbRGBA`) while preserving linear UNORM for non-color maps.
   - Decoded classic 8-bit lightmaps via exact piecewise IEC 61966-2-1 (`decode_lm_linear`) in `linear` mode while keeping native FP16 HDR Q1 `.lit2` / BSPX `LIGHTING_E5BGR9` lightmaps (`lm.is_hdr` / `vk_world.lightmap_is_hdr`) untouched.
   - Fixed Vulkan raw-image re-registration format checks (`VK_UI_RegisterRawImage` comparing against `VK_UI_UseSrgbFormat(type, flags)`) so Q1 raw sRGB textures never thrash cached `VkDescriptorSet`s (`70 -> 0` VUIDs on `q1`).
3. **Float Scene FBO, Exact IEC 61966-2-1 Transfers, Linear Auto-Exposure, Dithering, & Calibration:**
   - Allocated `GL_RGBA16F` (with `GL_R11F_G11F_B10F` fallback) scene targets in OpenGL and linear `R16G16B16A16_SFLOAT` scene targets in Vulkan; skipped double-linearization in bloom prefilter, luma downsample, and postprocess when `r_colorPipeline linear` is active; applied `R_ExposureGuard_ShouldSnap` on map loads, teleports, and domain switches; added 1-LSB triangular PDF output dithering (`r_outputDither`), opt-in `r_gamma_ui`, interactive **HDR Calibration Screen** modes (`r_hdrOutputCalibration 1|2`, with GL/VK Y-axis parity verified to `0.00/255` on Mode 1), diagnostic linear float export (`screenshotpfm`), and truthful `gfxinfo` status lines.
4. **OS HDR Display Output (`r_outputBackend`, `r_hdrDisplay`, `r_hdrPaperWhite`, `r_hdrMaxNits`):**
   - Vulkan ([`src/rend_vk/vk_main.c`](../../src/rend_vk/vk_main.c), [`src/rend_vk/vk_postprocess.c`](../../src/rend_vk/vk_postprocess.c), [`src/rend_vk/shaders/vk_postprocess.frag`](../../src/rend_vk/shaders/vk_postprocess.frag)): added optional `VK_EXT_swapchain_colorspace` (`VK_COLOR_SPACE_EXTENDED_SRGB_LINEAR_EXT` / `R16G16B16A16_SFLOAT` scRGB and `VK_COLOR_SPACE_HDR10_ST2084_EXT` / `A2B10G10R10_UNORM_PACK32` HDR10 PQ) and `VK_EXT_hdr_metadata` (`vkSetHdrMetadataEXT`) negotiation with automatic graceful fallback to SDR when the active OS display is SDR, plus SDR-guaranteed PNG/JPG/TGA readback conversion across all swapchain formats. OpenGL honestly reports `effective=sdr` when requested.

### REND-08: fnTech3 modern presentation & visibility suite (dual OpenGL / Vulkan)

1. **Shared Presentation FX State & Sidecar Parser ([`inc/renderer/presentation_fx.h`](../../inc/renderer/presentation_fx.h), [`src/renderer/presentation_fx.c`](../../src/renderer/presentation_fx.c)):**
   - Implemented the bounded interactive liquid ripple ring buffer (`R_LiquidRipples_*`, fed by water/slime/lava splashes and explosions in [`src/client/tent.c`](../../src/client/tent.c)), smooth 200 ms underwater transition state (`R_Underwater_*` for water/slime/lava), view-only camera motion blur angular-velocity tracker with fast-turn clamping & >192u teleport snap (`R_MotionBlur_*`), dependency-free `maps/<map>.lights.json` static light sidecar parser (`R_MapLights_ParseJson`), and `SURF_LIGHT` glowing-surface proxy extractor (`R_MapLights_ExtractSurfaceProxies`).
2. **Depth-Fade Soft Particles, MSAA Alpha-to-Coverage, & `r_picmipFilter`:**
   - Added zero-feedback-loop depth-fade soft particles (`r_depthFade`, `r_depthFadeScale`) via `GL_CopySceneDepthForFX` + `GLSEXT_DEPTH_FADE` in OpenGL ([`src/refresh/tess.c`](../../src/refresh/tess.c), [`src/refresh/shader.c`](../../src/refresh/shader.c)) and depth-buffer sampling in Vulkan ([`src/rend_vk/shaders/vk_entity_unlit_fx.frag`](../../src/rend_vk/shaders/vk_entity_unlit_fx.frag)).
   - Enabled MSAA Alpha-to-Coverage (`r_ext_alpha_to_coverage` -> `GL_SAMPLE_ALPHA_TO_COVERAGE` and `alphaToCoverageEnable = VK_TRUE` on cutout/alphatest MSAA pipelines) and synced `r_picmipFilter` to `r_picmip_filter` so world downsampling never blurs HUD/menus/fonts.
3. **Interactive Screen-Space Liquids, Cinematic Underwater, Camera Motion Blur, & Full Cel Shading:**
   - Wired interactive liquid surface ripples (`r_liquid`, `r_liquidRipples`), 200 ms cinematic underwater dispersion + Beer-Lambert absorption + vignette keeping HUD/console crisp (`r_underwater`), 7-tap camera-only motion blur (`r_motionBlur`, `r_motionBlurStrength`), full banded model cel quantization (`r_celShadingSteps 2..8`, `r_celShadingWeaponScale`), and depth-edge Sobel world outlines (`r_celShadingWorld`) across both OpenGL and Vulkan.
4. **Classic-Map Static Light Sidecars, Surface Light Proxies, `r_csmShadows`, Player Highlights, & View Shake:**
   - Fed `maps/<map>.lights.json` sidecar lights and `r_surfaceLightProxies` into both OpenGL and Vulkan (single-threaded and threaded prep workers) dynamic light lists, aliased `r_csmShadows` to `r_shadow_sun` in [`src/renderer/shadow_frontend.c`](../../src/renderer/shadow_frontend.c), and added client-only Player Highlights (`cl_playerHighlight 0..3`, `cl_playerHighlightEnemy`, `cl_playerHighlightTeam`, `cl_player_outline_width`) and motion-comfort view shake scaling (`cl_viewShake 0..1`) in [`src/client/entities.c`](../../src/client/entities.c), [`src/client/view.c`](../../src/client/view.c), and [`src/q1/q1_cl_main.c`](../../src/q1/q1_cl_main.c).
5. **Presets & Classic/Modern UI Exposure:**
   - Updated [`src/client/presets.c`](../../src/client/presets.c), [`tests/presets_tests.c`](../../tests/presets_tests.c), [`src/client/ui/q2pro.menu`](../../src/client/ui/q2pro.menu), and [`src/client/ui_rmlui/rml_runtime.cpp`](../../src/client/ui_rmlui/rml_runtime.cpp) so every `REND-08` and `REND-09` toggle is cleanly exposed and strictly off in *Vanilla / Purist*, *Retro*, *Low Power*, and *Competitive* (`cl_viewShake 0` in *Competitive*).

## Verification evidence

### Build, shader validation, & automated unit tests

- `python scripts/gen_vk_shaders.py --write` — **89 / 89 SPIR-V shaders validated cleanly**.
- `meson compile -C meson/build/win64-dev fntech2 renderer_tests presets_tests` — **PASS** (`0` warnings/errors).
- `meson compile -C meson/build/win32-dev fntech2 renderer_tests presets_tests` (VS 2022 x86, `-Dwerror=true`) — **PASS** (`0` warnings/errors).
- `renderer_tests.exe` (including 10-part `test_rend08_rend09_linear_hdr_output_and_presentation_fx`) — **PASS** on Windows x64 and Windows x86.
- `presets_tests.exe` — **PASS** on Windows x64 and Windows x86.
- `python -m pytest -q` — **`123 passed`** (including `roadmap_contract_tests.py`, `generate_docs_tests.py`, `renderer_spec_telemetry_tests.py`).

### Live windowed verification matrix (`16 / 16` PASS: `0` GL debug errors, `0` Vulkan VUIDs)

| Case | Profile / Map | Arch | OpenGL mean RGB | Vulkan mean RGB | `gfxinfo` / Extras | Errors |
| --- | --- | --- | --- | --- | --- | ---: |
| `rend09_legacy` | `q2re` `base1` | Win64 | `[73.98, 46.18, 15.02]` | `[74.64, 46.75, 15.40]` | `ColorPipeline: legacy` | `0` |
| `rend09_linear_hdr` | `q2re` `base1` | Win64 | `[113.82, 79.77, 39.71]` | `[114.20, 80.42, 40.35]` | `requested=1 effective=sdr`, `colorspace_ext=1 hdr_meta_ext=1`, valid `6,220,800 B` linear `.pfm` (`960×540`) on GL & VK | `0` |
| `rend09_cal1` | `q2re` `base1` | Win64 | `[125.87, 125.81, 125.77]` | `[125.87, 125.81, 125.77]` | Calibration Mode 1 (`paper_white=220`), `0.00/255` GL/VK delta | `0` |
| `rend09_cal2` | `q2re` `base1` | Win64 | `[142.23, 142.18, 142.14]` | `[142.19, 142.14, 142.10]` | Calibration Mode 2, `0.04/255` GL/VK delta | `0` |
| `rend09_q1_linear` | `q1` `start` | Win64 | `[16.14, 9.30, 6.04]` | `[24.71, 16.46, 12.92]` | `ColorPipeline: linear` on Q1 `id1` (`0` VUIDs) | `0` |
| `rend08_cel` | `q2re` `base1` | Win64 | `[72.47, 45.31, 14.89]` | `[66.18, 41.37, 13.82]` | `r_celShadingSteps 4` + `r_celShadingWorld 1` | `0` |
| `rend08_suite` | `q2re` `base1` | Win64 | `[43.12, 20.95, 4.99]` | `[43.92, 21.55, 5.22]` | Linear HDR + MSAA4 A2C + soft particles + `maps/base1.lights.json` + surface proxies + CSM + liquids + highlights | `0` |
| `rend08_09_win32_q2` | `q2` `base1` | Win32 | `[22.68, 8.21, 1.53]` | `[19.92, 4.79, 1.88]` | Win32 x86 classic `q2` with Linear HDR + REND-08 FX | `0` |

### `PERF-01` disabled-vs-enabled overhead verification (`q2re` `base1`, `1280×720`, RTX 4060, vsync 0, validation off)

| Mode | Renderer | `timerefresh` (s) | FPS | Frame time (ms) |
| --- | --- | ---: | ---: | ---: |
| `vanilla_off` (`legacy`, all REND-08 FX off) | OpenGL | `0.078` | `1641.0` | `0.609` |
| `linear_fx_on` (`linear` + full REND-08 FX suite) | OpenGL | `0.119` | `1075.6` | `0.930` |
| `vanilla_off` (`legacy`, all REND-08 FX off) | Vulkan | `0.112` | `1142.9` | `0.875` |
| `linear_fx_on` (`linear` + full REND-08 FX suite) | Vulkan | `0.107` | `1196.3` | `0.836` |
