# Modern Renderer Architecture & Feature Modernization Plan

> **Development status:** Architectural research, baseline audit, and holistic modernization plan against committed fnTech2 source (`c5e1fdad978ec141fa489e61377382bbeec83108`, `0.1.0` development). Evidence level: **`Source`** (static codebase audit plus cross-engine architectural review). No roadmap tasks or compatibility gates close from this plan; every planned capability enters the [fnTech2 development roadmap](ROADMAP.md) under explicit `P2` post-1.0 tasks (`PERF-12`, `REND-09`, `REND-10`, `REND-11`, `REND-12`) with measurable performance, parity, and rollback gates.

Machine-readable companion:
[`2026-12-13-modern-renderer-architecture-plan.json`](2026-12-13-modern-renderer-architecture-plan.json).

---

## 1. Mission, design principles, and compatibility invariants

fnTech2's renderer modernization must deliver a cohesive, professional-grade modern graphics pipeline across both **OpenGL** (`src/refresh/`) and **Vulkan** (`src/rend_vk/`)—covering **zero-tweak realtime shadowmapped lighting + Sun CSM**, **full legacy + PBR materials in a true linear HDR pipeline**, **modern color/gamma management**, and **volumetric lighting & fog**—without ever compromising `AGENTS.md` Invariants 11 and 13:

1. **Broad-spectrum hardware reach (never lock any player out):** Every feature operates on an explicit four-tier hardware capability ladder spanning legacy GL 2.1 / software-GL / GLES 3.0 / Win32 x86 (2–4 GiB VA) / integrated GPUs / Steam Deck / macOS MoltenVK through high-end multi-core CPUs and discrete GPUs. Buffers and pools grow dynamically within queried VRAM/VA budgets and release when idle.
2. **Fully customizable and gateable with zero-overhead rollback:** Every subsystem has an independent master gate, granular tuning cvars, and truthful *requested vs. effective* telemetry (`gfxInfo` / `FNTECH2_PERF_JSON`). *Vanilla / Purist*, *Retro CRT*, *Low Power*, and *Competitive* presets keep all modern lighting, PBR, linear HDR, and volumetric passes disabled (`0` allocations, `0` GPU passes, byte-identical classic output).
3. **Zero game-DLL coupling and profile universality:** All eleven+ startup profiles (`q1`, `q1re`, `q2`, `q2-demo`, `q2-test`, `q2re`, `gravitybone`, `tfol`, `aqtion`, `dday`, `paintball2`, and future `kmq2`) inherit the entire modern pipeline automatically from engine-side BSP, model, texture, and `refdef_t` data—never mutating frozen game-module ABIs.
4. **Minimal or zero level-specific authoring:** Realtime lighting, Sun CSM, indirect bounce GI, PBR shading, and volumetric fog work out of the box on stock 1996–2023 retail maps and community mega-maps by harvesting data already embedded in BSP files (`entitystring`, `SURF_LIGHT`, `worldspawn`, skyboxes, baked lightmaps, `LIGHTGRID_OCTREE`, and `mtexinfo_t::step_id`), while still accepting optional non-destructive sidecar overrides (`maps/<map>.lights.json`, `.mat`, `fntech2-pkg.fnz`, and `UXLN-09`'s 3D Entity Editor).
5. **Strict clean-room `GPL-2.0-or-later` provenance:** Architectural patterns—particularly for shadowing, volumetric radiometry, HDR output, PBR math contracts, and bounded job scheduling—draw conceptual inspiration from [openQ4](https://github.com/themuffinator/openQ4) (inspected at `f171761c31731cd644eb839a5d32ce1c5ae81fc0`, `GPL-3.0` engine; **architectural reference only, zero code imported**) and sister engine [fnTech3](https://github.com/themuffinator/fnTech3) (`b2f4f37e35e5d06dadb94892c386a86c8b947131`, `GPL-2.0-or-later`), alongside public real-time graphics literature (Frostbite, DOOM 2016, Khronos glTF/PBR, IEC 61966-2-1, MikkTSpace). All fnTech2 implementations remain original clean-room `GPL-2.0-or-later` code.

---

## 2. Observed baseline audit (`c5e1fdad`) — structural blockers and existing gaps

Static source inspection of `src/refresh/`, `src/rend_vk/`, `src/renderer/`, `src/common/`, `src/q1/`, and `src/client/` establishes the exact starting state and hard architectural ceilings that must be resolved before layering modern rendering features:

### 2.1 Observed renderer ceilings (prerequisites to lift first)

| Subsystem | Observed source facts (`c5e1fdad`) | Impact on modern rendering goals |
| --- | --- | --- |
| **Threading & jobbing** | `src/common/async.c:1-118` is a single persistent `pthread_t` mutex+condvar FIFO (used mainly for PNG/JPG screenshot writes). OpenGL (`glr`, `gl_static`, `gls`, `tess`, `gl_shadow`) and Vulkan (`vk_state`, single `graphics_queue`, single `command_pool`, single primary `VkCommandBuffer`/frame slot) are 100% single-threaded. | Heavy realtime shadow culling, map-load light/tangent extraction, asset decode, and multi-pass Vulkan command recording bottleneck on one CPU core. |
| **OpenGL shader bitmask exhaustion** | `glStateBits_t` (`src/refresh/gl.h:839-900`, `uint64_t`) already consumes **55 of 64 bits** (`BIT_ULL(0)..BIT_ULL(54)`), leaving only **9 free bits** for program caching (`gl_program_cache.bin`). | Cannot encode PBR channels, linear/sRGB pipeline, lighting modes, and volumetric fog without immediate 64-bit overflow. |
| **Light & shadow capacity walls** | `MAX_DLIGHTS = 64` (`inc/refresh/refresh.h:28`); `R_LIGHT_CLUSTER` stores a fixed 64-bit `uvec2` mask (`inc/renderer/light_cluster.h:31-34`); both GL (`gl.h:1018-1019`) and VK (`vk_shadow.h:10-11`) cap `MAX_PAGES = 64` and `MAX_RESOLUTION = 1024`; `vk_shadow_uniform_t` (`vk_shadow.c:148-172`) is nearly full at the Vulkan 1.0 `16,384 B` UBO floor. | A 6-face point light uses 6 pages, so 64 pages hold at most ~10 point lights (or 1 sun + 10 lights)—far too tight for full realtime map lighting. |
| **Sun CSM & lightmap coupling** | `r_shadow_sun` defaults to `0` (`shadow_frontend.c:796-806`) with static manual direction `"0.3 0.5 -1"`, zero sky/worldspawn detection, and both GL (`shader.c:1815, 1821`) and VK (`vk_world_shadow.frag:785`, `vk_entity.frag:891`) **multiply the entire baked lightmap by `shadow_sun_factor()`**, extinguishing roofed interiors. | Sun CSM cannot be turned on safely across maps until direct sun radiance is separated from indoor/indirect lightmaps and auto-inferred from map/sky data. |
| **Non-linear (sRGB-space) rendering** | `IF_SRGB` (`refresh.h:233`) and `R_Hdr_SrgbToLinear`/`LinearToSrgb` (`hdr_params.h:269-283`) are completely unused. All textures upload as UNORM; lightmaps clamp to 8-bit UNORM; Q1 `.lit2` / `LIGHTING_E5BGR9` HDR lightmaps quantize to 8-bit in `Q1_BSP_DecodeRGB9E5` (`q1_bsp.c:1241-1256`); shading, fog, MSAA, mipmaps, and auto-exposure downsampling run in gamma space, followed by post-hoc `pow(c, 2.2)` in post-process (`vk_postprocess.frag:223-246`, `shader.c:1672-1778`). | Breaks physical PBR energy conservation, specular highlights, inverse-square falloff, volumetric scattering, and auto-exposure accuracy (Jensen's inequality). |
| **Materials, textures & tangents** | `image_t` (`images.h:57-70`) and `vk_ui_image_t` (`vk_ui.c:44-65`) support only diffuse + `_glow`; `kmq2_script.h` is model-only with zero PBR properties; `dds.c` CPU-decodes BC1–BC3 to RGBA8 (no BC4/BC5/BC6H/BC7 passthrough); zero tangent/bitangent attributes exist on BSP, MD2, MD3, or MD5 geometry. | Full PBR requires unified material descriptors, companion map discovery, GPU BCn/KTX2 compression (especially for 32-bit x86), and tangent frames. |
| **Vulkan pass rigidity & memory sizing** | 9+ pre-baked `VkRenderPass` variants (`vk_local.h:175-192`) + `VK_MAX_SCENE_PIPELINE_VARIANTS = 256` duplicated for MSAA/single-sample; `vk_alloc.c:16-18` fixes 32 MiB device / 16 MiB host slabs regardless of 32-bit VA or low VRAM; `src/refresh/surf.c:28` pins a **64 MiB static BSS `lm_buffer`**. | Adding volumetric, G-buffer/AO, and HDR output passes risks combinatorial pipeline/pass explosion and Win32 x86 VA exhaustion. |
| **Fog limitations** | Forward-only exp² fog using non-Euclidean `gl_FragCoord.z / gl_FragCoord.w`, inherited Q2RE double-`start.w` heightfog bug (`shader.c:1199-1215`, `vk_world_shadow.frag:582-595`), additive transparents erroneously brightened by fog color, no underwater distance fog, and no volumetric scattering. | Volumetric lighting and fog need physically sound depth/extinction math while preserving exact legacy behavior when disabled. |

### 2.2 Unrelated defects discovered during this audit (captured for remediation)

1. **Dead `r_shadow_res` cvar in presets (`src/client/presets.c:91, 112, 133, 154, 175, 196, 217`):** Every experience preset writes `r_shadow_res` (up to `"2048"` on Quality/Ultra), which does not exist; the live cvar is `r_shadowmap_size` (`shadow_frontend.c:780`), currently clamped to `1024` on both backends. Tracked into `PERF-12`.
2. **Fabricated discrete-GPU detection (`src/client/presets.c:701-725`):** `engine_observe_hw()` hardcodes `is_discrete_gpu = true; dedicated_vram_mib = 2048;` for every Vulkan or GL >= 3.3 device, ignoring `vk_ctx.device_type` and actual heap sizes so integrated GPUs are misclassified during auto-detect. Tracked into `PERF-12`.
3. **64 MiB unconditional static BSS `lm_buffer` (`src/refresh/surf.c:28`):** Pins 64 MiB of static virtual address space even on small maps or Win32 x86 builds where VA space is precious. Tracked into `PERF-12` (and eliminated on GPU lightstyles in `PERF-08`).
4. **Auto-exposure Jensen's inequality error (`src/refresh/shader.c:1513-1543`, `vk_postprocess.frag:172-201`):** Mipmap downsampling averages gamma-encoded pixels before `pow(scene, hdr_gamma)` linearizes the final 1×1 texel. Tracked into `REND-09`.
5. **AgX hardcoded `pow(2.2)` roundtrip (`inc/renderer/hdr_params.h:147-149`, `shader.c:1462`, `vk_postprocess.frag:78`):** Converts AgX output with hardcoded `2.2` before re-encoding with `1 / hdr_gamma` instead of exact IEC sRGB EOTF/OETF. Tracked into `REND-09`.
6. **Q1 HDR `.lit2` / `LIGHTING_E5BGR9` truncation (`src/q1/q1_bsp.c:1241-1256`):** Immediately quantizes HDR lightmaps down to 8-bit RGB on load. Tracked into `REND-09`.
7. **Fragmented cvar synchronization (`shadow_frontend.c`, `texture.c`, `images.c`, `main.c`, `vk_ui.c`, `vk_world.c`):** Six+ ad-hoc `var->changed` chains bypass `src/renderer/cvar_sync.c` (capped at 256 links/nodes), risking callback clobbering as new rendering cvars are added. Tracked into `PERF-12`.

---

## 3. Holistic five-track modernization blueprint

The modernization executes in five ordered, independently gateable tracks—one foundational **Engine & Renderer Hardening** track (`PERF-12`) followed by four vertically integrated **Rendering Capability** tracks (`REND-09` through `REND-12`). Each track ships with OpenGL & Vulkan parity, unit/contract tests, `PERF-01` GPU/CPU budgets, and exact zero-cost rollback.

```mermaid
flowchart TD
    P12["PERF-12: Job System, Hardware Tiers, Render Graph & Ceiling Removal"]
    R09["REND-09: True Linear HDR Pipeline & Modern Color/Gamma"]
    R10["REND-10: Unified Legacy + PBR Materials, Tangents & IBL"]
    R11["REND-11: Zero-Tweak Realtime Lighting & openQ4-Inspired Shadowing/CSM"]
    R12["REND-12: Scalable Volumetric Lighting & Volumetric Fog"]

    P12 --> R09
    P12 --> R10
    P12 --> R11
    R09 --> R10
    R09 --> R11
    R10 --> R11
    R09 --> R12
    R11 --> R12
```

---

### Track 0 (`PERF-12`) — Bolstering the Engine & Renderers: Parallel Job System, Hardware Tiering & Structural Hardening

Before adding expensive modern shading passes, fnTech2 must establish professional-grade CPU concurrency, truthful hardware adaptation, and clean renderer abstractions.

#### 0.1 Portable Bounded Parallel Job System (`inc/common/jobs.h`, `src/common/jobs.c`)
Clean-room `GPL-2.0-or-later` design informed by openQ4's `idJobSystem` lifecycle and safety guarantees:
- **Worker Pool & Determinism:** Replaces/upgrades `src/common/async.c`'s single worker thread with a bounded N-worker pool (`jobs_enable 0|1`, `jobs_deterministic 0|1`, `jobs_threads 0` auto = `clamp(hw_cores - 1, 1, 32)`, `jobs_queue_capacity 64`). Dedicated servers (`fntech2.ded`) default to `jobs_deterministic 1` (zero idle threads); `jobs_enable 0` or `jobs_deterministic 1` executes every admitted list inline in exact submission order for deterministic testing and single-core fallback.
- **Safety & Scheduling Contracts:**
  - Fixed pre-reserved list/job/dependency storage before workers start (zero hot-path heap growth); explicit retryable `JOB_SUBMIT_QUEUE_FULL` saturation (never silently drops work).
  - Chronological-only list dependencies (a list may depend only on already-submitted lists -> dependency cycles are structurally unrepresentable).
  - Three priorities (`LOW`, `NORMAL`, `HIGH`) with **starvation-preventing scheduling age** promotion; pure condition-variable sleeps (zero spin-waits); cooperative cancellation tokens polled by long jobs.
  - Per-worker scratch linear arenas for lock-free temporary allocations, plus `Sys_ReleaseFreeHeapMemory()` (`malloc_trim(0)` on glibc Linux after level loads, preventing multi-arena worker RSS creep observed in openQ4's Linux map-cycle tours).
  - Console diagnostics & self-tests: `jobsStats`, `jobsSelfTest` (`jobsSelfTest PASS v1`), and verified shutdown quiescence (`jobsShutdown PASS v1 initialized=0 queued=0 running=0`) joining all workers before renderer/VFS/network teardown.
- **Primary Engine & Renderer Consumers:**
  - **Map-load parallelism** (powering `PERF-08` & `PERF-11`): parallel pak/archive decompression, BCn/KTX2/PNG/JPG decode, tangent-space baking, BSP entity/surface-light extraction, and cold Vulkan pipeline warming (`vkMergePipelineCaches`).
  - **Per-frame renderer frontend parallelism**: parallel frustum/PVS culling, entity sorting/bone-matrix skinning prep, **shadow view-caster fan-out** across active lights & CSM cascades (`shadow_frontend.c`), volumetric light/fog volume culling, and **Vulkan multi-threaded secondary `VkCommandBuffer` recording** using per-worker `VkCommandPool`s for heavy shadow and world/entity batches (coordinating directly with `PERF-10`'s double-buffered immutable `r_frame_snapshot_t`).

#### 0.2 Four-Tier Hardware Capability Ladder & 32-bit/Low-Spec Protection
- **Truthful `r_hw_caps_t` & `engine_observe_hw()` fix:** Query real GPU adapter class (`discrete` / `integrated` / `cpu_software`), VRAM budgets (`VK_EXT_memory_budget`, `vkGetPhysicalDeviceMemoryProperties`, GL `NVX_gpu_memory_info` / `ATI_meminfo`), 32-bit vs. 64-bit process VA cap, and API extensions. Fix `presets.c`'s dead `r_shadow_res` -> `r_shadowmap_size` and fabricated `is_discrete_gpu = true / 2048 MiB` fallback.
- **Explicit Tier Contract (`r_renderTier`: `auto` | `legacy` | `baseline` | `modern` | `gpu_driven`)** reported clearly in `gfxInfo`:
  - **Tier 0 (`legacy`):** GL 1.1–2.1 fixed-function (`legacy.c`), CPU `llvmpipe`/WARP. Classic LDR only; all modern paths cleanly declined with explicit reason.
  - **Tier 1 (`baseline`):** GL 3.2/3.3 Core, GLES 3.0, constrained Vulkan 1.0 / older iGPUs (no compute shaders or SSBOs required). Supports linear HDR, legacy + basic PBR, 64-light UBO lighting, PCF/VSM shadows, and Tier 1 analytical half-res volumetric raymarch.
  - **Tier 2 (`modern`):** GL 4.3+ / GLES 3.1+ / Vulkan 1.0+ Compute. Unlocks SSBO 256+ light tables, expanded 3D compute clustered lighting, full openQ4-inspired shadow atlas & CSM, full PBR + IBL/probes, and 3D compute froxel volumetrics.
  - **Tier 3 (`gpu_driven`):** GL 4.5+ DSA/Bindless & Vulkan 1.2/1.3+ (`VK_EXT_descriptor_indexing`, `VK_KHR_dynamic_rendering`, optional async compute/transfer queues). Unlocks bindless PBR textures (`PERF-09`), MDI/compute culling, async compute overlap for light clustering + froxels, multi-threaded secondary command recording, and native OS HDR10/scRGB output.
- **Win32 x86 (32-bit VA) & Low-VRAM Hardening:** Replace the 64 MiB static BSS `lm_buffer` (`surf.c:28`) with dynamic map-sized allocation; scale `vk_alloc.c` slabs (`8 MiB` device / `4 MiB` host on 32-bit or <= 2 GiB VRAM vs. `32/16 MiB` on 64-bit discrete GPUs); enforce strict VRAM ceilings on shadow/volumetric/PBR pools with automatic idle reclamation after 30 s.

#### 0.3 Lifting Core Renderer Structural Ceilings
- **OpenGL `glProgramKey_t`:** Replace the nearly exhausted 64-bit `glStateBits_t` shader hash key (`55 / 64` bits used) with a versioned, fixed-width `glProgramKey_t` struct (clean hash/compare + bumped `gl_program_cache.bin` header) and modular GLSL include blocks shared structurally with Vulkan shaders.
- **Lightweight Render-Graph & Transient Target Pool (GL & VK):** Introduce a minimal zero-allocation per-frame pass graph managing transient color/depth/volumetric/AO attachments with lifetime aliasing, LRU eviction (eliminating openQ4-style pool overflow under dynamic resolution scaling), batched Vulkan image barriers, and optional `VK_KHR_dynamic_rendering` (retaining Vulkan 1.0 `VkRenderPass` cache as baseline fallback).
- **SSBO Light / Shadow / Cluster Scaling:** On Tier 2+, move light records (`256–1024` active lights), shadow page descriptors (`128–256` pages/tiles up to `2048–4096 px` within VRAM budgets), and clustered light indices (`uvec4[2]` 256-bit masks or compact per-cluster index lists + counts) out of the 16 KiB `vk_shadow_uniform_t` UBO into SSBOs, retaining the exact 64-light / 64-page UBO path for Tier 1.
- **Unified Cvar Sync:** Route all fragmented `var->changed` chains through `src/renderer/cvar_sync.c` (raising/growing its 256-entry cap dynamically).

---

### Track 1 (`REND-09`) — Modern Color Management & True Scene-Referred Linear HDR Pipeline

Physically-based shading, accurate light attenuation, energy-conserving bloom, and volumetric scattering require mathematically linear light from texture fetch to final display encoding—while classic players retain an exact display-referred mode.

1. **Gateable Color Pipeline (`r_colorPipeline`: `legacy` | `linear`):**
   - `legacy` (default in *Vanilla*, *Retro CRT*, *Low Power*, *Competitive*): Preserves today's exact display-referred sRGB-space rendering and classic overbright behavior with zero regression.
   - `linear` (auto-selected when PBR, realtime lighting, or linear HDR is active): Executes all lighting, material shading, fog, volumetric scattering, MSAA resolve, and bloom in scene-referred linear light inside `RGBA16F` (or `R11G11B10F` on bandwidth-constrained iGPUs).
2. **Typed Texture Color Spaces & Linear Mipmaps:**
   - Wire `IF_SRGB` across OpenGL (`GL_SRGB8_ALPHA8`, `GL_COMPRESSED_SRGB_ALPHA_*`) and Vulkan (`VK_FORMAT_R8G8B8A8_SRGB`, `VK_FORMAT_BC*_SRGB_BLOCK`) for albedo, sky, emissive, and UI textures; keep normal, ORM/roughness/metallic/AO, height, and LUT data strictly linear UNORM.
   - Perform CPU/GPU mipmap downsampling in linear space (or preserve pre-authored linear-filtered mip chains from BCn DDS/KTX2 via `PERF-08`/`PERF-11`).
3. **Linear Lightmaps & Native HDR Lightmap Preservation:**
   - Decode classic 8-bit BSP/`.lit` lightmaps via exact IEC sRGB-to-linear (or selectable Q2 gamma compatibility `r_lightmapDecode`) without 8-bit clipping.
   - Preserve Q1 `.lit2` and BSPX `LIGHTING_E5BGR9` HDR lightmaps natively (`GL_RGB9_E5` / `VK_FORMAT_E5B9G9R9_UFLOAT_PACK32`, with FP16 fallback) instead of quantizing to 8-bit in `Q1_BSP_DecodeRGB9E5`.
4. **Exact IEC 61966-2-1 Transfer, Tone Mapping & Fixed Auto-Exposure:**
   - Replace hardcoded `pow(2.2)` across GL and VK shaders with exact piecewise IEC sRGB EOTF/OETF (`R_Hdr_SrgbToLinear`/`LinearToSrgb`), fixing AgX's `pow(2.2)` double-roundtrip mismatch.
   - Retain all four tone mappers (`ACES`, `AgX`, `Khronos PBR Neutral`, `Extended Reinhard`) operating strictly on linear HDR radiance.
   - Replace gamma-space mipmap auto-exposure with a **linear log-luminance pyramid / weighted histogram** (eliminating the Jensen's inequality bug), adding center weighting, percentile clamping, and instant adaptation resets on map load, teleport, camera snap, or color-domain switch (informed by openQ4's exposure generation guards).
5. **Consistent Display Gamma, Grading, Output Dithering & OS HDR Display Output:**
   - Keep `r_gamma` (`vid_gamma` alias) in-shader by default (never mutating OS desktop ICC/gamma ramps, coordinated with `CORE-04`), ensuring consistent behavior across world, screen polyblends, and optional UI (`r_gamma_ui 0|1`).
   - Add subtle 1-LSB triangular/blue-noise quantization dithering (`r_outputDither 1`) before final 8-bit/10-bit encode to eliminate dark gradient banding in shadows and volumetric haze.
   - Coordinate directly with `REND-08` subpoint (1) to present true wide-dynamic-range signals to HDR monitors (**Windows scRGB `R16G16B16A16_SFLOAT` / `EXTENDED_SRGB_LINEAR`**, **Vulkan HDR10 `A2B10G10R10` / `HDR10_ST2084` + `VK_EXT_hdr_metadata`**, **macOS EDR**, **experimental Linux Wayland HDR**), keeping HUD/menus cleanly pinned to `r_hdrOutputPaperWhite`, screenshots always cleanly tone-mapped to SDR (plus optional diagnostic linear `.pfm` export), and exposing an interactive **HDR Calibration Screen** (`r_hdrOutputCalibration 1|2`, inspired by openQ4's VK-08 calibration screen) in Settings.

---

### Track 2 (`REND-10`) — Unified Legacy Materials + Full PBR & IBL Pipeline

Legacy id Tech 2 / Quake 1 materials and modern PBR materials must coexist seamlessly in the same world and frame—allowing players to run pure classic art, community HD/PBR packs (Q2RTX, Q2XP, Q1 PBR, custom mods), or optional procedural enhancement on stock textures.

1. **Unified Material Registry (`inc/renderer/material.h`, `src/renderer/material.c`):**
   - Replaces ad-hoc `image_t::texnum2` / `vk_ui_image_t::glow_image` with a backend-neutral `r_material_t` table shared by OpenGL and Vulkan.
   - **100% Legacy Material Parity:** Preserves `.wal`/`.pcx`/WAD2 palettes, animated textures, `_glow` / Q1 fullbright `.lmp`, `SURF_WARP` / `SURF_FLOWING` / `SURF_TRANS33` / `SURF_TRANS66` / `SURF_ALPHATEST` / `SURF_SKY`, Paintball 2 `hr4/`, and full KMQuake2/Blendo `.script` waves, scrolls, turbulence, envmaps, and blend modes.
   - **Gateable PBR Mode (`r_pbr 0|1|2`):**
     - `0` — Off (pure legacy shading, `0` companion probes, `0` extra VRAM).
     - `1` — Authored PBR packs & `.mat`/`.script` materials only (zero guesswork on stock textures).
     - `2` — Authored PBR + optional **bounded heuristic PBR synthesis** for stock textures without companion packs (parallelized at map load via `PERF-12` jobs), guided by surface flags (`SURF_WARP`, `SURF_LIGHT`, `SURF_SLICK`) and existing material footstep IDs (`mtexinfo_t::step_id`: metal, concrete, wood, glass, dirt, snow, water) with conservative roughness/metallic clamps so stock art gains crisp depth without looking wet or plastic.
2. **Zero-Config PBR Companion Discovery & Material Authoring:**
   - Auto-discovers community naming conventions (accelerated by `PERF-11`'s O(1) VFS extension index):
     - Normal/Height: `_n`, `_norm`, `_normal`, `_bump` (auto height-to-normal), `_nh` (normal+height); supports XYZ, RG/BC5 Z-reconstruction, and GL/DX normal-Y convention overrides.
     - Surface Data: packed `_orm` / `_rmo` / `_arm` / `_mrao`, or separate `_rough`/`_roughness`, `_metal`/`_metallic`, `_ao`/`_occ`, and legacy `_spec`/`_gloss` (converted and packed into a single runtime ORM texture at load, reducing sampler slots—informed by openQ4's `packORM`).
     - Emission: `_glow` / `_luma` / `_emissive` decoded as linear HDR emission feeding bloom directly.
   - Supports `.mat` JSON/text material definitions (including sidecars in `fntech2-pkg.fnz`) and PBR extensions to `.script` (`roughness`, `metallic`, `normalScale`, `ao`, `emissiveScale`, `parallaxScale`, `ior`, `alphaCutoff`, `twoSided`).
   - Coordinates with `PERF-08` & `PERF-11` native GPU BC4/BC5/BC6H/BC7 DDS & KTX2 passthrough so full PBR packs remain lightweight on 4 GiB GPUs and 32-bit x86 builds.
3. **Tangent-Space Generation Across All Geometry:**
   - **BSP World & Inline Bmodels:** Derive Gram-Schmidt orthogonalized `vec4 tangent` (handedness in `.w`) from `mtexinfo_t::axis[0..1]` + face/smooth `bsp->normals`, packed compactly (`SNORM10_10_10_2` or `RGBA16_SNORM`), with zero-memory `dFdx/dFdy` cotangent fallback on constrained Tier 1 / 32-bit paths.
   - **MD2 / MD3 / MDL / SKM / MD5 Entities:** Job-parallelized MikkTSpace-compatible `vec4 tangent` computation at registration, interpolated/skinned alongside normals in GPU vertex shaders.
4. **Physically-Based Shading Kernel & Legacy Coexistence:**
   - Shared GL/VK mathematical contract (clean-room `GPL-2.0-or-later`, informed by openQ4's `PBRMath.h` & Khronos PBR):
     - Cook-Torrance GGX NDF, Height-Correlated Smith-GGX Visibility, Schlick Fresnel, **multiple-scattering energy compensation** (preventing rough-metal energy loss), and **Toksvig / geometric specular anti-aliasing** (folding filtered normal variance into GGX roughness to kill distant specular shimmer).
     - Optional **Parallax Occlusion Mapping (`r_parallax 0|1|2`)** with distance fade and self-shadowing when height maps are present.
     - Multi-bounce AO (Jimenez et al.), specular occlusion (Lagarde & de Rousiers), and horizon occlusion against vertex normals.
     - **Legacy↔PBR Irradiance Continuity:** Normalize display-referred legacy lights/lightmaps via `pi * sRGBToLinear(L)` so an authored PBR surface placed next to a classic legacy surface agrees in base brightness with no jarring seams.
5. **Indirect Lighting & Image-Based Lighting (IBL):**
   - Precomputed `RGBA16F` split-sum BRDF LUT + skybox GGX prefiltered specular cubemap.
   - **BSPX `DELUXEMAP` / `LIGHTINGDIR` support** in `bsp.c` and `q1_bsp.c` when compiled into maps, with automatic directional reconstruction from lightmap gradients + dominant local lights when absent.
   - **Zero-Tweak Indirect Probes:** Auto-synthesize per-area/per-cluster low-order SH irradiance directly from existing BSP lightmaps / `LIGHTGRID_OCTREE` via load-time jobs, plus optional local **box-parallax reflection probes** (auto-placed per BSP area or authored, LRU atlas-resident with smooth overlap fading—informed by openQ4's `ModernSpecularProbeAtlas`).

---

### Track 3 (`REND-11`) — Zero-Tweak Realtime Modern Lighting Mode & openQ4-Inspired Unified Shadowmapping / Sun CSM

This track delivers true realtime shadowmapped lighting across every id Tech 2 and Quake 1 map without requiring hand-edited per-map light files, while upgrading fnTech2's already-capable shadow frontend (`PERF-06`/`PERF-07`) with proven production shadowing techniques inspired by openQ4.

#### 3.1 Gateable Lighting Modes (`r_lighting_mode`: `classic` | `hybrid` | `realtime`)
1. **`classic` (Vanilla / Retro / Low Power / Competitive default):** Pure baked lightmaps + optional classic/Q2RE `CS_SHADOWLIGHTS` dynamic lights (current fast path, `0` extra overhead).
2. **`hybrid` (Balanced / Quality modern default):** Retains baked lightmaps as rich indirect/ambient GI while adding physically shaded, shadowmapped **outdoor Sun CSM** + major local/dynamic lights without double-lighting or darkening interiors:
   - **Solving `shadow_frontend.c:797`'s roof-darkening blocker:** At map load (parallelized via `PERF-12` jobs), compute a lightweight per-face/vertex **sky-exposure mask** (testing visibility toward the inferred sun/sky hemisphere) so roofed interiors have `sky_exposure == 0` and keep 100% of their indoor baked lamp lighting intact, while sunlit exterior surfaces cleanly separate indirect sky ambient from shadowed additive direct sun!
3. **`realtime` (Full Realtime Modern Lighting — Opt-in / Ultra / Modern Realtime):** Evaluates every significant level light, emissive surface, dynamic projectile/muzzle/flashlight, and outdoor Sun CSM as real clustered PBR lights with full shadowmapping, paired with automatic indirect GI bounce.

#### 3.2 Zero-Tweak Automatic Map-Light, Sun & Indirect-GI Pipeline (`src/renderer/map_lights.c`)
All steps execute deterministically during map registration on `PERF-12` job workers (with optional disk caching):
1. **Automatic BSP Entity Light Extraction:** Parses `bsp->entitystring` across `q1`, `q1re`, `q2`, `q2-demo`, `q2-test`, `q2re`, `kmq2`, and standalone mods for `light*` entities (point lights, `target` -> `info_null` spotlights with `_cone`/`_focus`, `_color`, `light`, `wait`/`delay`/`_falloff`, and live `style` linked directly to `fd->lightstyles[]`). Deduplicates automatically against `q2re` `CS_SHADOWLIGHTS` by proximity/owner ID so Rerelease maps never double-spawn lights.
2. **Automatic `SURF_LIGHT` & Emissive Surface Coalescing:** Reads Q2 `SURF_LIGHT` brush faces (`texinfo->c.value` emission + average diffuse/glow color + face area & normal) and Q1 emissive/lava/light surfaces, spatially coalescing coplanar/adjacent faces (e.g., ceiling light fixtures, lava trenches) into compact oriented hemisphere/area-proxy lights offset safely along the surface normal (4–8 units) to prevent self-shadowing.
3. **Automatic Zero-Tweak Sun & Sky Inference (`r_sun_auto 1`):**
   - Precedence: (a) optional user cvar / `maps/<map>.lights.json` sidecar (`REND-08`/`REL-03`/`UXLN-09`) -> (b) BSP `worldspawn` `_sun` / `_sun_mangle` / `_sun_angle` / `_sun_color` / `_sun_light` / `sunlight` keys -> (c) **automatic skybox cubemap luminance-centroid extraction** (`R_SetSky`) clamped above a minimum elevation angle so outdoor maps with zero `_sun` keys still receive natural matched sunlight & sky hemisphere ambient!
   - Maps with zero `SURF_SKY` faces (purely indoor bases/dungeons) automatically disable directional sun CSM with zero wasted passes.
4. **Automatic Indirect GI Bounce (`r_realtime_gi 0|1|2`):**
   - Because classic Quake maps depend heavily on `qrad3` radiosity bounce, pure direct lighting would crush corners black.
   - `r_realtime_gi 1` (default in `realtime` mode): Automatically harvests low-frequency indirect bounce irradiance from the map's existing baked lightmap (low-pass residual) and/or `LIGHTGRID_OCTREE` (synthesizing a compact 3D irradiance grid from lightmaps where `LIGHTGRID_OCTREE` is absent), modulated by opt-in **Screen-Space Ambient Occlusion (`r_ssao`, GTAO/HBAO)** and material AO.
   - `r_realtime_gi 2` (optional Tier 2/3): Adds lightweight dynamic 1-bounce light injection from moving dynamic lights (rockets, flashlights, switchable lights) into the coarse irradiance grid.

#### 3.3 openQ4-Inspired Professional Shadowing Architecture (Clean-Room `GPL-2.0-or-later`)
Upgrades `src/renderer/shadow_frontend.c`, `src/refresh/shadow.c`, and `src/rend_vk/vk_shadow.c` with battle-tested techniques proven in openQ4's shadowmapping audits (`shadowmapping-audit-2026-11-27.md`, `shadowmapping-outdoor-terrain.md`):
- **Dynamic Tile Atlas & Budget Fairness:**
  - Unify multi-resolution shadow storage into a dynamically subdivided tile atlas / SSBO-backed page table (`128–256` pages, up to `2048–4096 px` on Tier 2/3) with **largest-first tile hand-back** whenever a cascaded sun halves to fit the atlas.
  - **Framerate-independent residency window** (scaled in seconds against a 60 Hz reference so high-refresh 240–480 Hz displays never evict static shadow caches on quick glances) and **30-second idle VRAM release** when shadows or point shadows are turned off.
  - Scale cache pool budgets cleanly with configured tile resolution (bounded by queried VRAM and Win32 x86 VA limits), plus **fairness aging** so secondary priority-throttled lights cannot starve indefinitely.
- **Outdoor Sun CSM Precision & Stability:**
  - **Source-plane frustum clipping** (`w > lightNearW`) before fitting cascade bounds, eliminating upward-look cascade collapse (`mixed-w-signs`).
  - **Crop-space guard bands** sized in each cascade's own texels (filter radius + 0.75 + normal offset), markedly sharpening Cascade 0/1 texel density near the player.
  - **Unclamped vertex-to-fragment view-depth interpolation** preventing cascade-selection seams on large floor triangles extending behind the near plane.
  - **Turn-steady near cascades (`r_shadow_csm_stable_cascades`, default `2`):** Rotation-invariant bounding spheres snapped on a fine 8-step/doubling logarithmic ladder eliminate rotational shadow swimming on the closest 2 cascades while keeping far cascades tight.
  - **Cached whole-light far cascade (`r_shadow_csm_far_map 1`):** Final cascade slot caches the static whole-map / far-coverage projection (reusing static scenery across frames) with a per-pixel outer-5% crop blend from the last fitted cascade—eliminating distant outdoor shadow pop-out.
  - **Angular-size Sun PCSS (`r_shadow_sun_angle`, default `1.0°`):** Physically-scaled directional penumbra proportional to `blocker_gap * tan(sun_angle / 2)` per cascade instead of point-light `gap / blockerDepth`.
- **Point / Spot Precision & Performance:**
  - **Ray-plane intersection slope-aware point-shadow bias** across cube-face seams, eliminating repeating acne stripes on sloped terrain and curved geometry.
  - **Bilinear `textureGather` PCSS** (Vulkan & GL 4.0+) eliminating soft-penumbra stipple, plus **reusing the blocker search's center probe** inside PCF (saving 1 texture fetch per lit pixel).
  - **Pre-filter zero-radiance early-out:** Evaluate light attenuation, spot cone, and `N·L` before executing shadow filtering.
  - **Offscreen animated caster shadow-volume culling** (with quarter-second live-window hysteresis so resting bodies still cleanly join static shadow caches).
  - **Parallel shadow execution & diagnostics:** Fan out shadow-view caster culling across `PERF-12` workers, record Vulkan shadow passes in parallel secondary command buffers, and expose full telemetry via `r_shadow_report` and `FNTECH2_PERF_JSON`.

---

### Track 4 (`REND-12`) — Scalable Volumetric Lighting & Volumetric Fog

Delivers atmospheric god rays, shadowed sunbeams, flashlight cones, lamp halos, height fog, underwater light shafts, and local fog volumes across both OpenGL and Vulkan—scalable from Tier 1 GPUs to high-end Tier 3 systems while strictly avoiding the "milky room washout" pitfall.

1. **Dual-Tier Scalable Pipeline (`r_volumetrics`: `0` off | `1` analytical raymarch | `2` 3D compute froxels):**
   - **`r_volumetrics 2` (Tier 2/3 Compute — GL 4.3+ / Vulkan Compute):**
     - **3D Frustum-Aligned Froxel Grid (`RGBA16F`):** Quality ladder (`Low` `80×45×48`, `Medium` `120×68×64`, `High` `160×90×96`, `Ultra` `160×90×128`) aligned to exponential depth slices matching `PERF-07`/`PERF-12`'s clustered light grid.
     - **Pass 1 (`vol_density.comp`):** Injects global haze, **physically-correct exponential height fog** (isolating legacy Q2RE's double-`start.w` formula to `r_volumetrics 0`), **underwater volume absorption/scattering** (distinct water/slime/lava optical profiles), optional animated 3D noise turbulence (`r_volumetric_noise`), and oriented local fog volumes (calibrated edge feathering; dark/black absorbing fog excluded from glow).
     - **Pass 2 (`vol_scatter.comp`):** Samples the shared clustered light SSBO and shadow maps / Sun CSM to inject shadowed in-scattering with **Henyey-Greenstein phase** (`r_volumetric_anisotropy`), stabilized via **temporal jittered reprojection** (`r_volumetric_temporal 1`) with disocclusion/velocity clamping so moving doors, projectiles, and flashlights never smear.
     - **Pass 3 (`vol_integrate.comp`):** Front-to-back analytical Beer-Lambert segment integration (`(S - S * exp(-sigma_t * ds)) / max(sigma_t, eps)`), producing exact energy-conserving `(scattered_radiance, transmittance)`.
     - **Pass 4 (Opaque & Transparent Application):** Single bilateral depth-aware composite over the opaque scene (preserving skybox clarity and preventing thin viewmodel/railing halos), PLUS **direct 3D froxel sampling in transparent/particle fragment shaders** so glass, water, smoke, and additive beams integrate physically inside fog & light shafts (simultaneously fixing additive-transparent fog brightening!).
   - **`r_volumetrics 1` (Tier 1 Compatibility Fallback — GL 3.2/3.3 / GLES 3.0 / low-VRAM, informed by openQ4's `draw_volumetric.cpp`):**
     - Zero compute shaders or 3D textures required: half/quarter-res LRU-pooled `RGBA16F` scatter target (pooled per viewport extent so mirrors/subviews/dynamic-res never reallocate), analytical 6-plane light-frustum ray clipping, 8–16 jittered steps sampling existing shadow maps, and bilateral 3×3 depth-aware upsample.
2. **Exposure-Preserving Radiometry (Informed by openQ4's 5 December 2026 Volumetric Audit):**
   - **48-unit near-camera ramp** (`smoothstep(0, 48, dist)`) eliminating close-up flashlight/muzzle backscatter veiling.
   - **Monotonic per-channel soft saturation ceilings** (`L * (1 - exp(-x / L))`) separating hero shadow-casting lights (`r_volumetric_light_limit`), unshadowed fill/bounce lights (`r_volumetric_fill_limit`), and combined per-view haze (`r_volumetric_total_limit`) so densely lit rooms retain classic contrast while sunlit shafts and door-beam reveals stay vivid.
   - **Two-octave multi-scattering transmittance** (`0.65 * exp(-sigma*d) + 0.35 * exp(-0.25*sigma*d)`) keeping dense fog luminous rather than muddy black.
   - **Diagnostic Modes & Zero-Cost Rollback:** `r_volumetric_debug 0|1|2` (off / shadowed scatter alone / unshadowed reference to verify zero light-leak through occluded walls), plus `0` allocations and byte-identical rollback when `r_volumetrics 0`.

---

## 4. Customizability, preset matrix, and cross-track coordination

Every new capability integrates directly into `src/client/presets.c` (`UXLN-04`), classic menus (`fntech2.menu`), and the modern RmlUi Settings UI (`UXLN-06`/`UXLN-07`) under transactional 15-second Keep-or-Revert safety:

| Experience Preset | `r_colorPipeline` | `r_pbr` | `r_lighting_mode` | Shadowmaps & CSM | `r_volumetrics` | Target Hardware / Player |
| --- | --- | --- | --- | --- | --- | --- |
| **Vanilla / Purist** | `legacy` | `0` | `classic` | Off (`0`) | `0` | 1996–1998 purists; any GPU incl. Tier 0 |
| **Retro CRT / Software (1997)** | `legacy` | `0` | `classic` | Off (`0`) | `0` | Authentic retro presentation (`REND-07`) |
| **Low Power** | `legacy` | `0` | `classic` | Off (`0`) | `0` | Old laptops, SBCs, GLES 3.0, battery play |
| **Competitive** | `legacy` | `0` | `classic` | Off (`0`) | `0` | Max FPS, minimal visual clutter |
| **Balanced** | `linear` (HDR) | `1` (packs) | `hybrid` | 1024 px PCF, auto CSM | `0` (opt-in `1`) | Modern iGPUs (Iris Xe, Steam Deck), mid-range GPUs |
| **Quality** | `linear` (HDR) | `1` (or `2`) | `hybrid` | 2048 px PCF/EVSM, stable CSM | `1` / `2` (Medium) | Mainstream discrete GPUs (RTX/RDNA/Arc) |
| **Ultra / Remastered** | `linear` (HDR + OS HDR opt-in) | `2` (full + POM/IBL) | `realtime` | 2048 px PCSS/atlas, full CSM + GI | `2` (High/Ultra) | Modern high-end discrete GPUs & multi-core CPUs |

### Coordination with existing roadmap tasks (zero duplication)

- **`REND-03`–`REND-05` (1.0 Gate):** Remain untouched prerequisites; `PERF-12` and `REND-09`–`REND-12` sit in *After 1.0* (`version-1.md`).
- **`REND-06` (KMQuake2 FX):** Lit decals, tiered particles, caustics, and planar mirrors read from `REND-09`'s linear HDR target, `REND-11`'s clustered/shadowmapped lights, and `REND-12`'s 3D froxel fog automatically.
- **`REND-07` (1997 Software-Look & GLES 3.0):** Anchors Tier 0/1 of `PERF-12`'s capability ladder.
- **`REND-08` (fnTech3 presentation & visibility):** Subpoint (1) (OS HDR display output) plugs directly into `REND-09`'s scene-referred linear HDR & calibration pipeline; subpoint (5) (`maps/<map>.lights.json` sidecars & Sun CSM) serves as the optional override layer atop `REND-11`'s zero-tweak automatic BSP light/sun extraction.
- **`PERF-08`–`PERF-11`:** `PERF-12`'s bounded job system directly powers `PERF-08` async BCn decode, `PERF-10` immutable render-thread frame snapshots, and `PERF-11` parallel pak/asset/pipeline warming; `PERF-09` bindless textures + MDI directly accelerate `REND-10` PBR material binding and `REND-11` realtime shadow/world draws on Tier 3 GPUs.
- **`OPT-01` (Deferred Vulkan path tracing):** If promoted later, `OPT-01` directly reuses `REND-09`'s linear HDR/color pipeline, `REND-10`'s unified PBR material registry & tangent/BCn assets, and `REND-11`'s automatic BSP/emissive light extraction (`map_lights.c`).

---

## 5. Summary of roadmap additions

All five tasks are placed in [`roadmap/version-1.md`](roadmap/version-1.md#after-10) (*After 1.0*, keeping the 24-task 1.0 gate unchanged):

| Task ID | Category Doc | Priority | Summary |
| --- | --- | --- | --- |
| **PERF-12** | [`roadmap/renderer-performance.md`](roadmap/renderer-performance.md) | P2 | Portable bounded parallel job system (`jobs.c`), multi-threaded renderer frontend & Vulkan secondary command recording, truthful 4-tier hardware capability ladder & `engine_observe_hw()`/`r_shadowmap_size` preset fixes, 32-bit VA/VRAM slab & `lm_buffer` hardening, GL `glProgramKey_t`, lightweight GL/VK render-graph, SSBO light/shadow/cluster scaling, and unified `cvar_sync.c` |
| **REND-09** | [`roadmap/rendering.md`](roadmap/rendering.md) | P2 | True scene-referred linear HDR pipeline (`r_colorPipeline legacy\|linear`), typed `IF_SRGB` uploads & linear mipmaps, preserved native HDR Q1 `.lit2`/`LIGHTING_E5BGR9`, exact IEC sRGB EOTF/OETF (fixing AgX & `pow(2.2)`), linear log-luminance auto-exposure (fixing Jensen's inequality), unified display gamma & 1-LSB dithering, and OS HDR10/scRGB output + calibration screen coordination with `REND-08` |
| **REND-10** | [`roadmap/rendering.md`](roadmap/rendering.md) | P2 | Unified legacy + PBR material registry (`r_pbr 0\|1\|2`), zero-config community PBR companion discovery & ORM packing, `.mat`/extended `.script` authoring, bounded heuristic stock PBR synthesis (`step_id`/surface flags), job-parallelized BSP & MD2/MD3/MDL/SKM/MD5 tangents, shared GL/VK energy-compensated GGX + Toksvig AA + POM kernel, `DELUXEMAP`, and split-sum IBL / auto-synthesized irradiance & box-parallax reflection probes |
| **REND-11** | [`roadmap/rendering.md`](roadmap/rendering.md) | P2 | Gateable `r_lighting_mode classic\|hybrid\|realtime`, zero-tweak automatic BSP entity/emissive-surface/sun-sky light ingestion (`map_lights.c`), sky-exposure roof-masking & automatic indirect GI bounce + optional SSAO/GTAO, and openQ4-inspired shadowing overhaul (dynamic tile atlas w/ hand-back, rate-independent residency & idle release, source-plane clipping, crop-texel guards, turn-steady near CSM + cached whole-light far cascade, angular Sun PCSS, ray-plane point bias, bilinear `textureGather` PCSS, early-out, offscreen live caster culling, fairness aging, `r_shadow_report`) |
| **REND-12** | [`roadmap/rendering.md`](roadmap/rendering.md) | P2 | Scalable volumetric lighting & volumetric fog (`r_volumetrics 0\|1\|2`): Tier 2/3 compute 3D froxel volume (`Low`–`Ultra`, temporal reprojection, Beer-Lambert integration, bilateral opaque composite, direct 3D froxel sampling on transparents/particles), Tier 1 half-res analytical raymarch fallback (GL 3.2/3.3/GLES 3.0), unified global/physically-correct height/underwater/3D-noise/oriented-volume fog media, and openQ4-informed exposure-preserving radiometry (48-unit near ramp, light/fill/total soft ceilings, two-octave multi-scattering, `r_volumetric_debug`) |
