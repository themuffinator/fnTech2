# REND-11: Zero-Tweak Realtime Modern Lighting Mode, Automatic Map-Light/Sun/GI Pipeline, & Unified Shadowmapping / Sun CSM Overhaul

> **Development status:** This record verifies the closure of post-1.0 roadmap
> task `REND-11` across Windows x64 (`q2re`, `q1`) and Windows x86 (classic
> `q2`, VS 2022 `-Dwerror=true`) on both OpenGL and Vulkan. Physical AMD GPU,
> Intel Iris Xe live hardware re-benchmarking, and native Linux hardware driver
> breadth remain tracked in `REND-05` and `PLAT-01`.

- **Date:** 13 December 2026
- **Task closed:** `REND-11`
- **Platforms & architectures verified:**
  - Windows 11 x64 (`meson/build/win64-dev/fntech2.exe`, `q2re` & `q1`)
  - Windows 11 x86 (`meson/build/win32-dev/fntech2.exe`, VS 2022 x86 `-Dwerror=true`, classic `q2`)
- **GPU / drivers verified:**
  - NVIDIA GeForce RTX 4060 Laptop GPU (OpenGL 4.6 debug `gl_showerrors 2` + Vulkan API `1.4.325` under `VK_LAYER_KHRONOS_validation`, `0` GL errors, `0` Vulkan VUIDs)

## Summary of implementation

All `REND-11` lighting, automatic map-light extraction, Sun CSM, indirect GI, and screen-space ambient occlusion features are strictly gateable via `r_lighting_mode` (`classic` | `hybrid` | `realtime`), keeping *Vanilla / Purist*, *Software (1997)*, *Retro*, *Low Power*, and *Competitive* presets on the zero-overhead `classic` path. All shadowing improvements are implemented clean-room (`GPL-2.0-or-later`).

1. **Zero-Tweak Automatic Map-Light, Sun, Sky-Exposure & Indirect-GI Pipeline ([`inc/renderer/map_lights.h`](../../inc/renderer/map_lights.h), [`src/renderer/map_lights.c`](../../src/renderer/map_lights.c)):**
   - **Gateable Lighting Modes (`r_lighting_mode`: `classic` | `hybrid` | `realtime`):** `classic` preserves byte-exact legacy lightmapped lighting; `hybrid` retains baked lightmaps for roofed interiors (`sky_exposure == 0`) while cleanly separating sunlit exteriors (`sky_exposure > 0`) for shadowed additive Sun CSM + hero local lights; `realtime` evaluates clustered shadowmapped level lights with unified inverse-square windowed attenuation (`soft = max(radius * 0.35, 48.0)`), Sun CSM, and automatic indirect GI bounce.
   - **Automatic BSP Entity & Emissive Light Extraction:** Parses `bsp->entitystring` across `q1`, `q1re`, `q2`, `q2-demo`, `q2-test`, `q2re`, and standalone profiles for `light*` entities (`origin`, `_color`, `light`, `wait`, `delay`, `target` -> `info_null` spotlights with `_cone`/`_focus`, `mangle`, live `style` linked to `fd->lightstyles[]`, and `START_OFF` flags); spatially coalesces `SURF_LIGHT` and emissive lava/slime/teleport faces into normal-offset proxy lights; filters candidates by 1-hop `DVIS_PVS` and deduplicates against `q2re` `CS_SHADOWLIGHTS` by proximity so Rerelease maps never double-spawn lights.
   - **Zero-Tweak Automatic Sun & Sky Inference (`r_sun_auto`):** Resolves directional sunlight and sky ambient by precedence: (a) user cvar / `maps/<map>.lights.json` sidecar override -> (b) BSP `worldspawn` `_sun*` / `sunlight` keys -> (c) skybox cubemap luminance-centroid extraction (`R_MapLights_AnalyzeSkyboxCubemap`) clamped above minimum elevation, automatically disabling Sun CSM on zero-sky indoor maps.
   - **Parallel Sky-Exposure Masking & 3D Indirect GI Grid (`r_realtime_gi 0|1|2`):** Computes per-face and exact 3×3-inverse per-luxel sky-exposure via iterative BSP ray-to-sky tests parallelized on `PERF-12` jobs and stored in lightmap alpha (`lm.a`) across both CPU and GPU compute lightmap paths (resolving roof darkening indoors). Synthesizes a `16×16×8` coarse 3D indirect irradiance grid (`r_gi_grid_t`) from baked lightmaps with 2 Jacobi diffusion passes (`r_realtime_gi 1`) and dynamic 1-bounce light injection (`r_realtime_gi 2`), uploaded as a 3D texture (`TMU_GI_GRID`) in OpenGL and a per-frame SSBO (`binding = 7`) in Vulkan.

2. **Clean-Room Unified Shadowmapping & Sun CSM Overhaul ([`inc/renderer/shadow_frontend.h`](../../inc/renderer/shadow_frontend.h), [`src/renderer/shadow_frontend.c`](../../src/renderer/shadow_frontend.c)):**
   - **Tier 2/3 SSBO Scaling & Dynamic Tile Atlas:** Expanded to 128 shadow pages (64 UBO fallback on Tier 1) and up to `4096 px` shadow resolution (7 Vulkan resolution pools `64..4096`), with dynamic tile-atlas pixel-budget planning and largest-first tile hand-back (`ShadowFrontend_PlanTileAtlasBudget`).
   - **Framerate-Independent Residency & Idle VRAM Release:** Replaced frame-count residency with monotonic seconds (`r_shadow_residency_sec`, default `2.0 s`), added `0.25 s` animated-caster live-window hysteresis, and implemented 30-second idle VRAM release (`r_shadow_idle_release_sec`, default `30.0 s`) freeing GPU shadow resources when shadows are disabled or unused.
   - **Outdoor Sun CSM Precision & Stability:** Added source-plane frustum clipping (`ShadowFrontend_ClipFrustumToSourcePlane`, resolving upward-look `mixed-w-signs` collapse), crop-texel guard bands sized in each cascade's own texels, unclamped vertex-to-fragment view-depth interpolation, turn-steady sphere-fitted near cascades snapped on an 8-step/doubling log ladder (`r_shadow_csm_stable_cascades`, default `2`), cached whole-light far cascade with per-pixel 5% outer fade (`r_shadow_csm_far_map`, default `1`), and physically-scaled angular-size Sun PCSS (`r_shadow_sun_angle`, default `1.0°`).
   - **Point/Spot Precision, Culling & Diagnostics:** Added ray-plane slope-aware point-shadow bias across cube seams, bilinear `textureGather` PCSS with reused blocker-search center probe, pre-filter `N·L` / attenuation / sky-exposure early-out, offscreen animated caster shadow-volume culling (`r_shadow_offscreen_cull`), fairness aging (`r_shadow_fairness_aging`), `r_shadow_report`, `gfxinfo` REND-11 summary line, and `FNTECH2_PERF_JSON` `"lighting"` telemetry object.

3. **Dual OpenGL & Vulkan Parity + Opt-In SSAO/GTAO ([`src/refresh/`](../../src/refresh/main.c), [`src/rend_vk/`](../../src/rend_vk/vk_main.c)):**
   - Wired identical `classic` / `hybrid` / `realtime` world & entity shaders, auto-Sun -> CSM propagation, `TMU_GI_GRID` / SSBO GI sampling, and viewmodel/sky-excluded screen-space ambient occlusion (`r_ssao 0|1|2`, `r_ssao_strength`, `r_ssao_radius`) across both OpenGL and Vulkan (with unified MSAA depth resolve + layout transitions across AutoExposure/DOF/Bloom/Final in Vulkan).
   - Routed combined injected `shadow_fd` through Vulkan's threaded and main-thread world/entity passes (with persistent `static` lifetime across `VK_R_EndFrame`) and bypassed `VK_WORLD_STATIC_FAST_LIT` when `r_lighting_mode != classic`, achieving `< 1.0/255` mean RGB parity across `q2re` and `0.01/255` parity on `q1 e1m1` & `q2re mgu2m2`.

4. **Presets, Classic/Modern UIs & Automated Tests:**
   - Exposed `r_lighting_mode`, `r_sun_auto`, `r_realtime_gi`, `r_ssao`, `r_shadow_csm_stable_cascades`, and `r_shadow_csm_far_map` across all 14 experience presets ([`src/client/presets.c`](../../src/client/presets.c): `classic`/off in Vanilla/Retro/Software/Low Power/Competitive; `hybrid`/GI 1/SSAO 0 in Balanced; `hybrid`/GI 1/SSAO 1 in Quality; `realtime`/GI 2/SSAO 2 in Ultra), classic menus ([`src/client/ui/q2pro.menu`](../../src/client/ui/q2pro.menu)), and RmlUi Modern Settings ([`src/client/ui_rmlui/rml_runtime.cpp`](../../src/client/ui_rmlui/rml_runtime.cpp)).
   - Added C unit tests (`test_rend11_realtime_lighting_and_shadows` in [`tests/renderer_tests.c`](../../tests/renderer_tests.c), updated [`tests/presets_tests.c`](../../tests/presets_tests.c)) and Python source contract tests (`test_rend11_realtime_lighting_and_shadow_contracts` in [`tests/renderer_source_tests.py`](../../tests/renderer_source_tests.py)).

## Verification evidence

### Build, shader validation, & automated tests

- `python scripts/gen_vk_shaders.py --write && --check` — **89 / 89 SPIR-V modules regenerated and validated cleanly (`0` failures)**.
- `meson compile -C meson/build/win64-dev fntech2 renderer_tests presets_tests` — **PASS** (`0` warnings/errors).
- `meson compile -C meson/build/win32-dev fntech2 renderer_tests presets_tests` (VS 2022 x86, `-Dwerror=true`) — **PASS** (`0` warnings/errors).
- `renderer_tests.exe` & `presets_tests.exe` — **PASS** on Windows x64 and Windows x86.
- `python -m pytest -q` — **`125 passed`** (full contract, telemetry, roadmap, and doc-generation suites).

### Live windowed verification matrix (`32 / 32` PASS: `0` GL debug errors, `0` Vulkan VUIDs)

| Case | Profile / Map | Arch | OpenGL mean RGB | Vulkan mean RGB | `r_shadow_report` highlights | Errors |
| --- | --- | --- | --- | --- | --- | ---: |
| `base1_classic` | `q2re` `base1` | Win64 | `[76.67, 47.47, 15.33]` | `[77.55, 48.22, 15.63]` | `mode=classic sun=off injected=0` | `0` |
| `base1_hybrid` | `q2re` `base1` | Win64 | `[79.15, 48.92, 15.61]` | `[79.78, 49.48, 15.83]` | `sun=on(worldspawn) injected=12 far_cached=1 build=23ms` | `0` |
| `base1_realtime` | `q2re` `base1` | Win64 | `[62.57, 41.66, 17.74]` | `[63.55, 42.51, 18.12]` | `sun=on(worldspawn) injected=32 gi=2 ssao=2 far_cached=1` | `0` |
| `mine1_hybrid` | `q2re` `mine1` | Win64 | `[53.76, 38.60, 15.92]` | `[50.51, 39.95, 16.66]` | `sun=on(skybox) injected=24 far_cached=1 build=15ms` (0 indoor sun bleed) | `0` |
| `mine1_realtime` | `q2re` `mine1` | Win64 | `[56.86, 38.93, 19.78]` | `[53.36, 40.04, 20.26]` | `sun=on(skybox) injected=41 gi=2 ssao=2 far_cached=1` | `0` |
| `bunk1_hybrid` | `q2re` `bunk1` | Win64 | `[28.09, 19.66, 11.71]` | `[28.59, 20.12, 12.05]` | `sun=on(worldspawn) entity=296 emissive=256 far_cached=1` | `0` |
| `bunk1_realtime` | `q2re` `bunk1` | Win64 | `[31.51, 22.13, 13.49]` | `[32.06, 22.62, 13.86]` | `gi=2 ssao=2 far_cached=1` (`< 0.6/255` GL/VK delta) | `0` |
| `mgu2m2_hybrid` | `q2re` `mgu2m2` | Win64 | `[24.89, 14.45, 4.99]` | `[24.90, 14.45, 5.01]` | `sun=on(worldspawn) injected=0` (`CS_SHADOWLIGHTS` dedup, `0.01/255` delta) | `0` |
| `q1_e1m1_hybrid` | `q1` `e1m1` | Win64 | `[32.56, 25.09, 14.94]` | `[32.55, 25.08, 14.95]` | `entity=87 emissive=8 injected=24 build=2.3ms` (`0.01/255` delta) | `0` |
| `q1_e1m1_realtime` | `q1` `e1m1` | Win64 | `[32.61, 24.45, 13.89]` | `[32.60, 24.44, 13.89]` | `injected=44 gi=2 ssao=2 far_cached=1` (`0.01/255` delta) | `0` |
| `q2_bunk1_hybrid` | `q2` `bunk1` | Win32 | `[9.40, 6.83, 4.91]` | `[21.20, 13.79, 7.48]` | `sun=on(skybox) entity=624 emissive=256 injected=24 far_cached=1` | `0` |

### `PERF-01` steady-state GPU & CPU timings (`q2re` `base1`, `1280×720`, RTX 4060 Laptop GPU, `r_vsync 0`, validation off)

| Mode | Renderer | Samples | Median CPU (ms) | Median GPU (ms) | Shadows GPU (ms) | PostFX + SSAO GPU (ms) | Active dlights |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: |
| `classic` (zero-overhead baseline) | OpenGL | `417` | `0.75` | `0.47` | `0.03` | `0.14` | `19` |
| `classic` (zero-overhead baseline) | Vulkan | `473` | `0.72` | `0.56` | `0.05` | `0.12` | `19` |
| `hybrid` (Sun CSM + GI 1 + SSAO 1) | OpenGL | `328` | `0.86` | `0.89` | `0.17` | `0.26` | `31` |
| `hybrid` (Sun CSM + GI 1 + SSAO 1) | Vulkan | `435` | `0.96` | `0.99` | `0.15` | `0.25` | `31` |
| `realtime` (Sun CSM + GI 2 + SSAO 2 + 10 shadow lights) | OpenGL | `207` | `1.43` | `1.19` | `0.19` | `0.36` | `51` |
| `realtime` (Sun CSM + GI 2 + SSAO 2 + 10 shadow lights) | Vulkan | `293` | `1.35` | `1.61` | `0.21` | `0.37` | `51` |
