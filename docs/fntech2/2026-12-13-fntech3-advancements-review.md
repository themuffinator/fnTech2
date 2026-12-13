# fnTech3 Advancements Review for fnTech2

> **Development status:** Cross-engine architectural and UX review comparing sister repository [fnTech3](https://github.com/themuffinator/fnTech3) (inspected at `b2f4f37e35e5d06dadb94892c386a86c8b947131`, `GPL-2.0-or-later`) against committed fnTech2 source (`9b86708b7e50e5086ba02f48555a01d77e1a0924`, `0.1.0` development). Identifies high-value player UX, rendering, spatial audio, loading-pipeline, creator-tooling, and packaging advancements proven in fnTech3 that belong on the [fnTech2 development roadmap](ROADMAP.md), adapted cleanly to id Tech 2 / Quake 1 architecture.

## 1. Purpose and scope

fnTech2 already descends from fnTech3's architectural philosophy and has previously adopted several fnTech3 pillars:

- Immutable startup game profiles (`PROF-01`–`PROF-04`), compatibility ledger discipline, and version SSOT;
- Standalone SDL3 + Dear ImGui launcher (`src/launcher/`) with Steam/Flatpak/GOG/Heroic/Lutris/Bottles/folder drag-and-drop discovery and dedicated-server launching;
- Shared Hor+/Vert+ aspect scaling (`inc/common/aspect.h`), fnTech3-aligned input policy (`src/client/input_policy.c`), CPI/power mouse acceleration, and `inputstatus`;
- Dual OpenGL + Vulkan renderers with live switching, HDR internal float pipeline + tone mapping + auto-exposure, progressive dual-filter bloom, and per-map OpenAL Soft EFX `.environments` reverb.

Inspecting `E:\Repositories\fnTech3` through `b2f4f37e` surfaced **eight major user-facing and engineering advancements** that fnTech2 does not yet have—each applicable across fnTech2's id Tech 2 and Quake 1 profiles without carrying over id Tech 3-only concepts (such as Bezier patches or Q3 shader quirks).

## 2. fnTech3 advancements selected for fnTech2

### F1 — Seamless Window Reuse (`vid_restart fast`), Safe Alt+Tab Gamma, Per-Game Icons, Focus-Free Headless, & 32-bit VA/VRAM OOM Hardening (`CORE-04`)

- **What fnTech3 proved (`docs/DISPLAY.md`, commits `f08dae8e`, `8a4f44b9`, `ac0a415f`):**
  - **`vid_restart fast` & seamless `Alt+Enter`:** Resizes, switches windowed ↔ borderless ↔ fullscreen, and repositions the window without tearing down and recreating the OS window, automatically falling back to a full recreate only when pixel format / renderer / HDR swapchain changes require it.
  - **Safe Alt+Tab Gamma Guard:** Keeps brightness in-shader via FBO by default so desktop monitor ICC/gamma profiles are never altered; when legacy hardware gamma is explicitly requested, guarantees restoration on Alt+Tab, monitor move, renderer restart, exit, or crash, and skips RDP / broken LUT monitors automatically.
  - **High-Res Per-Game Window & Taskbar Icons (`cl_gameIcon`) & Themed System Console:** Displays each active profile's remade high-resolution emblem (`0` fnTech2 emblem, `1` remade game icon, `2` installation icon with remake fallback) on the OS window, taskbar, and Alt+Tab switcher, and applies subtle profile-colored dark styling to the dedicated-server system console.
  - **Focus-Free Windowless Testing (`com_headless 2`):** Runs graphical/runtime probes without stealing OS window focus.
  - **32-bit Virtual Address Space & VRAM OOM Hardening:** Directly critical for fnTech2's **Win32 x86** build (classic `q2`, `q2-demo`, `q2-test`, `kmq2`, `gravitybone`, `paintball2`), where 4K HD packs and 35+ MB mega-maps compete for 2–4 GiB of virtual address space—bounding staging/hunk/slab pools and degrading gracefully (automatic mip bias / slab trimming) instead of crashing with `VK_ERROR_OUT_OF_HOST_MEMORY` or allocation faults.

### F2 — fnTech3 Modern Presentation & Visibility Suite: Real OS HDR Output, Soft Particles, Interactive Liquids, Motion Blur, Full Cel Shading, Classic Static Lights/Sun CSM, & Player Highlights (`REND-08`)

- **What fnTech3 proved (`docs/DISPLAY.md`, `docs/VISUALS.md`):**
  - **True OS HDR Display Output (`r_outputBackend` / `r_hdrDisplay`):** Sends genuine HDR output to HDR monitors—Windows scRGB (`EXTENDED_SRGB_LINEAR`) & HDR10 (`HDR10_ST2084`), macOS EDR, and Wayland HDR—building directly on fnTech2's existing float HDR & tone-mapping pipeline (`gl_hdr`/`vk_hdr`) while keeping SDR screenshots and automatic SDR fallback intact.
  - **Depth-Fade Soft Particles (`r_depthFade`):** Smoothly fades smoke, explosions, fire, and sprites against the scene depth buffer where they intersect world walls and floors, eliminating hard polygon clip seams (pairing cleanly with `REND-06`'s tiered particles and working alongside MSAA).
  - **Interactive Screen-Space Liquids & Cinematic Underwater (`r_liquid`, `r_underwater`):** Adds screen-space Fresnel reflections, crisp refraction, and **dynamic player/projectile/explosion water wakes & ripples** (`r_liquidRipples`), plus an enhanced underwater view with smooth 200 ms entry/exit transitions, subtle chromatic dispersion, distance liquid-absorption fog (water/slime/lava), and vignette while keeping the HUD crisp.
  - **Optional Camera-Only Motion Blur (`r_motionBlur`, `r_motionBlurStrength`):** Subtle view-camera motion blur with fast-turn clamping, instant reset on teleport/level-change, and excluded HUD/console.
  - **Full Cel Shading (`r_celShadingSteps`, `r_celShadingWorld`):** Upgrades fnTech2's existing back-face wireframe outlines (`gl_celshading`/`vk_celshading`) with optional flat quantized model light bands (`2..8` steps), stencil outlines with separate view-weapon thickness, and depth-edge world outlines.
  - **Alpha-to-Coverage (`r_ext_alpha_to_coverage`) & Selective `r_picmipFilter`:** Anti-aliases grates, fences, and foliage cleanly under MSAA, and lets `gl_picmip` downsample world textures without blurring HUD, menus, fonts, or models.
  - **Classic-Map Static Map Lights (`maps/<map>.lights.json`), Glowing-Surface Light Proxies (`r_surfaceLightProxies`), & Outdoor Sun CSM (`r_csmShadows`):** Extends fnTech2's GPU shadowmapping beyond `q2re` `CS_SHADOWLIGHTS` to classic `q2`, `kmq2`, and `q1` maps by ingesting engine-owned derived light sidecars, glowing-surface light proxies, and cascaded outdoor sun shadows (with `0` cost when disabled in *Vanilla*/*Competitive* presets).
  - **Competitive & Accessibility Player Highlights (`cl_playerHighlight`) + View Shake Scale (`cl_viewShake`):** Client-only rim-light glow and/or stencil outline on other players in customizable team/enemy/FFA colors for multiplayer readability and low-vision accessibility, plus `cl_viewShake` (`0..1`) comfort scaling.

### F3 — Loading & Asset Pipeline Acceleration (`PERF-11`)

- **What fnTech3 designed (`docs/fntech3/roadmap/loading.md`, `LOAD-01`–`LOAD-09`):**
  - **Opt-in Load-Stage Profiler (`r_load_perf_log`):** Timed breakdown of archive I/O, image/audio decode, mipgen, GPU upload, BSP/model load, and shader/pipeline warming—complementing fnTech2's frame-time profiler (`PERF-01`).
  - **O(1) Per-Searchpath File & Extension Lookup Index:** Rebuilt on `FS_Restart` so replacement texture, glowmap, PBR companion, and `.script` probes stop triggering OS `fopen`/`stat` miss storms across `.pak`/`.pkz`/`.pk3`/`.kpf` archives.
  - **Duplicate-Free Local BSP Loading:** Shares the loaded BSP buffer between server `CM_LoadMap` and client `R_BeginRegistration` on local/SP play so large `QBSP` maps are never read and parsed twice.
  - **Cross-Map LRU Asset Retention:** Retains shared decoded images and GPU textures across level transitions (`base1 -> base2`) and map restarts with strict VRAM/RSS caps and instant invalidation on mod/FS/video restarts.
  - **KTX2 Support, GPU Mipmaps, Thread-Safe Parallel Pak I/O, & Parallel Cold Vulkan Pipeline Warming:** Extends `PERF-08`'s DDS + worker image decode with KTX2 (BCn), GPU mipmap generation (`glGenerateMipmap`/`vkCmdBlitImage`), thread-safe parallel archive decompression + audio/model precaching, and multi-threaded cold Vulkan pipeline warming (`vkMergePipelineCaches`).

### F4 — Deep Spatial Acoustic Realism: Wall Occlusion, Air Absorption, Doppler, Speaker Modes, Menu Dry Bus, & BSP Acoustic Zones (`AUD-03`)

- **What fnTech3 proved (`docs/AUDIO.md`, `code/tools/audiozones/`):**
  - **Wall, Door, & Liquid Sound Occlusion (`s_alOcclusion`, `s_alOcclusionStrength`):** Smooth ray-traced low-pass muffling of sounds behind solid walls, doors, floors, lava, and slime—offsetting explosion probes off impact normals so visible blasts stay crisp.
  - **Per-Source Air Absorption (`s_alAirAbsorption`) & Projectile Doppler (`s_doppler`):** Distance-based high-frequency rolloff via EFX and natural pitch shift on fast rockets/grenades/projectiles.
  - **Speaker Output Modes & Named HRTF Profiles (`s_alOutputMode`, `s_alHrtfId`, `s_alListHrtfs`):** Explicit `auto` / `headphones` / `speakers` / `quad` / `5.1` / `6.1` / `7.1` speaker configurations plus choosing among OpenAL Soft's installed HRTF sets.
  - **Menu & UI Sound Dry-Bus Isolation:** Guarantees menu clicks, HUD/chat notifications, and announcer voice lines never inherit room EFX reverb or underwater low-pass muffling.
  - **Offline BSP Acoustic Zone Compiler (`tools/audiozones`) & `.azb` Sound Zones:** Pre-computes room-by-room acoustic zones from map BSP geometry (shipped strictly as engine-owned sidecars in `fntech2-pkg.fnz`, with runtime ray-probe fallback for custom maps).

### F5 — In-Game 3D Dear ImGui Entity Editor (`UXLN-09`)

- **What fnTech3 proved (`docs/ENTITY_EDITOR.md`):**
  - Interactive 3D level-entity editor (`entityeditor`) rendered through Dear ImGui on both OpenGL and Vulkan (reusing fnTech2's existing `subprojects/imgui` dependency):
  - Free-fly camera, color-coded entity boxes/dots/facing arrows/target link lines, multi-select (click, Ctrl/Shift-click, drag-box, filtered `Ctrl+A`), 3D X/Y/Z gizmos, grid/surface/floor snapping (`G`/`[`/`]`/`M`/`End`), rotation (`Q`/`E`), multi-entity batch key editing, clipboard `{ "key" "value" }` copy/paste, full named Undo/Redo, validated `maps/<map>.ent` save (`Ctrl+S`), live `F5` apply/reload (local listen server + remote `rcon`), and `.ent.unsaved` crash/map-change recovery.
  - Directly pairs with `CORE-03`'s `.ent` override layer across `q2`, `q2re`, `kmq2`, `q1`, `q1re`, `aqtion`, `dday`, and `paintball2`.

### F6 — Interactive Modern Console & Pro Screenshot / Levelshot / Cubemap / FFmpeg Video Capture Suite (`UXLN-10`)

- **What fnTech3 proved (`docs/CONSOLE.md`, `docs/SCREENSHOTS.md`, commit `ac0a415f`):**
  - **Interactive Modern Console:** Live clickable & Tab/Shift+Tab-navigable **completion popup dropdown** (`con_completionPopup`) for commands, cvars, and maps; in-console mouse cursor with drag-selection in **both scrollback and input line**, drag-to-input reuse, full `Ctrl+A`/`C`/`X`/`V` + Shift-Arrow/word selection, hover-widening scrollbar, smooth animated scroll (`con_scrollSmooth`), `con_fade`, 4:3 centered console mode (`con_screenExtents`), customizable plain-shaded background, and power-user commands (`cvarMult`, `clearcvar`, `listcvars`, `listcmds`, `cl_allowConsoleChat`).
  - **Pro Screenshot & Capture Suite:** Template file naming (`r_screenshotNameFormat` with `{map}`, `{date}`, `{time}`, `{datetime}`, `{iter:4}`, `{cmd}`, `{face}`, `{type}`) across PNG/JPEG/TGA/BMP; **clipboard copy (`screenshot clipboard`)**; reproducible **`r_screenshotWriteViewpos 1`** `.txt` camera sidecars (exact `setviewpos` + color-space metadata); aspect-safe **watermarks**; smart **`screenshot levelshot`** (auto-hides HUD & view weapon, crops `4:3`/`16:9`/`1:1`, resizes); synchronized 6-face **`screenshot cubemap`**; and **built-in FFmpeg demo-to-video recording (`video`/`stopvideo`)** reusing fnTech2's existing FFmpeg linkage!

### F7 — Deterministic Engine Sidecar Package (`fntech2-pkg.fnz`), Plain-Language Player Guides, & Offline HTML Player Manual (`REL-03`)

- **What fnTech3 proved (`docs/fntech3/PACKAGES.md`, `docs/manual/README.md`, `scripts/player_manual.py`):**
  - **`fntech2-pkg.fnz` Engine Sidecar Archive:** One deterministic, fixed-timestamp, CRC-verified ZIP beside the binaries using strict `games/<profile>/<gamedir>/<qpath>` namespaces for strictly engine-owned sidecars (`maps/*.azb`, `maps/*.lights.json`, `maps/*.fog`, opt-in CRC `maps/*.ent` fixes, HUD presets)—never mounted as a general pak and mechanically audited against retail/proprietary contamination.
  - **Plain-Language Player Guides & Offline HTML Manual (`docs/manual/`):** Dedicated player-focused guides (`DISPLAY.md`, `AUDIO.md`, `CONSOLE.md`, `SCREENSHOTS.md`, `VISUALS.md`, `ENTITY_EDITOR.md`) compiled by `scripts/player_manual.py` into a responsive, dark/light-themed, searchable offline HTML `manual/` bundled in every release package with zero-broken-link enforcement.

### F8 — Unified Vulkan Path Tracing Blueprint Update (`OPT-01` refinement, kept deferred)

- **What fnTech3 proved (`docs/RAYTRACING.md`, `docs/fntech3/RTX_Q2RTX_PARITY.md`, commit `cf49c009`):**
  - Path tracing belongs **inside the single Vulkan renderer** behind `r_rt_mode 0|1` (zero extensions, memory, or frame overhead when `0`) rather than a duplicated third renderer module.
  - Supporting **both Hardware RT (`VK_KHR_ray_tracing_pipeline`/`VK_KHR_ray_query`) and Compute-Shader Binned-SAH BVH traversal (`r_rt_backend 0|1|2`)** makes path tracing viable even on **Win32 x86 builds** (where drivers hide hardware RT extensions) and non-RT Vulkan GPUs.
  - Combining PBR companion texture packs (`_n`/`_nh` parallax, `_rmo`/`_orm`/`_specGloss`, `_emissive`/`_luma`), animated emissive lights, traced liquids, Q2RTX-style adaptive camera exposure, and multi-channel variance-guided denoising with unbiased still-view accumulation gives fnTech2 a proven clean-room blueprint if `OPT-01` is later promoted.

## 3. Summary of roadmap additions

All seven new tasks are placed in [`roadmap/version-1.md`](roadmap/version-1.md#after-10) (*After 1.0*, keeping the 24-task 1.0 gate unchanged), while `OPT-01` stays deferred with its refined architectural blueprint:

| Task ID | Category Doc | Priority | Summary |
| --- | --- | --- | --- |
| **CORE-04** | [`roadmap/foundation.md`](roadmap/foundation.md) | P2 | `vid_restart fast` window reuse, safe Alt+Tab FBO gamma guard, high-res per-game `cl_gameIcon`, focus-free `com_headless 2`, and Win32 32-bit VA / VRAM OOM hardening |
| **REND-08** | [`roadmap/rendering.md`](roadmap/rendering.md) | P2 | Real OS HDR display output (scRGB/HDR10/EDR/Wayland), soft particles (`r_depthFade`), interactive screen-space liquids & cinematic underwater, camera motion blur, full cel shading, alpha-to-coverage/`r_picmipFilter`, classic static lights + Sun CSM, and Player Highlights + `cl_viewShake` |
| **PERF-11** | [`roadmap/renderer-performance.md`](roadmap/renderer-performance.md) | P2 | Loading & asset pipeline acceleration: load-stage profiler, O(1) VFS extension index, duplicate-free local BSP share, cross-map LRU retention, KTX2 + GPU mipmaps, parallel pak reader, and parallel cold Vulkan pipeline warming |
| **AUD-03** | [`roadmap/ux-audio-input.md`](roadmap/ux-audio-input.md) | P2 | Spatial acoustic realism: ray-traced wall/liquid sound occlusion, per-source air absorption, Doppler, 5.1/7.1 speaker modes & named HRTF sets, menu/UI dry-bus isolation, and offline BSP `.azb` acoustic zone compiler |
| **UXLN-09** | [`roadmap/ux-audio-input.md`](roadmap/ux-audio-input.md) | P2 | In-game 3D Dear ImGui Entity Editor (`entityeditor`) with gizmos, multi-select, undo/redo, validated `maps/<map>.ent` save, and live local/`rcon` apply across all profiles |
| **UXLN-10** | [`roadmap/ux-audio-input.md`](roadmap/ux-audio-input.md) | P2 | Interactive modern console (completion popup, mouse scrollback/input selection, smooth scroll, power commands) and pro screenshot/levelshot/cubemap/clipboard/viewpos/watermark/FFmpeg video capture suite |
| **REL-03** | [`roadmap/release.md`](roadmap/release.md) | P2 | Deterministic profile-namespaced engine sidecar package (`fntech2-pkg.fnz`), plain-language player guides, and offline HTML player manual (`scripts/player_manual.py`, `docs/manual/`) |
| **OPT-01** *(refined)* | [`roadmap/deferred-decisions.md`](roadmap/deferred-decisions.md) | Deferred | Refined blueprint adopting fnTech3's unified in-`rend_vk` path tracer (`r_rt_mode 0\|1`), dual hardware + compute-BVH tracing (including Win32 x86), PBR companion packs, and traced liquids |
