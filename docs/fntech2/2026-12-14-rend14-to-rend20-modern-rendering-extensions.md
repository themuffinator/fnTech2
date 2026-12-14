# REND-14 through REND-20: Modern Rendering Extensions (SSR/Contact Shadows, Light Cookies/IES/Coronas/Dynamic GI, Extended PBR, Portals, Blue-Noise Vogel PCF/Smoke/Decals/LUTs, CAS/TAA, Model Subdivision & glTF 2.0)

- **Date:** 14 December 2026
- **Gates Closed:** `REND-14`, `REND-15`, `REND-16`, `REND-17`, `REND-18`, `REND-19`, `REND-20`
- **Gate Intentionally Kept Open (`Partial`):** `REND-05` — physical AMD GPU and native Linux x64 (X11/Wayland/SDL3) driver hardware are not present on this Windows 11 host (NVIDIA RTX 4060 Laptop GPU + Intel Iris Xe). No multi-vendor AMD/Linux evidence was fabricated.
- **Branch / Commit:** `feat/rend-perf-gates` (`20d3b4c1`)
- **Host / Hardware:** Windows 11, NVIDIA GeForce RTX 4060 Laptop GPU (`8 GiB` VRAM) + Intel(R) Iris(R) Xe Graphics (`vendor=0x8086`, Vulkan `1.3.284`), Vulkan SDK `1.4.313.1`, MSVC 19.44 (`RelWithDebInfo`, `-Dwerror=true`), plus WSL2 Ubuntu Linux GCC 13.3.0 (`-Wall -Werror`)
- **Architectures verified:** Windows x64 (`win64-dev`), Windows x86 (`win32-dev`), and Linux x64 (`linux64-dev` GCC compile & unit tests)
- **Related records:** [2026-12-14 peer renderer enhancements review](2026-12-14-peer-renderer-enhancements-review.md), [2026-12-14 openQ4 gap analysis](2026-12-14-openq4-gap-analysis.md), [2026-12-14 PERF-13 record](2026-12-14-perf13-residency-mip-streaming-and-shadows.md)

## 1. Implemented Subsystems Across OpenGL & Vulkan

Every subsystem below is strictly clean-room `GPL-2.0-or-later`, shares deterministic core modules under `inc/renderer/` and `src/renderer/`, stays within OpenGL's `<= 16` TMU floor and Vulkan's `<= 128 B` push-constant floor, exposes controls across the 14-tier preset table (`src/client/presets.c`), Classic `fntech2.menu`, Modern RmlUi Settings (`src/client/ui_rmlui/rml_runtime.cpp`), `gfxinfo`, and `FNTECH2_PERF_JSON`, and guarantees `0 B` transient VRAM and bit-exact static rollback when disabled:

1. **`REND-14` — Forward+ Hi-Z SSR & Screen-Space Contact Shadows (`inc/renderer/ssr.h`, `src/renderer/ssr.c`, `src/refresh/main.c` / `shader.c`, `src/rend_vk/vk_postprocess.c` / `vk_postprocess.frag`)**:
   - Gateable `r_ssr 0|1|2`, `r_ssr_max_roughness`, `r_ssr_thickness`: lazy thin normal/roughness & indirect-specular targets allocated strictly when `r_ssr > 0` (`7,372,800 B` at `1280×720` when active, `0 B` when `0`), continuous `4×` MSAA compatibility, octahedral normal packing, roughness-cone mip filtering, hit-confidence energy-conserving blend (`mix(probe_ibl_spec, ssr_hit, hit_conf)`), and Tier 1 fallback to `REND-10` probes.
   - Gateable `r_contact_shadows 0|1`, `r_contact_shadows_strength`, `r_contact_shadows_distance`: 6–8 step IGN/blue-noise jittered depth raymarch gated by depth-reconstructed `N·L`, direct-lit/sky-exposure mask, `0..96 u` short-range fade, and viewmodel depth exclusion (`raw_d <= 0.305`).
2. **`REND-15` — Projected Light Cookies / Octahedral Gobos / IESNA LM-63 Photometric Atlas, Depth-Occluded HDR Coronas, & Dynamic Multi-Bounce GI (`inc/renderer/light_cookies.h`, `src/renderer/light_cookies.c`, `src/renderer/map_lights.c`, `src/refresh/pbr.c`, `src/refresh/volumetrics.c`, `src/rend_vk/vk_shadow.c`, `src/rend_vk/vk_volumetrics.c`)**:
   - Single-TMU `sampler2DArray` atlas (`r_light_cookies 0|1`, `r_light_ies 0|1`, `<= 4 MiB` VRAM) packing procedural spotlight cookies, 360° octahedral omnidirectional gobos, and clean-room parsed IESNA LM-63 candela profiles; aliased to `TMU_LIGHT_COOKIES = TMU_VOLUMETRIC_2D` in OpenGL (`<= 16` TMUs preserved) and set 2 `binding = 12` in Vulkan, sampled identically in world/entity lighting and `REND-12` volumetric froxels & Tier 1 raymarching.
   - Depth-occluded linear-HDR coronas (`r_coronas 0|1`, `r_corona_scale`) with smooth GPU depth occlusion, near-camera ramp, and viewmodel exclusion.
   - Opt-in Tier 2/3 dynamic visibility-aware multi-bounce GI (`r_realtime_gi 3`) extending `r_gi_grid_t` with `PERF-12` job-budgeted BSP bounce rays and temporal smoothing.
3. **`REND-16` — Extended PBR Surface Shading (`inc/renderer/material.h`, `src/renderer/material.c`, `src/refresh/pbr.c`, `src/refresh/shader.c`, `src/rend_vk/vk_pbr.c`, `vk_world_shadow.frag`, `vk_entity.frag`)**:
   - `.mat` and `.script` directives for `subsurface_strength`, `subsurface_color`, `clearcoat_strength`, `clearcoat_roughness`, and `wetness_scale` packed into a compact zero-push-constant GPU extended material table (`r_pbr_ext_mat_gpu_t`, spinlock-guarded for parallel registration).
   - Approximate wrap-diffuse & back-lit Sub-Surface Scattering (`r_pbr_sss 0|1`), energy-conserving isotropic GGX Clearcoat (`r_pbr_clearcoat 0|1`, white-furnace verified `< 1%` error in `renderer_tests`), and dynamic outdoor weather wetness (`r_weather_wetness 0|1`, `r_weather_wetness_amount`) strictly gated by `REND-11`'s per-luxel sky-exposure mask (`lm.a > 0`) so roofed interiors stay dry under active rain.
4. **`REND-17` — Generalized 1-Bounce Render-to-Texture Portals, Mirrors & Security Cameras (`inc/renderer/portals.h`, `src/renderer/portals.c`, `src/refresh/main.c`, `src/rend_vk/vk_main.c`, `src/rend_vk/vk_world.c`)**:
   - Optional `P3` generalized 1-bounce subview pipeline (`r_portals 0|1`, `r_portals_max`, `r_portals_scale`) with destination-rooted BSP PVS/areabits traversal, Lengyel oblique near-plane clipping, entity (`target_camera` / `misc_camera`) & `.mat` (`portal 1`, `camera_target`) binding, and LRU-pooled subview targets (`1,843,200 B` when 1 live subview is active; `0` subviews and `0 B` VRAM on stock maps or when `r_portals 0`).
5. **`REND-18` — Clean-Room Blue Noise, Vogel-Disk Shadow PCF, Cutout Shadow Dithering, Lit Smoke, Reactive Decals, & Scotopic / 3D Strip-LUT Grading (`inc/renderer/blue_noise.h`, `src/renderer/blue_noise.c`, `src/refresh/shader.c`, `src/refresh/shadow.c`, `src/rend_vk/vk_pbr.c`, `src/rend_vk/vk_postprocess.c`, `vk_world_shadow.frag`, `vk_entity.frag`, `vk_postprocess.frag`)**:
   - Deterministic `64×64` Void-and-Cluster blue noise packed into unused `.b/.a` channels of `TMU_BRDF_LUT` (preserving `<= 16` GL TMUs) driving branch-free 5–9 tap golden-angle Vogel-disk shadow PCF (`r_shadow_vogel_pcf`, `r_shadow_vogel_taps`), dithered alpha-tested cutout shadow density (`r_shadow_cutout_density`), and improved 1-LSB output dithering.
   - Environment-aware lit & absorbing raster smoke (`r_smoke_lighting`), physically reactive blood/scorch PBR decals (`r_reactive_decals`), adapted-exposure scotopic dark adaptation (`r_hdr_scotopic`), and external 3D-in-2D color-grading strip LUTs (`r_colorLut`, `256×16` PNG verified live on GL & VK).
6. **`REND-19` — Contrast-Adaptive Sharpening Upscale & Opt-In Halton-Jittered TAA/TAAU (`inc/renderer/taa.h`, `src/renderer/taa.c`, `src/refresh/main.c`, `src/refresh/shader.c`, `src/rend_vk/vk_postprocess.c`, `vk_postprocess.frag`)**:
   - Single-pass CAS sharpening upscale (`r_resolutionscale_filter 2`, `r_resolutionscale_sharpness`).
   - Strictly opt-in (`r_taa 0` default, preserving hardware MSAA) Halton-jittered temporal anti-aliasing / upscaling (`r_taa 0|1`, `r_taa_sharpness`) with camera velocity reprojection, linear-HDR YCoCg variance clamping, disocclusion/teleport history reset, exact-format `vkCmdCopyImage` history copy (zero `vkCmdBlitImage` bloat), unjittered HUD/UI/viewmodel presentation, and `0 B` rollback when `r_taa 0`.
7. **`REND-20` — Crease-Preserving Load-Time Model Subdivision & Clean-Room `glTF 2.0` Replacement Pipeline (`inc/renderer/model_subdiv.h`, `src/renderer/model_subdiv.c`, `inc/renderer/gltf_loader.h`, `src/renderer/gltf_loader.c`, `src/refresh/models.c`, `src/rend_vk/vk_entity.c`)**:
   - Opt-in load-time Phong subdivision (`r_model_subdivision 0|1|2`, `r_model_subdivision_crease`) with 3D UV-seam welding (`0` seam cracks), dihedral crease & flat-cap preservation, top-4 normalized skinning weight caps, and strict base-vertex `[0..baseNumVerts-1]` collision/bounds isolation.
   - Clean-room `.gltf`/`.glb` static & skeletal replacement loader with malformed-input bounds validation, direct `REND-10` PBR material bindings, and synthesized sRGB `baseColorFactor` textures matching identically across OpenGL and Vulkan.

## 2. Defects Discovered & Fixed During Verification

1. **Uninitialized out-param free in `R_ColorLut_GenerateIdentity` (`afe4b316`)**: Triggered Win32 x86 `renderer_tests` crash (`0xc0000005`); fixed by zero-initializing out-params cleanly.
2. **GLSL reserved keyword `packed` (`9e321cff`, `542815ce`)**: NVIDIA OpenGL rejected `int packed = ...`; renamed to `int pkd` across all GL and VK shaders.
3. **Vulkan `vk_world.c` REND-17 `.mat` portal parity (`9e321cff`)**: Added `R_Material_FindByName` check for `.mat` `portal`/`camera_target` matching OpenGL.
4. **Parallel PBR extended-material table lock (`542815ce`)**: Guarded `R_Material_AllocExtSlot` / `R_Material_ResetExtTable` with an atomic spinlock.
5. **Vulkan in-place image resize descriptor use-after-free (`6e767a0d`)**: Preserved `image->descriptor_set` and PBR resources in `VK_UI_SetImagePixels` and bumped `vk_ui.sampler_generation` for bindless MDI refresh.
6. **glTF `baseColorFactor` visual parity (`2512cae9`)**: Synthesized solid `4×4` sRGB albedo textures from glTF `baseColorFactor` when `baseColorTexture` is absent, fixing OpenGL's missing-texture checkerboard and achieving exact metallic-gold parity with Vulkan.
7. **Pre-existing OpenGL `REND-10` PBR synthesis heap buffer over-read (`20d3b4c1`)**: `find_or_load_image` in `src/refresh/images.c` passed logical `image->width × image->height` (instead of decoded `upload_width × upload_height`) and post-`IMG_Load` mip-mutated `pic` to `GL_PBR_EnsureImage`, causing intermittent `0xC0000005` crashes in `r_luma_rgba_at` when override skin dimensions differed from `.pcx` logical dimensions. Fixed to synthesize from the pre-upload clean buffer using exact `upload_width × upload_height`, verified across `12/12` consecutive OpenGL `r_pbr 2` stress runs (`0` crashes).
8. **Adversarial review fixes across `REND-14`..`REND-20` (GL & VK parity, correctness, and safety)**:
   - **`REND-14` normal-orientation flip, inverted GL contact shadows, and roughness-gated SSR mask**: Fixed `nrm.z > 0.0` normal-flipping on horizontal floors to `dot(nrm, p_c) > 0.0` in both GL (`shader.c`) and VK (`vk_postprocess.frag`); passed view-space `r14_contact_dir` and fixed inverted `dot(-nrm, ldir)` sign in GL contact shadows; gated SSR per-material roughness+Fresnel+clearcoat weight via opaque `RGBA16F` `.a` (fixing Vulkan `vk_pbr.c` passing `NULL` for `r14_ssr` and eliminating dry matte-floor smudging while keeping wet/glossy SSR identical across GL & VK); gated `gl_opaque_3d_ssr` on `has_uniform_block` so 2D UI shaders never reference `u_r14_ssr`.
   - **`REND-15` flashlight self-shadowing & IES extension matching**: Preserved `owner_weapon_spot` in `GL_ClusteredLights_BeginFrame` and fixed leading-dot `COM_FileExtension` comparisons in `light_cookies.c` and `gltf_loader.c` (plus external `.gltf` `.bin` buffer URI loading).
   - **`REND-16` cross-map `r_pbr_ext_table` corruption**: Removed `R_Material_ResetExtTable()` from `R_Material_ResetForMap()` so `PERF-11` cross-map LRU textures keep valid extended-material slots across `base1 -> mine1` transitions.
   - **`REND-17` opaque `.mat` portal rendering, descriptor binding, & PVS/frustum culling**: Added stripped-stem matching in `R_Material_FindByName`, `.mat` portal metadata probing even when `r_pbr 0`, opaque `reflect_opaque_descriptor_set` binding in `VK_World_RecordOpaque` (fixing solid-white opaque mirrors on Vulkan), OpenGL `GL_WorldMdi` exclusion + `in_reflection_pass` self-occlusion skip, exact per-vertex near-plane + BSP PVS culling, and `R_Portals_BuildMonitorProjection` for `R_PORTAL_KIND_CAMERA` monitors. Visually verified crystal-clear GL & VK live floor mirrors on `base1` and `0` subviews on out-of-PVS portals.
   - **`REND-19` TAA velocity disocclusion & GL `gfxinfo` CAS label**: Added clip-space `pndc.z` bounds rejection and tighter velocity-reactive YCoCg clamping in both GL & VK TAA shaders, and fixed GL `gfxinfo` to report `filter=cas`.
   - **`REND-20` real glTF PBR material binding, multi-frame topology-locked subdivision, & MD5 skeletal subdivision**: Added `GL_PBR_ApplyAuthoredMaterial` / `VK_UI_ApplyAuthoredPbr` for real glTF metallic/roughness/normal maps, `R_ModelSubdiv_ApplyMultiFrame` locking Frame 0 topology across all frames, and load-time MD5 skeletal mesh subdivision with safe `Hunk_TryAlloc` rollback.

## 3. Automated & Live Verification Evidence

### Build & Automated Tests
- **SPIR-V shaders:** `python scripts/gen_vk_shaders.py --check` — `93/93` modules validated across `10` headers.
- **Win64 x64 (`meson/build/win64-dev`, `-Dwerror=true`):** `33/33` Meson tests passed (including expanded `renderer_tests` covering `REND-14`..`REND-20`, `PERF-13`, and adversarial regression tests, plus `presets_tests`).
- **Win32 x86 (`meson/build/win32-dev`, `-Dwerror=true`):** `33/33` Meson tests passed.
- **WSL2 Linux x64 (`meson/build/linux64-dev`, GCC 13.3.0, `-Wall -Werror`):** All modified `src/renderer/*`, `src/refresh/*`, and `src/rend_vk/*` objects compiled cleanly with `0` warnings/errors; `renderer_tests` and `presets_tests` passed.
- **Python renderer & docs contract suite:** `python -m pytest tests/renderer_source_tests.py tests/renderer_spec_telemetry_tests.py tests/roadmap_contract_tests.py tests/generate_docs_tests.py tests/docs_links_tests.py` — `37/37` passed.

### Full 36-Case Live Windowed OpenGL & Vulkan Matrix (`1280×720`, RTX 4060 Laptop GPU)

All 36 cases executed with `+set vid_fullscreen 0`, `+set r_perf_log 1`, isolated `.tmp/` homedirs, and full API validation (`gl_showerrors 2` / `vk_validation 1`, except the 4 unvalidated `PERF-13` timed baseline/enabled runs). **Result: `36 / 36 PASS`, `0` failures, `0` GL errors, `0` Vulkan validation VUIDs, `0` shader errors.**

| Case | Arch / Profile | Backend | Map | CPU med (ms) | GPU med (ms) | Samples | Key Observed Telemetry |
| --- | --- | --- | --- | ---: | ---: | ---: | --- |
| `rollback_opengl` | win64 `q2re` | OpenGL | `base1` | 1.329 | 0.485 | 1082 | Paused static wall diff `0.000000` (`max=0`), `0 B` SSR/TAA/portal VRAM |
| `rollback_vulkan` | win64 `q2re` | Vulkan | `base1` | 0.786 | 0.621 | 1980 | Paused static wall diff `0.000000` (`max=0`), `0 B` SSR/TAA/portal VRAM |
| `rend14_ssr_cs_opengl` | win64 `q2re` | OpenGL | `base1` | 3.865 | 1.619 | 176 | `ssr=2` (`7.03 MiB`), `contact=1`, `4×` MSAA, `0` GL err |
| `rend14_ssr_cs_vulkan` | win64 `q2re` | Vulkan | `base1` | 1.101 | 1.528 | 644 | `ssr=2` (`7.03 MiB`), `contact=1`, `4×` MSAA, `0` VUIDs |
| `rend15_base_mine1_opengl` | win64 `q2re` | OpenGL | `mine1` | 1.042 | 0.434 | 446 | Baseline `mine1`, `0` GL err |
| `rend15_cookies_gi_opengl` | win64 `q2re` | OpenGL | `mine1` | 3.816 | 2.284 | 218 | Cookies + IES + Coronas + `gi=3` + `vol=2`, `<= 16` TMUs |
| `rend15_base_mine1_vulkan` | win64 `q2re` | Vulkan | `mine1` | 0.690 | 0.542 | 566 | Baseline `mine1`, `0` VUIDs |
| `rend15_cookies_gi_vulkan` | win64 `q2re` | Vulkan | `mine1` | 1.230 | 1.160 | 352 | Cookies + IES + Coronas + `gi=3` + `vol=2`, `0` VUIDs |
| `rend16_pbr_wet_opengl` | win64 `q2re` | OpenGL | `base1` | 4.022 | 1.270 | 184 | SSS + Clearcoat + outdoor wetness (`lm.a > 0`), `0` GL err |
| `rend16_pbr_wet_vulkan` | win64 `q2re` | Vulkan | `base1` | 1.760 | 1.054 | 376 | SSS + Clearcoat + outdoor wetness (`lm.a > 0`), `0` VUIDs |
| `q1_e1m1_modern_opengl` | win64 `q1` | OpenGL | `e1m1` | 0.406 | 0.691 | 652 | Cross-profile Q1 PBR + SSR + contact + Vogel PCF, `0` GL err |
| `q1_e1m1_modern_vulkan` | win64 `q1` | Vulkan | `e1m1` | 0.577 | 0.738 | 898 | Cross-profile Q1 PBR + SSR + contact + Vogel PCF, `0` VUIDs |
| `rend17_stock_zero_opengl` | win64 `q2re` | OpenGL | `base1` | 1.707 | 0.586 | 286 | Stock map: `subviews=0`, `0 B` portal VRAM |
| `rend17_live_portal_opengl` | win64 `q2re` | OpenGL | `base1` | 2.884 | 0.681 | 250 | `.mat` portal: `subviews=1`, `lru_slots=1` (`1.76 MiB`) |
| `rend17_stock_zero_vulkan` | win64 `q2re` | Vulkan | `base1` | 2.458 | 0.730 | 206 | Stock map: `subviews=0`, `0 B` portal VRAM |
| `rend17_live_portal_vulkan` | win64 `q2re` | Vulkan | `base1` | 2.453 | 0.717 | 324 | `.mat` portal: `subviews=1`, `lru_slots=1` (`1.76 MiB`) |
| `rend18_vogel_lut_opengl` | win64 `q2re` | OpenGL | `base1` | 1.385 | 0.623 | 438 | Blue-noise Vogel PCF + cutout + smoke + decals + scotopic + `256×16` PNG LUT |
| `rend18_vogel_lut_vulkan` | win64 `q2re` | Vulkan | `base1` | 0.952 | 0.713 | 430 | Blue-noise Vogel PCF + cutout + smoke + decals + scotopic + `256×16` PNG LUT |
| `rend19_bilinear_opengl` | win64 `q2re` | OpenGL | `base1` | 1.217 | 1.639 | 356 | `0.67×` bilinear baseline (`cas=0`, `taa=0`) |
| `rend19_cas_opengl` | win64 `q2re` | OpenGL | `base1` | 1.417 | 0.613 | 308 | `0.67×` CAS filter 2 (`cas=1`, `0 B` history) |
| `rend19_taa_opengl` | win64 `q2re` | OpenGL | `base1` | 1.353 | 0.709 | 432 | `0.67×` CAS + Halton TAA (`taa=1`, `7.03 MiB`, unjittered HUD) |
| `rend19_bilinear_vulkan` | win64 `q2re` | Vulkan | `base1` | 0.793 | 0.709 | 804 | `0.67×` bilinear baseline (`cas=0`, `taa=0`) |
| `rend19_cas_vulkan` | win64 `q2re` | Vulkan | `base1` | 0.996 | 0.759 | 408 | `0.67×` CAS filter 2 (`cas=1`, `0 B` history) |
| `rend19_taa_vulkan` | win64 `q2re` | Vulkan | `base1` | 1.014 | 0.796 | 622 | `0.67×` CAS + Halton TAA (`taa=1`, `7.03 MiB`, unjittered HUD) |
| `rend20_subdiv2_opengl` | win64 `q2re` | OpenGL | `base1` | 1.497 | 0.584 | 262 | `r_model_subdivision 2`, `0` seam cracks |
| `rend20_gltf_glb_opengl` | win64 `q2re` | OpenGL | `base1` | 3.464 | 1.180 | 166 | Drop-in metallic gold `tris.glb` viewmodel, exact GL/VK parity |
| `rend20_subdiv2_vulkan` | win64 `q2re` | Vulkan | `base1` | 1.279 | 0.727 | 268 | `r_model_subdivision 2`, `0` seam cracks |
| `rend20_gltf_glb_vulkan` | win64 `q2re` | Vulkan | `base1` | 0.947 | 1.048 | 378 | Drop-in metallic gold `tris.glb` viewmodel, exact GL/VK parity |
| `perf13_*` (6 cases) | win64 `q2re` | GL & VK | `mine1` | 0.742–1.450 | 1.075–2.162 | 196–1198 | Detailed in [2026-12-14 PERF-13 record](2026-12-14-perf13-residency-mip-streaming-and-shadows.md) |
| `win32_q2_classic_all_opengl` | win32 `q2` | OpenGL | `base1` | 0.770 | 0.486 | 590 | Retail `gamex86.dll` + `REND-14..18` + `PERF-13`, `16.58 MiB` VRAM |
| `win32_q2_classic_all_vulkan` | win32 `q2` | Vulkan | `base1` | 0.535 | 0.658 | 1060 | Retail `gamex86.dll` + `REND-14..18` + `PERF-13`, `31.55 MiB` VRAM |
| `adv_rend14_dry_vs_wet_{gl,vk}` | win64 `q2re` | GL & VK | `base1` | 1.867–9.291 | 1.457–4.723 | 120+ | Dry matte floor un-smudged; wet clearcoat floor crisp SSR reflection; GL/VK parity |
| `adv_rend17_visible_mirror_{gl,vk}` | win64 `q2re` | GL & VK | `base1` | 5.89–40.58 | 11.23–12.60 | 100+ | Live coplanar floor mirror (`e1u1/metal3_5,5_1,5_2,6_1`, `subviews=1`), pixel-matching GL & VK; off-PVS `e1u1/box1_1` culled (`subviews=0`) |
| `adv_gl_es3_full` | win64 `q2re` | OpenGL ES 3.2 | `base1` | — | — | 110+ | `GL_VERSION: OpenGL ES 3.2 NVIDIA`, `filter=cas`, `subdiv=2` (`models VRAM=38.61 MB`), `0` GL errors |
| `adv_intel_iris_xe_vk_q1` | win64 `q1` | Vulkan (Intel Iris Xe) | `e1m1` | — | — | 30+ | `Intel(R) Iris(R) Xe Graphics` (`0x8086`), `ssr=2 contact=1 taa=1 cas=1 perface(27/2) dual_cube(2) mipStream=1`, `0` VUIDs |

Visual inspection of all side-by-side OpenGL/Vulkan comparison contact sheets (including the updated adversarial dry-vs-wet SSR parity sheet, directly visible live GL/VK floor mirror & authored gold PBR `.glb` + MD5 subdivision sheet, `mine1` dynamic combat sheet, and cross-GPU NVIDIA GL/VK + Intel Iris Xe VK `q1 e1m1` sheet) confirmed crisp rendering, pixel-matching GL/VK and cross-vendor output, `99.68%` whole-frame / `0.000000` (`max=0`) static-wall rollback, and zero corruption or NaNs.

## 4. Honest Open Boundary (`REND-05`)

`REND-05` remains **`Partial`** (`[ ]`): all 9 audit code/spec defects are closed and NVIDIA RTX 4060 + Intel Iris Xe Windows runs pass, while physical AMD GPU and native Linux x64 (X11/Wayland/SDL3) graphical OpenGL & Vulkan driver qualification remain open until tested on physical AMD and Linux hardware.
