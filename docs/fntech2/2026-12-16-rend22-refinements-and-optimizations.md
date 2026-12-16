# REND-22: Enhanced Effects Refinements & Optimizations (2026-12-16)

- **Date:** 2026-12-16
- **Branch / Base Commit:** `feat/enhanced-effects` (base `9b1f8e4c`)
- **Owning Roadmap Task:** `REND-22` (Unified Tiered Enhanced Effects, `r_effects_quality 0..4`)
- **Scope:** Focused audit-driven round of correctness fixes, Vulkan validation (`VUID-vkUpdateDescriptorSets-None-03047`) elimination, CPU/RAM/32-bit VA/GPU optimizations, OpenGL/Vulkan 1:1 visual parity fixes, and visual polish across the shared Enhanced Effects simulation, decals, liquid splashes, procedural atlases, OpenGL backend, Vulkan backend, and UFO:AI renderer bridge.

## Correctness, Validation & Parity Fixes

### Vulkan Validation & Render-Pass Ordering
- **Eliminated `VUID-vkUpdateDescriptorSets-None-03047` (`src/rend_vk/vk_main.c`, `src/rend_vk/vk_enhanced_fx.h/.c`):** Moved `VK_EnhancedFX_BindSceneViews()` strictly before the first render pass (`VK_RecordCommandBuffer`), writing `fr->desc_set` and UBO once per frame for Blood Decals, FX Distortion, and Enhanced FX instead of mutating a descriptor set already bound by `VK_EnhancedFX_RecordBloodDecals()` in an earlier render pass.
- **Fixed decal-only UBO/view binding when `fx_has_blood && !fx_post_pass` (`src/rend_vk/vk_main.c`):** Ensured `VK_EnhancedFX_BindSceneViews()` runs whenever `fx_has_blood || fx_post_pass` so persistent PBR blood/paint decals render with a live UBO and valid descriptor set even after all FX particles expire (`fx=0, blood_verts>0`).
- **Fixed `AlphaFront` & debug overlay ordering (`src/rend_vk/vk_entity.h/.c`, `src/rend_vk/vk_main.c`):** Split `VK_Entity_RecordAfterLiquid()` into `VK_Entity_RecordPostLiquid()` (before Enhanced FX) and `VK_Entity_RecordAlphaFront()` (after Enhanced FX, followed by `VK_Debug_RecordShowTris`/`VK_Debug_Record`), matching OpenGL's `RF_ALPHA_FRONT` / `RF_TRANSLUCENT` layering.
- **Fixed Vulkan fallback hardware depth test (`src/rend_vk/vk_enhanced_fx.c`):** Added `pipe_fx_hwdepth` (`depthTestEnable = VK_TRUE`, `depthWriteEnable = VK_FALSE`) selected whenever `depth_copy` is unavailable, matching OpenGL's `(depth_ok ? GLS_DEPTHTEST_DISABLE : 0)`.
- **Fixed Vulkan `R_LightPoint` CPU dlight double-counting (`src/rend_vk/vk_world.h/.c`, `src/rend_vk/vk_main.c`):** Added `VK_World_LightPointStatic()` (static lightgrid/lightmap + `VK_World_AdjustEntityLightColor`, excluding `VK_World_AddDynamicLightsAtPoint`) and routed `VK_R_LightPoint()` and the render-thread lightpoint cache to it, matching OpenGL's `GL_R_LightPoint()` (`!use_per_pixel_lighting()`). Eliminated 2x–3x over-bright / ACES-desaturated rocket smoke & explosion fireballs in Vulkan, restoring exact pixel-for-pixel OpenGL/Vulkan parity in both `legacy` and `linear` pipelines. Also added `IF_NO_COLOR_ADJUST` on procedural FX atlas registration in `vk_enhanced_fx.c`.

### CPU FX Simulation, Decals & Client Hooks
- **Fixed `fx_swap_remove` live-particle corruption (`src/client/enhanced_effects.c`):** When the last particle slot is removed or swapped during reverse-order simulation (`i == count - 1`), prevented stale tail overwrites and preserved live particles after slot-0 expiry.
- **Fixed legacy cvar config cache stamp invalidation (`src/renderer/enhanced_fx.c`):** Included all legacy Q2REX bridge cvars in the `R_EnhancedFX_GetConfig()` dirty-stamp check so runtime changes propagate immediately without waiting for `r_effects_quality` to change.
- **Fixed pass-scoped render telemetry (`inc/renderer/enhanced_fx.h`, `src/renderer/enhanced_fx.c`, `src/refresh/enhanced_fx_gl.c`):** Added `R_EnhancedFX_UpdatePassStat()` so FX, Distortion, and Blood Decal passes update their own counters and timings independently instead of clobbering sibling pass counts.
- **Fixed multi-lobe `CL_FX_EXPLO_PLAIN` (`src/client/enhanced_effects.c`):** Restored multi-lobe secondary fireballs and rising smoke billows for plain Q2 explosions (`>= 10` core particles + distortion wave).
- **Fixed `CL_FX_TRAIL_GIB` gore guard & `WEATHER_DROP` polarity (`src/client/enhanced_effects.c`):** Guarded gib blood trails under `r_effects_gore 0` (emitting subtle non-gore dust puffs instead) and fixed rain vs. snow velocity/streak polarity on `CL_FX_SPECIAL_WEATHER_DROP`.
- **Fixed `CL_FireSplash` & `CL_KingpinClient` hooks (`src/client/tent.c`, `src/client/effects.c`, `src/client/entities.c`, `src/client/kingpin_client.c`):** Fixed missing `#include "renderer/liquids.h"` in `tent.c`, sanitized Kingpin flamethrower/muzzle FX dispatch, and deduplicated repeated viewmodel flash transforms.
- **Fixed multi-leaf BSP face deduplication & same-kind impact decal coalescing (`src/renderer/decals.c`):** Deduplicated BSP faces spanning multiple leaves prior to vertex extraction in both impact and blood decals, and added same-kind proximity coalescing (`R_Decals_AddImpact`) while keeping cross-kind decals distinct.
- **Fixed liquid splash exit-crossing & profile hook hygiene (`src/client/liquid_splash.c`):** Passed explicit `entering` polarity to `cl_find_liquid_crossing()` and fast-pathed non-liquid entity trajectories before BSP queries.

## CPU, RAM / 32-Bit VA & GPU Optimizations

- **Zero steady-state CPU atlas RAM (`src/renderer/enhanced_fx_atlas.c`, `src/refresh/texture.c`, `src/rend_vk/vk_enhanced_fx.c`):** Added `R_EnhancedFX_Atlas_PeekGeneration()` and `R_EnhancedFX_Atlas_ReleaseCpuPixels()` so CPU RGBA buffers (`20–48 MiB` at Ultra) are freed immediately after GPU upload (`glTexImage2D` / `VK_UI_RegisterRawImage`), dropping steady-state `Atlas RAM` to **`0.00 MiB`** across Win64 and 32-bit Win32 VA. Also allowed `normal_out == NULL` in tile builders to skip unnecessary normal-atlas generation work.
- **Dedicated atlas mipmaps & samplers (`inc/refresh/refresh.h`, `src/rend_vk/vk_ui.c`, `src/rend_vk/vk_enhanced_fx.c`, `src/refresh/texture.c`):** Added `IF_MIPMAP` so procedural FX/gore/blood/decal atlases generate full trilinear mip chains on both OpenGL and Vulkan (eliminating distant shimmer/aliasing), paired with dedicated clamp-to-edge trilinear `atlas_sampler` and 4× `atlas_aniso_sampler` in Vulkan (matching OpenGL's 4× blood/decal anisotropy).
- **Redundant Vulkan depth-copy & reflection descriptor elision (`src/rend_vk/vk_main.c`, `src/rend_vk/vk_enhanced_fx.c`):** Tracked `depth_copied_current` to skip duplicate `VK_LiquidDepthCopy_Record()` blits when no alpha world geometry mutated depth, and gated reflection descriptor updates via `fr->reflect_desc_dirty`.
- **Persistent OpenGL Tier-1 VBO scratch buffers (`src/refresh/enhanced_fx_gl.c`):** Replaced per-frame `malloc`/`free` (up to `7.8 MiB/frame`) in the non-SSBO Tier-1 VBO fallback with persistent grow-on-demand scratch buffers freed on `GL_EnhancedFX_Shutdown()`.
- **Shader ALU, bandwidth & visual polish (`src/refresh/shader.c`, `src/rend_vk/shaders/vk_{enhanced_fx,fx_distortion,blood_decals}.{vert,frag}`):**
  - Premultiplied-safe `o_bloom.a = out_col.a` across both GL and VK FX & Blood Decal MRT passes so opaque smoke/soot properly occludes bloom behind it.
  - Linear HDR Paintball 2 ambient `room_l` calibration in both GL & VK Blood/Paint Decal shaders (`C5`), plus full mip-safe `textureGrad()` sampling on scrolling ribbons and flipbooks.
  - Fast 1-tap shadow compare path (`efx_shadow_page_fast`) for Ultra shadowed particles on both OpenGL and Vulkan, plus early-out procedural ring/beam clip discards before atlas/depth reads.
- **UFO:AI renderer bridge batching (`src/ufoai/client/renderer/r_fntech2.cpp`):** Reduced per-particle draw overhead and cached uniform/state setup in the UFO:AI tactical effects bridge.

## Verification & Evidence

| Check | Platform / Toolchain | Result |
| --- | --- | --- |
| SPIR-V shader validation (`python scripts/gen_vk_shaders.py --check`) | `glslang` + `spirv-opt` + `spirv-val` | **`115 / 115`** embedded modules clean across `11` headers |
| Win64 build & unit tests (`meson/build/win64-dev`) | MSVC `19.50.35724`, `/WX` (`-Dwerror=true`) | **`42 / 42`** passed (including expanded `test_refinement_regressions`) |
| Win32 x86 build & unit tests (`meson/build/win32-dev`) | MSVC `19.44.35222`, `/WX` (`-Dwerror=true`) | **`42 / 42`** passed |
| WSL2 Linux x64 build & unit tests (`meson/build/linux64-dev`) | GCC `13.3.0`, `-Wall -Werror` | All modified C/C++ units + `libfntech2_ufoai_client.a` + `enhanced_effects_tests` + `renderer_tests` compiled with `0` warnings and passed |
| Python contract & documentation suite (`python -m pytest -q`) | Python 3 / pytest | **`177 / 177`** passed |
| Live `q2re` OpenGL & Vulkan (`base1`, `1280x720` windowed, `r_colorPipeline linear`, `r_effects_quality 4`, `r_decals 1`, `r_volumetrics 2`, `r_shadows 2`) | Win64 (`fntech2.exe`, `game_x64.dll`), `gl_showerrors 2` / `VK_LAYER_KHRONOS_validation` | 1:1 pixel-matched rocket trail smoke, fireball, smoke plume, railgun helix + distortion, and 3D chaingun flash; `Atlas RAM=0.00 MiB VRAM=26.67 MiB`, **`0`** GL errors, **`0`** Vulkan VUIDs |
| Live `q2re` Vulkan Tier 0 rollback (`r_effects_quality 0`) | Win64 (`fntech2.exe`), `VK_LAYER_KHRONOS_validation` | `Atlas RAM=0.00 MiB VRAM=0.00 MiB`, **`0`** Vulkan VUIDs |
| Live `paintball2` Win32 Vulkan (`arenaball`, `r_colorPipeline linear`, `r_effects_quality 4`, `r_effects_gore 0`, `r_decals 1`) | Win32 x86 (`fntech2.exe`, `gamex86.dll`), `VK_LAYER_KHRONOS_validation` | Glossy wet blue PBR paint splatter decals verified both alongside active particles (`fx=6, blood_verts=12`) and after particle expiry (`fx=0, blood_verts=12`), `Atlas RAM=0.00 MiB VRAM=5.33 MiB`, **`0`** Vulkan VUIDs |
| Live `q1` OpenGL & Vulkan (`e1m1`, `r_colorPipeline linear`, `r_effects_quality 4`) | Win64 (`fntech2.exe`, `progs.dat`), `gl_showerrors 2` / `VK_LAYER_KHRONOS_validation` | Rocket fireball + dungeon smoke plume + embers, `Atlas RAM=0.00 MiB VRAM=21.33 MiB`, **`0`** GL errors, **`0`** Vulkan VUIDs |
| Live `heretic2` Win32 Vulkan & OpenGL (`ssdocks`, `r_colorPipeline linear`, `r_effects_quality 4`) | Win32 x86 (`fntech2.exe`, `gamex86.dll`), `gl_showerrors 2` / `VK_LAYER_KHRONOS_validation` | `Active: particles=782`, `Submitted: fx=534 distort=6`, `Atlas RAM=0.00 MiB VRAM=5.33 MiB`, **`0`** GL errors, **`0`** Vulkan VUIDs |

## Known Unrelated Finding Recorded

- Full Linux x64 linking of `fntech2` in WSL2 under GCC `13.3.0` `-Wall -Werror` currently encounters a pre-existing `[-Werror=unused-function]` error in `src/common/game_profile.cpp` lines `2117` (`ClassifyHeretic2Dir`), `2176` (`ClassifySiNDir`), `2437` (`ClassifyUfoAIDir`), and `2480` (`ClassifySoFDir`). Left untouched in this round to keep changes strictly scoped to `REND-22`.
