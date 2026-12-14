# REND-12: Scalable Volumetric Lighting and Volumetric Fog (Compute Froxels & Tier 1 Raymarch Fallback)

> **Development status:** This record verifies the closure of post-1.0 roadmap
> task `REND-12` across Windows x64 (`q2re`, `q1`) and Windows x86 (classic
> `q2`, VS 2022 `-Dwerror=true`) on both OpenGL and Vulkan. Physical AMD GPU,
> Intel Iris Xe live hardware re-benchmarking, and native Linux hardware driver
> breadth remain tracked in `REND-05` and `PLAT-01`.

- **Date:** 13 December 2026
- **Task closed:** `REND-12`
- **Machine-readable companion:** [`2026-12-13-rend12-volumetric-lighting-and-fog.json`](2026-12-13-rend12-volumetric-lighting-and-fog.json)
- **Platforms & architectures verified:**
  - Windows 11 x64 (`meson/build/win64-dev/fntech2.exe`, `q2re` & `q1`)
  - Windows 11 x86 (`meson/build/win32-dev/fntech2.exe`, VS 2022 x86 `-Dwerror=true`, classic `q2`)
- **GPU / drivers verified:**
  - NVIDIA GeForce RTX 4060 Laptop GPU (OpenGL 4.6 debug `gl_showerrors 2` + Vulkan API `1.4.325` under `VK_LAYER_KHRONOS_validation`, `0` GL errors, `0` Vulkan VUIDs, `0` shader compile errors)

## Summary of implementation

All `REND-12` volumetric lighting and volumetric fog features are implemented clean-room (`GPL-2.0-or-later`) and strictly gateable via `r_volumetrics` (`0` off | `1` Tier 1 analytical raymarch | `2` Tier 2/3 compute 3D froxels). When `r_volumetrics 0` is active (the default in *Vanilla / Purist*, *Software (1997)*, *Retro*, *Low Power*, *Competitive*, and *Balanced* presets), zero volumetric GPU targets are allocated (`0 B` VRAM), zero volumetric compute/raymarch passes run, and the frame output is byte-identical (`0.00/255`, `max_abs_diff = 0`) to pre-volumetric rendering.

1. **Shared Volumetrics Frontend & Media System ([`inc/renderer/volumetrics.h`](../../inc/renderer/volumetrics.h), [`src/renderer/volumetrics.c`](../../src/renderer/volumetrics.c)):**
   - **Dual-Tier Auto-Downgrade & Grid Specifications:** Resolves requested `r_volumetrics 0|1|2` against `r_hw_caps_t` and backend compute/3D-image capability, automatically downgrading `2 -> 1` on Tier 1 hardware without compute/3D images. Defines four froxel quality tiers (`Low` `80×45×48` / `5.27 MiB`, `Medium` `120×68×64` / `15.94 MiB`, `High` `160×90×96` / `42.19 MiB`, `Ultra` `160×90×128` / `56.25 MiB` across four `RGBA16F` 3D textures: density, ping-pong scatter history, and integrated transmittance) and Tier 1 raymarch step ladders (`8` / `12` / `14` / `16` IGN-jittered steps).
   - **4-Slot Resolution-Keyed LRU Target Pool (`r_vol_lru_pool_t`):** Pools half-resolution `RGBA16F` Tier 1 raymarch render targets keyed by `(half_w, half_h)` so mirror/reflection subviews and dynamic resolution scaling (`gl_resolution_scale`) incur `0` per-frame reallocations and release cleanly to `0 B` on rollback to `r_volumetrics 0`.
   - **Unified Volumetric Fog Media:** Evaluates global haze, physically-correct exponential height fog `density * exp(-falloff * max(z - base_z, 0))` (isolating legacy Q2RE double-`start.w` behavior strictly to `r_volumetrics 0`), underwater liquid-type optical profiles (water, slime, lava) via `r_underwater_state_t`, optional animated 3D noise turbulence (`r_volumetric_noise`), and up to `16` oriented local BSP fog volumes (`func_fog` / `trigger_fog` / `fog_volume` / `info_fog_volume`, supporting both `size` and `mins`/`maxs`) with calibrated edge feathering and zero-scatter dark/black absorbing fog exclusion.
   - **Exposure-Preserving Radiometry & Diagnostics:** Applies a smooth 48-unit near-camera flashlight/muzzle ramp (`R_VOL_NEAR_RAMP_DIST`), monotonic per-channel soft saturation ceilings (`L * (1 - exp(-x / L))`) separating hero shadowed lights (`r_volumetric_light_limit`), unshadowed fill lights (`r_volumetric_fill_limit`), and total per-view haze (`r_volumetric_total_limit`), two-octave multi-scattering transmittance (`0.65 * exp(-tau) + 0.35 * exp(-0.25 * tau)`), skybox clarity preservation, `r_volumetric_debug 0|1|2` (freezing noise/jitter/reprojection for deterministic leak checks), `r_volumetric_report` / `gl_volumetric_report` / `vk_volumetric_report`, `gfxinfo`, and unified `FNTECH2_PERF_JSON` `"volumetrics"` + `"gpu_ms"."volumetrics"` telemetry.

2. **OpenGL Backend ([`src/refresh/volumetrics.c`](../../src/refresh/volumetrics.c), [`src/refresh/shader.c`](../../src/refresh/shader.c), [`src/refresh/main.c`](../../src/refresh/main.c), [`src/refresh/profile.c`](../../src/refresh/profile.c)):**
   - Implemented the 3-pass GL 4.3+ compute 3D froxel pipeline (`density` -> `shadowed scatter + temporal reprojection w/ disocclusion clamping` -> `front-to-back analytical Beer-Lambert integration`), reusing `UBO_DLIGHTS` / clustered SSBO light tables and `SSBO_SHADOW_PAGES` with perspective-scaled shadow bias (`near_z / max(clip.w^2, near_z^2)`), and cleanly restoring active graphics programs via `GL_RestoreShaderProgram()`.
   - Implemented the Tier 1 GL 3.2/3.3 / GLES 3.0 half-resolution LRU-pooled analytical raymarch pass (with `SSBO_SHADOW_PAGES` on GL 4.3+ and `UBO_SHADOWS` fallback on Tier 1), timed cleanly outside `GL_GPU_PROFILE_POSTFX`.
   - Wired bilateral depth-aware opaque composite in `GLS_POSTFX` (excluding viewmodel `raw_d <= 0.305` and preserving skybox brightness) and direct 3D froxel lookup on transparent surfaces and particles (`GLSEXT_VOLUMETRIC_FOG`, scaling additive transparents by transmittance only).

3. **Vulkan Backend & Embedded SPIR-V ([`src/rend_vk/vk_volumetrics.h`](../../src/rend_vk/vk_volumetrics.h), [`src/rend_vk/vk_volumetrics.c`](../../src/rend_vk/vk_volumetrics.c), [`src/rend_vk/shaders/vk_vol_*.{comp,frag}`](../../src/rend_vk/shaders/vk_vol_scatter.comp), [`src/rend_vk/vk_postprocess.frag`](../../src/rend_vk/shaders/vk_postprocess.frag)):**
   - Added 4 dedicated SPIR-V shaders (`vk_vol_density.comp`, `vk_vol_scatter.comp`, `vk_vol_integrate.comp`, `vk_vol_raymarch.frag` -> `vk_volumetrics_spv.h`), bringing validated embedded SPIR-V coverage to **`93 / 93` modules across 10 headers**.
   - Added full shadow-depth + cluster-compute -> volumetric-compute Vulkan pipeline barriers (`VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT` -> `VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT`), depth-only `frame->depth_sample_view` sampling for Tier 1 raymarch, `LightTable` SSBO + `ShadowPages` UBO fallback in `vk_vol_raymarch.frag`, isolated retro-tap postprocess grading (`grade_sample_retro()`) to prevent 12× shader inlining, and transparent-only scoping of `vol_froxel_sampler` in `vk_world_shadow.frag`, `vk_entity.frag`, and `vk_entity_unlit_fx.frag`.
   - Added `VK_DEBUG_GPU_PHASE_VOL_COMPUTE` and `VK_DEBUG_GPU_PHASE_VOL_RAYMARCH_BEGIN/END` GPU timestamp phases plus matching `"volumetrics"` JSON fields in `vk_debug.c`.

4. **Presets, Menus & Automated Tests:**
   - Configured all 14 experience presets in [`src/client/presets.c`](../../src/client/presets.c): `Quality` (`r_volumetrics 2`, `r_volumetric_quality 1`), `Ultra` (`r_volumetrics 2`, `r_volumetric_quality 2`), and all 12 other presets (`Vanilla`, `Retro CRT`, `Software (1997)`, `Verité`, `Mystique`, `PowerVR`, `Voodoo2`, `PSX`, `N64`, `Low Power`, `Competitive`, `Balanced`) at `r_volumetrics 0`.
   - Exposed all 10 volumetric controls (`r_volumetrics`, `r_volumetric_quality`, `r_volumetric_density`, `r_volumetric_intensity`, `r_volumetric_anisotropy`, `r_volumetric_sun_intensity`, `r_volumetric_noise`, `r_volumetric_max_distance`, `r_volumetric_max_lights`, `r_volumetric_temporal`) in both Classic Video Setup ([`src/client/ui/q2pro.menu`](../../src/client/ui/q2pro.menu)) and RmlUi Modern Settings ([`src/client/ui_rmlui/rml_runtime.cpp`](../../src/client/ui_rmlui/rml_runtime.cpp)).
   - Added C unit tests (`test_rend12_volumetrics` in [`tests/renderer_tests.c`](../../tests/renderer_tests.c), updated [`tests/presets_tests.c`](../../tests/presets_tests.c)) and Python source contract tests (`test_rend12_volumetrics_contracts` in [`tests/renderer_source_tests.py`](../../tests/renderer_source_tests.py)).

## Verification evidence

### Build, shader validation, & automated tests

- `python scripts/gen_vk_shaders.py --check` — **93 / 93 SPIR-V modules validated cleanly (`0` failures)**.
- `meson compile -C meson/build/win64-dev fntech2 renderer_tests presets_tests` — **PASS** (`0` warnings/errors).
- `meson compile -C meson/build/win32-dev fntech2 renderer_tests presets_tests` (VS 2022 x86, `-Dwerror=true`) — **PASS** (`0` warnings/errors).
- `renderer_tests.exe` & `presets_tests.exe` — **PASS** on Windows x64 and Windows x86.
- `python -m pytest -q` — **`126 passed`** (full suite including `tests/renderer_source_tests.py` `15/15`, `tests/generate_docs_tests.py`, and roadmap/telemetry checks).

### Quantitative acceptance checks (`41 / 41` live windowed cases PASS: `0` GL errors, `0` Vulkan VUIDs, `0` shader errors)

| Check | Backend / Scope | Measured Result | Verdict |
| --- | --- | --- | --- |
| Byte-identical rollback (`0 -> 2 -> 0`, paused pure-3D `base1`) | OpenGL | `mean_abs_diff = 0.0`, `max_abs_diff = 0`, `vram_bytes = 0` | **PASS** |
| Byte-identical rollback (`0 -> 2 -> 0`, paused pure-3D `base1`) | Vulkan (`VK_LAYER_KHRONOS_validation`) | `mean_abs_diff = 0.0`, `max_abs_diff = 0`, `vram_bytes = 0` | **PASS** |
| Shadow leak check (`debug 1 <= debug 2`, `bunk1`, Tier 2 Froxels) | OpenGL | `lit = 875,774`, `shadowed = 875,774`, **`leak_pixels = 0`** | **PASS** |
| Shadow leak check (`debug 1 <= debug 2`, `bunk1`, Tier 2 Froxels) | Vulkan | `lit = 875,514`, `shadowed = 875,514`, **`leak_pixels = 0`** | **PASS** |
| Shadow leak check (`debug 1 <= debug 2`, `bunk1`, Tier 1 Raymarch) | OpenGL | `lit = 875,503`, `shadowed = 875,503`, **`leak_pixels = 0`** | **PASS** |
| Shadow leak check (`debug 1 <= debug 2`, `bunk1`, Tier 1 Raymarch) | Vulkan | `lit = 875,475`, `shadowed = 875,475`, **`leak_pixels = 0`** | **PASS** |
| Sun CSM shadow leak check (`debug 1 <= debug 2`, `base1`, Tier 2 Froxels) | OpenGL | `lit = 875,751`, `shadowed = 875,751`, **`leak_pixels = 0`** | **PASS** |
| Sun CSM shadow leak check (`debug 1 <= debug 2`, `base1`, Tier 2 Froxels) | Vulkan | `lit = 875,525`, `shadowed = 875,525`, **`leak_pixels = 0`** | **PASS** |
| Tier 1 LRU dynamic-res + mirror stress (`1.0x <-> 0.75x`, `r_reflectivewater 1`) | OpenGL | `lru_slots = 2/4`, `lru_allocs = 2`, `lru_hits = 44`, `vram = 2.75 MiB` | **PASS** |
| Tier 1 LRU dynamic-res + mirror stress (`1.0x <-> 0.75x`, `r_reflectivewater 1`) | Vulkan | `lru_slots = 2/4`, `lru_allocs = 2`, `lru_hits = 55`, `vram = 2.75 MiB` | **PASS** |
| OpenGL vs. Vulkan visual parity (`q2re` `bunk1` Tier 2 / Tier 1) | Win64 GL vs. VK | `1.16 / 255` (Tier 2), `1.34 / 255` (Tier 1) | **PASS** |
| OpenGL vs. Vulkan visual parity (`q1` `e1m1` Tier 2) | Win64 GL vs. VK | `1.09 / 255` | **PASS** |
| OpenGL vs. Vulkan visual parity (Win32 classic `q2` `base1` Tier 2) | Win32 x86 GL vs. VK | `1.09 / 255` | **PASS** |
| Flashlight volumetric beam & 48-unit near-camera ramp (`q2re` `bunk1`) | Win64 GL & VK | Crisp beam on distant door, zero near-viewmodel glare (`0` errors) | **PASS** |
| Additional scenes (`q2re` `base1`, `mine1`, `mgu2m2`) | Win64 GL & VK | Clean shafts, transparent/particle froxel integration (`0` errors) | **PASS** |

### `PERF-01` per-tier GPU & VRAM cost table (RTX 4060 Laptop GPU, 1280×720, `q2re` `base1`, `r_lighting_mode hybrid`, unvalidated)

| Configuration | Grid / Steps | VRAM | OpenGL CPU (ms) | OpenGL GPU Total / Vol (ms) | Vulkan CPU (ms) | Vulkan GPU Total / Vol (ms) |
| --- | --- | ---: | ---: | ---: | ---: | ---: |
| `r_volumetrics 0` (Off) | `0×0×0` | `0.00 MiB` | `0.94` | `0.75 / 0.00` | `0.80` | `1.03 / 0.00` |
| `r_volumetrics 1` (Tier 1 Raymarch) | `12` steps (half-res) | `1.76 MiB` | `1.03` | `1.37 / 0.54` | `1.48` | `1.86 / 0.75` |
| `r_volumetrics 2` Low (`quality 0`) | `80×45×48` | `5.27 MiB` | `1.04` | `0.87 / 0.09` | `1.60` | `1.15 / 0.09` |
| `r_volumetrics 2` Medium (`quality 1`) | `120×68×64` | `15.94 MiB` | `1.15` | `0.96 / 0.17` | `1.08` | `1.33 / 0.18` |
| `r_volumetrics 2` High (`quality 2`) | `160×90×96` | `42.19 MiB` | `0.95` | `1.24 / 0.43` | `1.14` | `1.48 / 0.42` |
| `r_volumetrics 2` Ultra (`quality 3`) | `160×90×128` | `56.25 MiB` | `0.93` | `1.48 / 0.59` | `1.28` | `1.65 / 0.56` |

## Notes and follow-up observations

- **Tier 1 / low-spec / Linux hardware breadth:** Algorithmic Tier 1 downgrade (`2 -> 1` without compute/3D images), half-res LRU pooling, and GL 3.2/GLES 3.0 UBO fallback are verified in unit tests and live NVIDIA GL/VK runs; physical Intel Iris Xe, AMD, and native Linux driver qualification remain tracked in `REND-05` and `PLAT-01`.
- **Vulkan GPU timestamp accounting on Tier 1 raymarch:** In `perf_vk_vol_t1`, `gpu_ms.postfx` (`1.09 ms`) spans the combined postprocess+raymarch region while `gpu_ms.volumetrics` isolates the raymarch pass (`0.75 ms`); `gpu_ms.frame` (`1.86 ms`) reflects true total GPU frame time without double-counting.
- **Cold Vulkan pipeline compilation time:** On a completely cold driver cache (`vk_pipeline_cache.bin` absent), NVIDIA's GLSL/SPIR-V backend compiles the `vk_world_shadow.frag` / `vk_entity.frag` uber-shader family slowly when `SHADOW_FILTER_SPEC == -1` fallback pipelines are warmed, though scoping `vol_froxel_sampler` strictly to transparent variants and splitting `grade_sample_retro()` kept volumetric overhead minimal; warm `VkPipelineCache` startup remains fast.
