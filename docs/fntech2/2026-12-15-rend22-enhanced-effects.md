# REND-22: Unified Tiered Enhanced Effects (`r_effects_quality 0..4`), Distortion, PBR Wet-Blood & Impact Decals, and Wave-Coupled Liquid Splashes

- **Date:** 15 December 2026
- **Gate Closed:** `REND-22`
- **Branch:** `feat/enhanced-effects` (branched from `122470fa`)
- **Host / Hardware:** Windows 11, NVIDIA GeForce RTX 4060 Laptop GPU (`8 GiB` VRAM), Vulkan SDK `1.4.313.1`, MSVC `19.50.35724` (Win64 x64, `-Dwerror=true`), MSVC `19.44.35222` (Win32 x86, `-Dwerror=true`), plus WSL2 Ubuntu Linux GCC `13.3.0` (`-Wall -Werror`)
- **Architectures verified:** Windows x64 (`win64-dev`), Windows x86 (`win32-dev`), and WSL2 Linux x64 (`linux64-dev` `REND-22` translation units + unit tests)
- **Related records:** [2026-12-15 Unified Enhanced Effects plan](2026-12-15-enhanced-effects-plan.md), [2026-12-14 REND-14..20 modern rendering extensions](2026-12-14-rend14-to-rend20-modern-rendering-extensions.md), [2026-12-13 REND-06 & REND-07 visual FX](2026-12-13-rend06-rend07-fx-and-software-look.md)

## 1. Implemented Subsystems Across OpenGL, Vulkan & All 22 Profiles

Every subsystem below is strictly engine-only `GPL-2.0-or-later`, mirrors the 5-tier UX and rollback discipline of Enhanced Liquids (`r_liquid_quality`), ports our original Q2REX Enhanced Effects work (`89c613d`–`cdfcee6`), and upgrades it onto fnTech2's dual-renderer Linear HDR/MRT bloom, clustered lighting, shadowmapping, IBL, volumetric froxels, wave-equation liquids, `PERF-12` parallel jobs, `fs_cachepath` caching, and 22-profile architecture:

1. **Tiered Frontend, Cvar/Preset/UI Contract & Procedural Atlases (`inc/renderer/enhanced_fx.h`, `src/renderer/enhanced_fx.c`, `src/renderer/enhanced_fx_atlas.c`, `src/client/presets.c`, `src/client/ui/q2pro.menu`, `src/client/ui_rmlui/rml_runtime.cpp`):**
   - Primary archived 5-tier quality cvar `r_effects_quality` (`0` Classic strict bypass with `0 B` atlas/FX VRAM, `1` Low, `2` Medium default, `3` High, `4` Ultra), orthogonal archived toggles (`r_effects_gore 1`, `r_effects_gore_lifetime 60`, `r_team_weapon_colors 0`, `r_decals 0` / `r_decal_max 512` / `r_decal_time 30`), non-archived `modified_count`-tracked Q2REX compatibility bridges (`r_enhanced_effects*`), and console diagnostics `fx_stats` / `fx_clear`.
   - Wired across all 14 experience presets (`0` Classic locked in *Vanilla*, all 7 *Retro* hardware/CRT presets, *Low Power*, and *Competitive*; `2`/`3`/`4` across *Balanced*/*Quality*/*Ultra* with live reload-free transitions), Classic `q2pro.menu` (`effects_enhanced` subpage), and Modern RmlUi Settings right beside `r_liquid_quality`.
   - Parallel `PERF-12` synthesis of all four clean-room mathematical atlas pairs (`8×8` VFX color/normal, `4×4` gore color/normal, `4×4` PBR wet-blood decal color/normal, `4×4` multi-variant impact marks) with `v2` binary caching in `fs_cachepath` (`CORE-05`), loose/mod overrides (`textures/fntech2/{fx,decals}/` + `textures/q2rex/{fx,decals}/` fallback), automatic 32-bit Win32 VA/VRAM scaling, and live `PERF-13` `listAssetResidency` / `FNTECH2_PERF_JSON` `"enhanced_fx"` reporting.
2. **SoA Simulation, BSE Explosion Rigs, 3D Muzzle Flashes, Gore & Liquid Penetration Splashes (`inc/client/enhanced_effects.h`, `src/client/enhanced_effects.c`, `inc/client/liquid_splash.h`, `src/client/liquid_splash.c`, `src/client/predict.c`):**
   - 64-byte-aligned SoA `ParticlePool` with priority eviction, zero-alloc $O(N)$ 16-bit radix sort, spatial baked-light cache, `PERF-12` parallel tick/cull/sort with deterministic single-threaded fallback, budgeted BSP ray-trace bounces, BSE Catmull-Rom organic mushroom-cloud `ExplosionRig` with `BlastSurroundings` wall/floor/low-ceiling flattening, continuous bowtie-free `Ribbon` & `DistortRibbon`/`DistortRing` builders, attached volumetric emitters (BFG/Phalanx orbs, Ion Ripper wingtip flares + ricochet bursts, rocket/grenade plumes, Tesla lightning, Trap vortex), 13-family 3D player/monster muzzle flashes anchored to live recoiling barrels (`r_gunfov`/`cl_gun_*`/`hand` & remastered MD5 transforms), hitscan bullet tracers, arterial `BloodStream`/`CeilingDripper`/`GibTrack`/underwater blood plumes, tinted glass/forcefield impact & shatter hooks, and `func_water`/PVS-exit projectile & railgun liquid penetration splashes coupled into `R_Liquids_AddRipple` and spatially/temporally throttled `SplashSoundGate` audio.
3. **1:1 OpenGL & Vulkan GPU-Instanced VFX & Depth-Validated Distortion (`inc/renderer/program_key.h`, `src/refresh/{gl.h,texture.c,images.c,shader.c,enhanced_fx_gl.c,tess.c,main.c,profile.c}`, `src/rend_vk/{vk_enhanced_fx.h,vk_enhanced_fx.c,vk_enhanced_fx_spv.h,vk_world.h,vk_world.c,vk_main.c,vk_debug.c}`, `src/rend_vk/shaders/vk_{enhanced_fx,fx_distortion,blood_decals}.{vert,frag}`, `scripts/gen_vk_shaders.py`):**
   - All 5 primitive expansion modes (`BILLBOARD`, `VELOCITY_STRETCH`, `SURFACE_RING`, `RIBBON_SEGMENT`, `AXIS_CARD`) and 14 shading flags implemented identically across OpenGL (Tier 2/3 persistent coherent SSBO rings + Tier 1 GL 3.3 / GLES 3.0 instanced VBO fallback within `<= 16` GL TMUs) and Vulkan (`115/115` validated SPIR-V modules, premultiplied MRT bloom with zero `independentBlend`, `0` VUIDs).
   - Integrated with `REND-09` Linear HDR + selective `out_bloom` MRT emission, `PERF-07` `16×8×24` clustered dynamic lights (+ Tier 1 16-light UBO fallback), Ultra `REND-11`/`PERF-06` shadowmap & Sun CSM smoke/explosion occlusion, `REND-12` 3D volumetric froxels, Ultra `REND-15` dynamic GI injection, `REND-03` MSAA-safe resolved depth fetch, `REND-17` reflection-pass isolation, viewmodel depth-hack alignment (`0.2505 / 0.25`), grazing end-on ribbon fade, and zero-cost-skipped depth-validated refractive distortion (`SampleSceneSafe` foreground rejection + chromatic crests).
4. **Upgraded Impact Marks & Dedicated PBR Wet-Blood Decals (`inc/renderer/decals.h`, `src/renderer/decals.c` + GL/VK passes):**
   - Expanded `decals.c` to 8 multi-variant impact kinds (bullet, pellet, flechette, blaster burn, molten rail spatter, explosion, big explosion, BFG scorch) with cooling emissive glow, weapon/team tinting, static-world re-tracing, and repeat-hit coalescing.
   - Dedicated PBR wet-blood decal ring buffer & GL/VK shader featuring domain-warped floor-pool oozing, gravity-creeping wall rivulets with glistening leading meniscus beads, spatially varying edge-first drying, Beer-Lambert red & fluorescent alien absorption, tangent-space GGX wet specular, `REND-10` IBL grazing reflections, clustered dlights + Ultra shadow occlusion, `REND-14` SSR roughness coupling, and `REND-16` sky-gated outdoor rain dilution (`lm.a > 0`).
5. **Multi-Profile id Tech 2 Wiring (`src/client/{main.c,view.c,entities.c,effects.c,tent.c,kingpin_client.c,heretic2_client.c}`, `src/q1/{q1_cl_main.c,q1_cl_parse.c,qw_cl.c,h2_effects.c}`):**
   - Wired Q2/Q2RE/Xatrix/Rogue/KMQ2/Blendo/standalone-MP (`aqtion`, `dday`, `paintball2`), `q1`/`q1re`/`qw` (explosions, spikes, Shaft lightning, `Q1_MF_ROCKET`/`GRENADE`/`GIB`/`ZOMGIB` trails, muzzles, blood/gibs, liquid splashes), `hexen2`/`hw`, and commercial licensees (`kingpin`, `heretic2`, and shared `tent.c`/`effects.c` client paths) with zero ABI, wire, save, or demo divergence.

## 2. Defects Caught & Fixed During Verification

1. **Test isolation & production path coverage (`meson.build`, `src/client/enhanced_effects.c`, `tests/enhanced_effects_tests.c`):** Added `q2proto/inc` and removed `-DFNTECH2_JOBS_TEST_ONLY=1` from `enhanced_effects_tests` so unit tests exercise production cvar, atlas, and simulation paths directly.
2. **Gore-off config & atlas upgrade sizing (`src/renderer/enhanced_fx.c`, `src/renderer/enhanced_fx_atlas.c`):** Zeroed `max_blood_decals`/`gore_atlas_dim`/`blood_atlas_dim` when `gore_enabled == false`, gated `R_EnhancedFX_Atlas_Acquire()` to return `NULL` when disabled (strict `0 B` rollback), and tracked `is_mod_override` so procedural atlases regenerate cleanly on `1024 -> 2048` tier upgrades.
3. **GLSL reserved keyword `packed` (`src/refresh/shader.c`, `src/rend_vk/shaders/vk_*.{vert,frag}`):** NVIDIA OpenGL rejected local `uint packed`; renamed to `pkd` across all OpenGL and Vulkan Enhanced FX shaders and re-validated SPIR-V.
4. **Live visual refinements caught on paired Vulkan/OpenGL captures:**
   - Aligned viewmodel depth-hack threshold to fnTech2's actual `0.25` (`0.2505 / 0.25`) in both GL and VK fragment shaders.
   - Smoothed bore taper on `R_FX_TILE_FLAME_JET`/`MUZZLE_ARC` (bumping `FX_ATLAS_CACHE_VERSION` to `2u`), refined 3D muzzle flash card proportions, and fixed double `hand_sign` multiplication on `cl.weapon.muzzle.offset[1]` in `src/client/entities.c`.
   - Added grazing end-on ribbon fade (`smoothstep(0.08, 0.30, sidelen)`) across both GL and VK vertex shaders, passed consistent `drift` to segment 0, and upgraded `CL_FX_TRAIL_ROCKET`/`GRENADE` to volumetric cauliflower smoke billows + tight exhaust core.
   - Wired `Q1_MF_ROCKET`/`GRENADE`/`GIB`/`ZOMGIB` entity trails in `src/q1/q1_cl_main.c` and `src/q1/qw_cl.c` after inspecting the initial Quake 1 smoke test.
5. **Linux x64 GCC `-Wall -Werror` portability fixes (`src/renderer/enhanced_fx_atlas.c`, `src/client/enhanced_effects.c`):** Parenthesized `&&` inside `||` in `fx_gen_blood_decal_tile` (`-Werror=parentheses`) and completed `CL_EnhancedFX_SpawnGlassImpact` to emit tinted glass shards and optional energy flash using `col` (`-Werror=unused-but-set-variable`).

## 3. Automated & Live Verification Evidence

### Build & Automated Tests
- **SPIR-V shaders:** `python scripts/gen_vk_shaders.py --check` — **`115 / 115`** embedded modules validated across `11` headers.
- **Win64 x64 (`meson/build/win64-dev`, MSVC `19.50.35724`, `-Dwerror=true`):** **`42 / 42`** Meson tests passed (`enhanced_effects_tests`, `renderer_tests`, `presets_tests`, and full engine suite; `0` failures).
- **Win32 x86 (`meson/build/win32-dev`, MSVC `19.44.35222`, `-Dwerror=true`):** **`42 / 42`** Meson tests passed (`0` failures).
- **WSL2 Linux x64 (`meson/build/linux64-dev`, GCC `13.3.0`, `-Wall -Werror`):** All `REND-22` C translation units compiled cleanly (`0` warnings/errors), and **`3 / 3`** (`presets_tests`, `enhanced_effects_tests`, `renderer_tests`) passed. *(Note: full Linux `fntech2` client linking was blocked by unrelated pre-existing GCC `-Werror` findings in untouched `src/common/game_profile.cpp`, `inc/client/pickup_visibility.h`, and `inc/client/sound/sound.h` / `src/q1/q1_cl_main.c`, recorded honestly below.)*
- **Python renderer, roadmap & docs contract suites:** Full `python -m pytest -q` — **`176 / 176` passed** (including `tests/renderer_source_tests.py` `test_rend22_enhanced_effects_parity_contracts` verifying `<= 16` GL TMUs and GL/VK parity, `tests/roadmap_contract_tests.py`, `tests/generate_docs_tests.py`, and `tests/docs_links_tests.py`).

### Live Runtime Visual, Validation, Interop & Rollback Verification (`1280×720` Windowed, RTX 4060 Laptop GPU)
- **Paired Win64 `q2re` `base1` (`vid_fullscreen 0`, `r_decals 1`):**
  - **OpenGL (`gl_showerrors 2`):** `0` GL errors; live GL → VK switch clean.
  - **Vulkan (`VK_LAYER_KHRONOS_validation`):** `0` validation VUIDs (`vk_validation_final.log`: 0 lines); live VK → GL switch clean.
  - **1:1 Visual & Submission Parity:** Paired Ultra Railgun captures (`rend22_final_gl_q4_ultra_rail.png` vs `rend22_final_vk_q4_ultra_rail.png`) both submitted exact `fx=50 distort=10`, `Atlas RAM=20.00 MiB VRAM=26.67 MiB`, matching cyan plasma helix, 3D muzzle corona, and heat distortion wake; Ultra BSE rocket detonation (`rend22_final_vk_q4_ultra_rocket.png`), Classic Tier 0 comparison (`rend22_final_gl_q0_classic_rocket.png`), and Classic UI `Enhanced Effects & Gore` submenu (`rend22_final_gl_menu_enhanced_fx.png`) visually inspected and verified clean.
  - **Strict `0 B` Rollback:** Switching `r_effects_quality 0` live dropped both OpenGL and Vulkan immediately to `Atlas RAM=0.00 MiB VRAM=0.00 MiB`, `Active: 0`.
- **Win32 x86 Classic Retail `q2` (`E:\Games\q2Clean\baseq2\gamex86.dll`, Vulkan):** Loaded 32-bit retail `gamex86.dll` cleanly, verified live 32-bit VA auto-caps at Ultra (`particles=8192`, `ribbons=512`, `distort=1024`, `traces/tick=160`, `blood_decals=768` vs 64-bit `16384/1024/2048/256/1024`), and verified `0 B` Tier 0 rollback.
- **Win64 Quake 1 `q1` (`E:\Games\Quake`, `e1m1`, OpenGL):** Verified live volumetric cauliflower fireball + billowing smoke rocket plume (`Active: particles=35 ribbons=1`, `Submitted: fx=46`, `Atlas RAM=16.00 MiB VRAM=21.33 MiB`, `rend22_q1_win64_ultra_rocket.png`).

### Uncontended `PERF-01` Benchmarks (`q2re` `base1`, `1280×720`, `cl_maxfps 0`, `r_vsync 0`, RTX 4060 Laptop GPU)

| Backend | Tier (`r_effects_quality`) | Samples | Median CPU (ms) | Median GPU (ms) | Peak `fx` | Peak `distort` | Atlas RAM (MiB) | Atlas VRAM (MiB) |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| OpenGL | `0` Classic | 33 | 1.549 | 0.748 | 0 | 0 | 0.00 | 0.00 |
| OpenGL | `1` Low | 30 | 1.615 | 0.802 | 71 | 0 | 16.00 | 21.33 |
| OpenGL | `2` Medium | 29 | 1.778 | 0.777 | 119 | 1 | 16.00 | 21.33 |
| OpenGL | `3` High | 33 | 1.470 | 0.687 | 230 | 1 | 16.00 | 21.33 |
| OpenGL | `4` Ultra | 33 | 1.407 | 0.697 | 195 | 2 | 16.00 | 21.33 |
| Vulkan | `0` Classic | 34 | 1.468 | 0.904 | 0 | 0 | 0.00 | 0.00 |
| Vulkan | `1` Low | 35 | 1.761 | 0.866 | 107 | 0 | 16.00 | 21.33 |
| Vulkan | `2` Medium | 35 | 1.457 | 0.866 | 145 | 1 | 16.00 | 21.33 |
| Vulkan | `3` High | 33 | 1.239 | 0.842 | 184 | 1 | 16.00 | 21.33 |
| Vulkan | `4` Ultra | 28 | 1.777 | 0.931 | 190 | 2 | 16.00 | 21.33 |

## 4. Honest Limitations & Unrelated Observations

- **Linux x64 full client runtime:** All `REND-22` C translation units and unit tests (`presets_tests`, `enhanced_effects_tests`, `renderer_tests`) compiled and passed under WSL2 Ubuntu Linux GCC `13.3.0` (`-Wall -Werror`), while full Linux client linking hit unrelated pre-existing `-Werror` warnings in untouched files (`src/common/game_profile.cpp:2117/2176/2437/2480`, `inc/client/pickup_visibility.h:156-157`, and `inc/client/sound/sound.h:115-117` / `src/q1/q1_cl_main.c:2533` without `libavcodec`). Native bare-metal Linux GPU & AMD hardware qualification remains tracked under `REND-05` / `PLAT-01`.
