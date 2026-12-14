# openQ4 Comprehensive Gap Analysis & Clean-Room Adoption Plan for fnTech2

> **Development status:** Architectural review and roadmap scoping comparing committed fnTech2 source (`1d642836`, `0.1.0` development) against [`themuffinator/openQ4`](https://github.com/themuffinator/openQ4) (inspected locally at `7001a61a5`). Evidence level: **`Source`** (static cross-engine capability audit). **Strict licensing boundary:** `openQ4` is `GPL-3.0` (engine) / Quake 4 SDK-EULA (game code), whereas `fnTech2` is strictly `GPL-2.0-or-later` and engine-only; this document captures **high-level architectural, UX, performance, and rendering capability patterns only — zero code imported**. No compatibility gates close from this review; selected capabilities enter [`ROADMAP.md`](ROADMAP.md) strictly as post-1.0 (`After 1.0`) tasks and deferred `OPT` decisions.

Machine-readable companion:
[`2026-12-14-openq4-gap-analysis.json`](2026-12-14-openq4-gap-analysis.json).

---

## 1. Already Adopted vs. Remaining Gaps

Earlier fnTech2 modernization work (`2026-12-12-rmlui-modern-ui.md` and `2026-12-13-modern-renderer-architecture-plan.md`) already absorbed clean-room inspirations from `openQ4` across bounded parallel jobbing (`PERF-12`), unified shadowmapping/Sun CSM stability (`REND-11`), exposure-preserving volumetric radiometry (`REND-12`), linear HDR & OS HDR calibration (`REND-09`), transactional presets (`UXLN-04`), and RmlUi retained UI budgets (`UXLN-05`/`UXLN-06`).

Inspecting `openQ4` through `7001a61a5` across **every subsystem** (rendering, memory/streaming, input, audio, storage UX, accessibility, and developer tooling) identified high-leverage capabilities not yet covered by `fnTech2` — filtered strictly against `fnTech2`'s thirteen invariants in [`AGENTS.md`](../../AGENTS.md) (19-game engine-only scope, frozen retail DLL/VM ABIs, Win32 x86 2–4 GiB VA safety, OpenGL 16-TMU floor, dual OpenGL + Vulkan parity, and zero-overhead purist/classic rollback).

---

## 2. Clean-Room Architectural Mapping to fnTech2

To avoid fragmenting the roadmap, overlapping capabilities enrich existing *Not started* tasks (`REND-15`, `UXLN-09`, `UXLN-10`) while distinct subsystems enter cohesive post-1.0 tasks (`CORE-05`, `PERF-13`, `REND-18`, `REND-19`, `REND-20`, `AUD-04`, `INP-03`) and two deferred decisions (`OPT-06`, `OPT-07`):

### 2.1 Existing Open Tasks Enriched
* **`REND-15` (Light Cookies & Gobos):** Add clean-room **IESNA LM-63 photometric light profile** parsing (`r_light_ies`, inspired by `openQ4` `REN-30`) compiling straight into `REND-15`'s single-TMU `sampler2DArray` cookie atlas (`0` extra TMUs, `0` extra Vulkan bindings).
* **`UXLN-09` (In-Game 3D Dear ImGui Entity & Lookdev Editor):** Add an opt-in **Live Developer Profiler & Asset Residency tab** (inspired by `openQ4` `TOOL-06`) graphing `FNTECH2_PERF_JSON` CPU/GPU per-pass timings, `r_shadow_report`, `r_volumetric_report`, and `PERF-13`'s unified `listAssetResidency` VRAM/RAM counters inside the same Dear ImGui OpenGL/Vulkan overlay host.
* **`UXLN-10` (Interactive Console & Pro Capture Suite):** Add **Demo Spline Camera Rigs (`camrig_*`)** for smooth keyframe/free-fly demo filming paired with FFmpeg `video` capture (inspired by `openQ4`'s `camera-rig.md`), plus subtle non-intrusive HUD capture notices suppressed while screenshots execute.

### 2.2 New Post-1.0 Roadmap Tasks

| Task ID | Category | Priority | openQ4 Inspiration | Key fnTech2 Architecture & Constraints |
| --- | --- | --- | --- | --- |
| **`CORE-05`** | Core (`foundation.md`) | `P2` | Storage Phases 1 & 2 (`d58019dbf`, `a394b75e2`) | Separate regenerable caches (`fs_cachepath`) from user saves/configs (`homedir`); route interactive screenshots/videos to OS `Pictures/fnTech2` & `Videos/fnTech2` (preserving portable mode & CLI `+set homedir` isolation); add fail-closed OS file-manager commands (`paths`, `openSaveFolder`, `openConfigFolder`, `openScreenshotsFolder`, `openVideosFolder`, `openDemosFolder`, `openLogsFolder`, `openCrashesFolder`, suppressed on dedicated servers & SteamOS Gaming Mode) and a **Files & Storage** Settings screen with native SDL3 folder picker + safe one-click cache cleaner. |
| **`PERF-13`** | Performance (`renderer-performance.md`) | `P2` | `CORE-13`, `REN-18`, `REN-20`, `REN-21` | **Progressive Texture Mip Streaming (`r_mipStreaming`)** uploading tail mips (`<= 128–256 px`) on blocking map load and streaming top mips asynchronously by camera visibility under an explicit `r_textureMemoryLimit` (critical for Win32 x86 2–4 GiB VA + 4K PBR packs + Steam Deck), backed by unified **`listAssetResidency`** accounting (textures, models, shadows, volumetrics, audio); plus **Adaptive Shadow-Map Resolution Tiers (`128..2048 px`)** with distance/radius hysteresis & `80–90%` dual-watermark VRAM auto-budgeting, **per-face (`0..5`) point-cube invalidation**, and **copy-free dual-cube static/dynamic point-shadow split (`min(staticCube, dynCube)`)**. |
| **`REND-18`** | Rendering (`rendering.md`) | `P2` | `REN-15`, `REN-17`, `REN-22`, `REN-24`, `REN-26`, `REN-27` | **Blue-Noise Void-and-Cluster & Quality Look Refinements:** Clean-room `64×64` periodic Void-and-Cluster blue-noise table (packed into a `4 KiB` GPU buffer / `TMU_BRDF_LUT` `.b/.a` so OpenGL stays strictly `<= 16` TMUs, IGN fallback on Tier 1) powering **5–9 tap golden-angle Vogel-disk shadow PCF**, upgraded `REND-09` 1-LSB dithering, and **perforated cutout shadow density dithering**; **environment-aware lit & absorbing raster smoke** (`r_smoke_lighting`, keeping fire/plasma emissive); **physically reactive surface-modifying decals** (`r_reactive_decals`: wet glossy blood + rough metalness-masking scorch/grime feeding PBR & `REND-14` SSR); and **scotopic dark adaptation + 3D-in-2D color-grading strip LUTs** (`r_hdr_scotopic`, `r_colorLut`). |
| **`REND-19`** | Rendering (`rendering.md`) | `P2` | `REN-04`, `r_resolutionScaleMode 2` | **Contrast-Adaptive Sharpening Upscale (`r_resolutionscale_filter 2`) & Opt-In Halton-Jittered TAA/TAAU (`r_taa`):** Lightweight CAS-style sharpening upscale for sub-native play on Steam Deck/iGPUs, plus strictly opt-in (`r_taa 0` default, never displacing `REND-03` hardware MSAA) temporal AA/upscaling with camera & mover velocity vectors, YCoCg neighborhood clamping, disocclusion rejection, and HUD/viewmodel crispness to eliminate sub-pixel PBR/POM/SSR shimmer. |
| **`REND-20`** | Rendering (`rendering.md`) | `P2` | `REN-14`, `CORE-14` | **Shape-Preserving Load-Time Model Subdivision (`r_model_subdivision 0\|1\|2`) & Clean-Room `glTF 2.0` (`.gltf`/`.glb`) Replacement Model Pipeline:** Crease-preserving load-time Phong subdivision (4×/16×) for legacy `MDL`/`MD2`/`MD3`/`MD5`/`SKM` models with 3D UV-seam welding (`0` cracks), top-4 normalized skinning weights, and strict base-vertex bounds/collision isolation (`0` hitbox/trace mutation); plus a permissively licensed/clean-room `.gltf`/`.glb` static & skeletal replacement model loader with native `REND-10` PBR material bindings across all 19 profiles. |
| **`AUD-04`** | Audio (`ux-audio-input.md`) | `P2` | `AUD-03`, `AUD-06`, `AUD-07` | **Bounded Async Audio Streaming, Low-Memory Trimming, Universal Dialogue Subtitles / Captions, & Independent Dialogue Volume:** Explicit aggregate audio payload/stream budgets (`s_memoryBudgetMB`, `listSounds` feeding `listAssetResidency`), worker-thread Ogg stream decoding (`s_asyncStreamDecode 1`), `SDL_EVENT_LOW_MEMORY` / 32-bit VA idle-sample trimming without cutting active voices, plus a shared playback-driven caption system (`cl_subtitles`, native hooks like *Heretic II* `H2_SVC_CAPTION_PRINT` + optional `captions/<profile>.json` sidecars, speaker labels, reading hold) and independent `s_dialogueVolume`. |
| **`INP-03`** | Input (`ux-audio-input.md`) | `P2` | `HF-03`, `HF-09`, `PAD-01`, `PAD-05`, `PAD-07` | **High-Refresh Input Hygiene & Couch/Handheld Controller Completeness:** `1–8 kHz` mouse motion report coalescing per poll cycle (`inputStats`); opt-in presentation-only **Late Look (`in_lateLook 0\|1`)** shaving ~1 tick of visual aim latency without mutating authoritative `usercmd_t`, firing traces, demos, or network packets; multi-pad **active controller auto-handover** with virtual-twin remapper guard (Steam Input / DS4Windows), SP disconnect auto-pause, and low-battery HUD notice; built-in **RmlUi On-Screen Keyboard (`ui_onScreenKeyboard`)** for controller-only saves/passwords/console; and an interactive **Controller Test Panel** (live stick deadzones, trigger bars, active-family glyphs, gyro trace, per-motor rumble test). |

### 2.3 New Deferred Decisions (`OPT`)
* **`OPT-06` — Headset-Free Stereoscopic 3D & OpenXR VR (`openQ4` `VR-01`–`09`):** Deferred pending explicit scope, HUD/viewmodel architecture across 19 profiles, and stereo frame-budget decisions.
* **`OPT-07` — Mobile & Touch Clients (Android ARM64 / iOS / iPadOS, `openQ4` `AND-*`/`IOS-*`):** Deferred because Win32 x86 native-DLL profiles cannot execute directly on ARM64 mobile (only bytecode-VM/clean-room profiles and native-compiled mods would apply).

---

## 3. openQ4 Features Explicitly Rejected (Not Appropriate for fnTech2)

| Rejected openQ4 Feature | Rationale for Exclusion |
| --- | --- |
| **Unified Single Game DLL (`CORE-07`), Quake 4 Gameplay Modes (`MP-10/11/26`, Arena Campaign), & Rigid-Body/Ragdoll Physics (`PHYS-*`)** | `fnTech2` is strictly engine-only and hosts 19 frozen retail game DLL/VM ABIs (`AGENTS.md` Invariants 4 & 8). |
| **In-Engine Full Brush/Patch Level Editor (`TOOL-01`–`04`) & `dmap`/AAS Compilers (`CORE-05`–`06`)** | The id Tech 2 / Quake 1 ecosystem is served by TrenchBroom + `ericw-tools`; `fnTech2` already generates runtime Recast/Detour navmeshes (`BOT-01`/`BOT-02`) and focuses in-engine authoring on `UXLN-09`'s 3D Entity & Lookdev Editor. |
| **Strict Retail Archive Checksum Refusal (`fs_validateOfficialPaks 1`)** | Conflicts with supporting 19 games across retail `3.05`–`3.21` editions, demos, GOG/Steam releases, and community mods. |
| **In-Engine Self-Updater (`PKG-06`)** | `fnTech2` distributes through standard OS package managers (`Winget`, `Scoop`, `Flatpak`, `AppImage`, `AUR`, `Homebrew`, GitHub Releases under `REL-02`), avoiding updater security/signing surface. |
