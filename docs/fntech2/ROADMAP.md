# fnTech2 development roadmap

> **Development status:** This document describes the current source tree (`0.1.0` development) and its recorded evidence, not a finished unified compatibility release. `q2-test` has passed all `4 / 4` Windows x86 gates and `q2re` has passed `6 / 8` Windows x64 gates, while full sign-off across the `1.0` core milestone and all twenty-two registered id Tech 2 profiles remains in progress. See the [compatibility ledger](COMPATIBILITY.md).

This is fnTech2's single active development plan: where each engineering track stands and what is still open. Each category's full checkpoints, acceptance conditions, and dated evidence live in its own document under [`roadmap/`](roadmap/maintaining.md), linked from its section below.

- [Maintaining the roadmap](roadmap/maintaining.md): layout rules, stable task IDs, completion estimates, and how to add, update, and close work items.
- [Baseline and dependencies](roadmap/baseline.md): pinned upstream/reference commits, behavior to preserve, and what depends on what.
- [Report and issue traceability](roadmap/traceability.md): GitHub issues and dated engineering records mapped to work items.
- [Compatibility ledger](COMPATIBILITY.md): authoritative per-profile gate matrices, evidence levels, and release sign-off across all twenty-two registered id Tech 2 profiles.

Status reconciled on 14 December 2026 against the task checkboxes, dated evidence records, and committed source (including `774bd435`, `PERF-06`–`PERF-12`, `REND-03`–`REND-04`/`REND-06`–`REND-13`, `BOT-02`, classic `q2`/`q2-demo`/`q2-test` closing `Q2DT-01`, general KMQuake2 / Lazarus `kmq2` closing `Q2CL-03` plus `Q2CL-01` Vulkan 1998 save interop & 109-map sweep and `Q2CL-02` classic mod breadth in [`2026-12-14-q2cl01-q2cl02-q2cl03-completion.md`](2026-12-14-q2cl01-q2cl02-q2cl03-completion.md), Quake 1 `Q1-02`–`Q1-07` & `q1re`/`ONL-01`, vanilla-to-modern presets + RmlUi 6.3 modern UI closing `UXLN-04`/`UXLN-05`, de facto Quake II ecosystem + multi-arch launcher dispatch closing `UXLN-03`, full `q2re`/`q2` compatibility verification in [`2026-12-12-q2re-and-q2-full-compatibility-verification.md`](2026-12-12-q2re-and-q2-full-compatibility-verification.md), the Yamagi Quake II & KMQuake2 UX scrutiny in [`2026-12-13-yamagi-kmquake2-ux-scrutiny.md`](2026-12-13-yamagi-kmquake2-ux-scrutiny.md), the sister-engine fnTech3 advancements review in [`2026-12-13-fntech3-advancements-review.md`](2026-12-13-fntech3-advancements-review.md), the holistic modern renderer architecture plan in [`2026-12-13-modern-renderer-architecture-plan.md`](2026-12-13-modern-renderer-architecture-plan.md), the peer id Tech 1/2 renderer comparison review in [`2026-12-14-peer-renderer-enhancements-review.md`](2026-12-14-peer-renderer-enhancements-review.md), and the clean-room openQ4 gap analysis in [`2026-12-14-openq4-gap-analysis.md`](2026-12-14-openq4-gap-analysis.md) adding `CORE-05`, `PERF-13`, `REND-18`–`REND-20`, `AUD-04`, `INP-03`, and `OPT-06`–`OPT-07`). Uncommitted work and other branches are not credited.

## Progress overview

| Measure | Result |
| --- | --- |
| Roadmap tasks closed | **45 / 82** (37 open) |
| Categories | 9: 0 complete, 9 partial, 0 not started; the remaining OPT decisions are not scored |
| Profile compatibility gates | Tracked in [COMPATIBILITY.md](COMPATIBILITY.md) (`q2-test` 4/4 `PASS` on Win32 x86; `q2re` 6/8 `PASS` on Win64 x64 across all 5 campaigns, weapon wheel, `SSV2` saves, KEX `2022`/`2023` + `1038` + `.mvd2` demos, and bidirectional `Q2REPRO` interop; `kmq2` `Q2CL-03` closed on Win64/Win32 across `11/11` real DLLs, `.pk3`/`.savz`/`.arena` + `levelshots/`, and OpenGL/Vulkan world+model `.script` shader parity; `q1` & `q1re` playable on Win64/Win32 OpenGL & Vulkan with `id1`/`hipnotic`/`rogue`/AD 1.80/`QuakeEX.kpf`/CSQC & `QuakeSpasm-Spiked` proto `15`/`.sav` interop; `q2` & `q2-demo` playable on Win32 x86 with full *Zaero* (20/20) & *Juggernaut* (25/25), 109/109 retail map sweep, bidirectional retail `quake2.exe` saves on both OpenGL & Vulkan & proto 34 interop, demos `26`–`34`, 25+ classic mods + opt-in `fs_allow_pk3` HD packs, MVD/GTV, and Linux `libcurl` HTTP downloads; `gravitybone`, `aqtion`, `dday`, `paintball2`, `kingpin` (1999 Demo), `heretic2`, `daikatana`, `anachronox`, `ufoai`, `sof`, and `qw` playable; `sin` assets & v14 ABI verified; `hexen2` and `hw` fixture-verified awaiting retail data) |
| Renderer performance audit | Completed 11 December 2026 ([audit](2026-12-11-renderer-performance-audit.md)); `PERF-01` baseline recorded ([baseline](2026-12-11-renderer-performance-baseline.md)) |
| [1.0 gate](roadmap/version-1.md#the-10-gate) | 16 / 24 gate tasks closed (proposed, not yet approved) |

Completion estimates are engineering judgments, accurate to about ±10 points, not measured effort; do not average them. See [completion estimates](roadmap/maintaining.md#completion-estimates).

| Category | Estimate | Closed | Main remaining work |
| --- | ---: | ---: | --- |
| [Profiles (PROF) and core runtime (CORE)](#profiles-and-core-runtime) | 100% / 85% | 4 / 4, 4 / 5 | Core 1.0 gates complete across Win64, Win32 x86, and Linux x64; post-1.0 cache/data separation (`fs_cachepath`), OS media routing, and Files & Storage menu (`CORE-05`) |
| [Initial game profiles (Q2CL/Q2DT/Q2RE/Q2MP)](#initial-game-profiles-and-compatibility) | 85% | 1 / 3, 1 / 2, 0 / 1, 0 / 1 | `q2re` physical audio/controller sign-off (`AUD-01`/`INP-01`), classic `3.05`–`3.19` installers & full manual campaigns (`Q2CL-01`), remaining external classic mods (`Q2CL-02`), and live public internet MP servers (`Q2MP-01`); `Q2CL-03` (`kmq2`) closed |
| [Quake 1 and community ecosystem (Q1)](#quake-1-and-community-ecosystem) | 92% | 6 / 7 | 1997 WinQuake interactive interop, full retail campaign playthroughs & physical audio/controller checks (`Q1-01`) |
| [Rendering architecture and parity (REND)](#rendering-architecture-and-feature-parity) | 65% | 12 / 20 | AMD & Linux driver qualification (`REND-05`); post-1.0 Hi-Z SSR & contact shadows (`REND-14`), light cookies/IES/coronas/dynamic GI (`REND-15`), extended PBR SSS/clearcoat/wetness (`REND-16`), optional 1-bounce portals/cameras (`REND-17`), blue-noise Vogel-disk PCF/lit smoke/reactive decals/LUTs (`REND-18`), CAS upscale & opt-in TAA/TAAU (`REND-19`), and model subdivision + `glTF 2.0` (`REND-20`) |
| [Renderer performance and optimization (PERF)](#renderer-performance-and-optimization) | 92% | 12 / 13 | Core `PERF-01`–`PERF-12` complete across OpenGL & Vulkan; post-1.0 progressive mip streaming, unified residency, & adaptive/per-face/dual-cube point shadows (`PERF-13`) |
| [Bots and runtime navigation (BOT)](#bots-and-runtime-navigation) | 85% | 1 / 2 | Dated `q2re`/`q2` long-duration soak & cold/warm `.fnnav` cache qualification (`BOT-01`); `BOT-02` closed across DM/TDM/CTF/Freeze Tag/Horde/Co-op, mission packs, classic `q2`/`q2-demo`, and Start Server bot UI |
| [Audio (AUD), input (INP) and UX (UXLN)](#audio-input-ui-and-launcher) | 35% / 55% / 45% | 0 / 4, 0 / 3, 3 / 10 | OpenAL listening & Linux hotplug (`AUD-01`/`AUD-02`), spatial acoustics (`AUD-03`), bounded async streaming & universal dialogue subtitles (`AUD-04`), physical gamepad/gyro sign-off (`INP-01`/`INP-02`), 1–8 kHz mouse coalescing/late look/multi-pad handover/on-screen keyboard/controller test (`INP-03`), KFont/RmlUi/ultrawide HUD (`UXLN-01`–`08`), 3D Entity/Lookdev/Profiler Editor (`UXLN-09`), and interactive console + pro capture/camera-rig suite (`UXLN-10`) |
| [Optional online services (ONL)](#optional-online-services) | 50% | 1 / 2 | Live `q1re` (`Q1-06` alignment) and `q2re` (`Q2RE-01`) cross-platform online-services qualification (`ONL-02`) |
| [Platforms (PLAT) and release (REL)](#platforms-packaging-and-release-qualification) | 45% / 35% | 0 / 2, 0 / 3 | Linux x64 graphical OpenGL/Vulkan sign-off (`PLAT-01`), 1.0 sign-off (`REL-01`), Steam Deck/macOS/ARM64 hardware runs (`PLAT-02`), target-host Flatpak/macOS `.app` & first release (`REL-02`), and `fntech2-pkg.fnz` sidecar package + offline HTML player manual (`REL-03`) |
| [Deferred decisions (OPT)](#deferred-design-decisions) | Not scored | 6 open (OPT-03 promoted to ONL) | Choose scope and budgets before any implementation |

## Priorities and sequence

**P0** establishes safety, profile isolation, and baseline measurement, **P1** closes functional, performance, and compatibility gaps in the initial product, **P2** adds broader modernization and measured quality improvements, and **P3** is optional. Each delivery increment passes through the same stages; independent workstreams run in parallel.

1. **Bootstrap and baseline**, complete: version SSOT, immutable profile catalog, dual GL/VK boundary, and static renderer audit exist (`PROF-01`, `REND-01`, `REND-02`).
2. **Isolation, correctness, and measurement**, mostly complete: installation markers, strict module/protocol walls, core pacing, and baseline/streaming renderer telemetry are closed (`PROF-02..04`, `CORE-01..02`, `PERF-01..02`); multi-vendor Linux/AMD driver qualification stays open (`REND-05`).
3. **Core game compatibility and frame-time budgets**: `PERF-03..07`, `Q2DT-01`, and `REND-03` are closed; remaining work closes `q2`/`q2-demo`/`q2re` compatibility and physical audio/controller sign-off (`Q2CL-01`, `Q2DT-02`, `Q2RE-01`, `AUD-01`, `INP-01`).
4. **Ironwail-style GPU modernization and player UX**: `PERF-08..10`, `REND-04`, `UXLN-04..05`, and `BOT-02` are closed; remaining work closes bot soak qualification, KFont/classic menu exposure, and remaining RmlUi optimization & breadth (`BOT-01`, `UXLN-01..02`, `UXLN-06..07`).
5. **Platform and release qualification**: exact engine-only packages pass Windows x64, Windows x86, and Linux x64 compatibility gates (`PLAT-01`, `REL-01`).
6. **De facto id Tech 2 ecosystem and turnkey distribution**: `CORE-03..04`, `Q2CL-03`, `PERF-11`, `REND-06..08`, `REND-13`, `UXLN-03`, `ONL-01`, and `Q1-02..07` are closed, alongside all twenty-two registered id Tech 2 profiles (`q1`, `q1re`, `qw`, `hexen2`, `hw`, `q2`, `q2-demo`, `q2-test`, `q2re`, `kmq2`, `sin`, `heretic2`, `kingpin`, `daikatana`, `sof`, `anachronox`, `gravitybone`, `tfol`, `aqtion`, `dday`, `paintball2`, `ufoai`); remaining work closes remaining external classic mods, Q2PRO multiplayer, acoustic occlusion/hotplug, gyro/Flick Stick/haptics physical sign-off, 3D Entity Editor, pro console/capture, native POSIX/Steam Deck/macOS/ARM64 qualification, and turnkey packages + `fntech2-pkg.fnz`/offline manual (`Q1-01`, `Q2CL-02`, `Q2MP-01`, `AUD-02..03`, `INP-02`, `UXLN-08..10`, `ONL-02`, `PLAT-02`, `REL-02..03`).
7. **Next-generation modern rendering & multi-core jobbing**, core complete, polish extensions open: `PERF-12`, `REND-09`, `REND-10`, `REND-11`, and `REND-12` are closed across OpenGL and Vulkan; peer- and openQ4-inspired post-1.0 extensions (`CORE-05` storage/cache UX, `PERF-13` mip streaming/residency & adaptive/per-face/dual-cube point shadows, `REND-14` Hi-Z SSR & contact shadows, `REND-15` light cookies/gobos/IES/coronas & dynamic GI, `REND-16` PBR SSS/clearcoat/wetness, `REND-17` optional 1-bounce portals/cameras, `REND-18` blue-noise Vogel-disk PCF/cutout dithering/lit smoke/reactive decals/LUTs, `REND-19` CAS upscale & opt-in TAA/TAAU, `REND-20` crease-preserving model subdivision & `glTF 2.0`, `AUD-04` bounded async streaming & universal subtitles, `INP-03` 1–8 kHz mouse coalescing/late look/multi-pad handover/on-screen keyboard/controller test, plus lookdev/profiler/camera-rig workflows in `UXLN-09`/`UXLN-10`) follow after 1.0.

Dependencies between workstreams are recorded in [delivery sequence and dependencies](roadmap/baseline.md#delivery-sequence-and-dependencies).

## The road to 1.0

Proposed 11 December 2026, awaiting project-owner approval. While fnTech2 ships all twenty-two registered id Tech 2 profiles in every build toward its full unified ecosystem vision, **fnTech2 1.0** establishes the foundational milestone: a complete, engine-only, high-performance replacement for classic Quake II (`q2` + mission packs), Quake II Demo (`q2-demo`), Quake II Test (`q2-test`), and Quake II Rerelease (`q2re`) on Windows (x64 + x86) and Linux x64, meeting every applicable gate in [`COMPATIBILITY.md`](COMPATIBILITY.md) on both OpenGL and Vulkan. 24 tasks form the 1.0 gate (16 already closed); every other open task and all sibling id Tech 2 profiles continue cleanly alongside and after 1.0. Releases keep `0.x` numbering and publish as ordinary releases (never GitHub prereleases).

Gate, open decisions, and version-number policy: [roadmap/version-1.md](roadmap/version-1.md).

## Profiles and core runtime

All four profile foundation tasks (`PROF-01`–`PROF-04`) and `CORE-01`–`CORE-04` are closed across Win64, Win32 x86 (`-Dwerror=true`, `/LARGEADDRESSAWARE`), and WSL2 Linux x64 (SDL3, native X11, and native Wayland): immutable profile catalog, deterministic archive marker probing, PE/ELF architecture & cross-profile ABI boundary checks, strict per-profile `q2proto` admission, `#20` freeze-frame lerp & renderer cvar hygiene, sub-millisecond hybrid pacing & adaptive vsync, borderless/multi-monitor windowing (`vid_display`, `cl_pause_on_unfocus`), atomic rotating quicksaves/autosaves & unified non-blocking Classic/Modern Save UI, `cl_loadpaused 0/1/2`, opt-in CRC-verified `sv_map_fixes`, per-mod delta config isolation, `vid_restart fast` window reuse & work-area clamping, FBO-first safe Alt+Tab gamma guard (`r_ignorehwgamma 1`), shared per-game `cl_gameIcon 0/1/2` & themed console, `com_headless 2`, and 32-bit VA/VRAM OOM graceful degradation ([record](2026-12-13-core-gates-closure.md)). Open post-1.0: cache/data separation (`fs_cachepath`), OS media routing, fail-closed folder commands, and in-menu Files & Storage manager (`CORE-05`).

- **CORE-05** User file accessibility, cache/data separation (`fs_cachepath`), OS media routing, and Files & Storage menu. *P2, not started.*

Closed: PROF-01, PROF-02, PROF-03, PROF-04, CORE-01, CORE-02, CORE-03, CORE-04.

Checkpoints, acceptance and evidence: [roadmap/foundation.md](roadmap/foundation.md).

## Initial game profiles and compatibility

`Q2DT-01` (`q2-test`) is closed on Windows x86 with all four compatibility gates `PASS`, and **`Q2CL-03`** (general KMQuake2 / Lazarus `kmq2` profile, generalized 32/64-bit `kmq2_proxy` across `11 / 11` real DLLs, `.pk3`/`.savz`/`.arena` + `levelshots/`, and OpenGL/Vulkan world + model `.script` shader parity) is closed across Windows x64 and x86 ([record](2026-12-14-q2cl01-q2cl02-q2cl03-completion.md)). `q2re` now has `6 / 8` compatibility gates `PASS` on Windows x64 (stock retail `game_x64.dll`, all 5 campaigns up to `35.6 MB` `QBSP`, weapon wheel + DOF, `SSV2` saves, KEX `2022`/`2023` + `1038` + `.mvd2` demos resolving `#22`, and bidirectional Protocol `1038` `Q2REPRO` interop; `Optional online services` remains `PARTIAL` pending `ONL-02`). Classic `q2` (exhaustive 109/109 retail map sweep, bidirectional retail `quake2.exe` saves on **both OpenGL and Vulkan** & Protocol `34` interop, 25+ classic community mods/expansions + opt-in `fs_allow_pk3` HD packs, `BSPX`/`QBSP` maps, live GTV/`.mvd2` round-trips, multi-protocol demo scrubbing, and Linux `libcurl` HTTP downloads) and `q2-demo` (3.20 demo subset, root-dir DLL fallback, protocols `26`–`34` demos) are playable on Windows x86.

- **Q2CL-01** Classic Quake II (`q2`) and mission packs (`xatrix`, `rogue`, `ctf`) compatibility and 3.20 interop. *P1, partial.*
- **Q2CL-02** Classic & Rerelease community mod, mega-map (`QBSP`/`BSPX`), and HD asset pack ecosystem. *P2, partial.*
- **Q2DT-02** Quake II official demo/shareware (`q2-demo`, `3.05`–`3.20`) protocol, archive, and module coverage. *P1, partial.*
- **Q2RE-01** Quake II Rerelease (`q2re`) retail `game_x64.dll`, campaigns, saves, KEX demos (`#22`), and peer interop. *P1, partial.*
- **Q2MP-01** Competitive Q2PRO multiplayer parity, modernized server browser, and demo/MVD tooling. *P2, partial.*

Closed: Q2CL-03, Q2DT-01.

Checkpoints, acceptance and evidence: [roadmap/games.md](roadmap/games.md).

## Quake 1 and community ecosystem

Retail Quake 1 (`q1`: `id1`, `hipnotic`, `rogue`, WAD2/BSP29/`2PSB`/`BSP2`/MDL/SPR/item-BSP on OpenGL & Vulkan with live switching, 64-bit-safe QuakeC v6 VM, `.dem` record/playback, retail `.sav`, and bidirectional Protocol `15`/`.sav` interop with `QuakeSpasm-Spiked` 0.93.2) landed in `b53505f9`, `Q1-02`/`Q1-03` closed mega-map limits (`32768` dynamic edicts, `4096` precaches, chunked signon, auto-promoting Protocol `15 → 666 → 999`, `BSPX`/`LIT2`/`.ent`/external textures) and Ironwail/vkQuake visual, audio, and `72 Hz` physics parity ([record](2026-12-12-q1-megamap-and-visual-parity.md)), `Q1-04` closed the extended QuakeC VM (`PR_EXT_QC_32BIT` FTE v7 16/32-bit `progs.dat` + extended opcodes), community builtins, and `effectinfo.txt` ([record](2026-12-12-q1-quakec-extensions.md)), and `Q1-05`–`Q1-07` closed live `game <mod>` switching, multi-mod stacking, `.zip`/`.pk3` archives, Mods/Maps Browsers, modern widescreen HUD & scaling, 2021 Quake Remaster parity (`q1re`, `QuakeEX.kpf`, `$qc_*` localization, `dopa`/`mg1`, live-toggleable GPU-skinned MD5 + `.lmp` glowmaps on OpenGL & Vulkan, `Q1_SVC_ACHIEVEMENT`), isolated Client-Side QuakeC (`csprogs.dat` / `EXT_CSQC` + `#232 addstat`), speedrun demo tooling (`demo_setspeed`/`pause`/`seek`/`rewind` + timer/speedo), and live NetQuake `slist` + `Q1_M_JOIN` Server Browser ([record](2026-12-12-q1-ecosystem-complete.md)). Open: 1997 `Winquake.exe` interactive interop, full campaign playthroughs, and physical audio/controller sign-off (`Q1-01`).

- **Q1-01** Retail Quake 1 (`id1`, `hipnotic`, `rogue`) baseline sign-off and 1997 WinQuake interop. *P1, partial.*

Closed: Q1-02, Q1-03, Q1-04, Q1-05, Q1-06, Q1-07.

Checkpoints, acceptance and evidence: [roadmap/quake1.md](roadmap/quake1.md).

## Rendering architecture and feature parity

The pluggable OpenGL/Vulkan boundary (`REND-01`), end-to-end `q2re` dynamic lighting and shadowmapping pipeline (`REND-02`, `#28` core), true MSAA with GLSL post-processing & Vulkan MSAA continuity (`REND-03`, `#25`), unified render scaling, supersampling (`gl_resolution_scale`, `#26`), upscale filtering, & GPU-timed OpenGL adaptive scaling (`REND-04`), optional dual-GL/VK combat & atmospheric visual FX (`REND-06`: lit BSP decals, tiered GPU particles, analytical underwater caustics, single-bounce planar reflections, and classic-`q2` dynamic-light shadowmaps), the authentic 1997 Software-Look GPU pipeline, `gl_zfix`, non-cheat `gl_znear`, & OpenGL ES 3.0 / `llvmpipe` fallback (`REND-07`), the fnTech3 modern presentation & visibility suite (`REND-08`: OS HDR output, soft particles, MSAA A2C, interactive liquid ripples, cinematic underwater, camera motion blur, full cel shading, static light sidecars, player highlights, `cl_viewShake`), true scene-referred linear HDR & modern color/gamma management (`REND-09`: `r_colorPipeline`, typed sRGB/HDR lightmaps, exact IEC EOTF/OETF, linear auto-exposure, 1-LSB dithering, HDR calibration, `.pfm` export), unified legacy + PBR materials & IBL (`REND-10`: gateable `r_pbr 0|1|2`, zero-config companion discovery, `.mat`/`.script` overrides, bounded stock synthesis, Cook-Torrance GGX + multi-scattering + Toksvig AA + distance-faded POM, split-sum BRDF LUT, skybox GGX IBL, BSPX `DELUXEMAP`, box-parallax reflection probes, `r_pbr_debug 1..6`, byte-identical `0` rollback), zero-tweak realtime modern lighting & openQ4-inspired unified shadowmapping / Sun CSM (`REND-11`: `r_lighting_mode classic|hybrid|realtime`, automatic BSP entity/emissive/Sun-sky/GI extraction, per-face/per-luxel sky-exposure roof masking, opt-in SSAO/GTAO, 128-page SSBO shadows up to 4096 px, dynamic tile-atlas hand-back, turn-steady near + cached far CSM, angular Sun PCSS, bilinear `textureGather` PCSS, `r_shadow_report`), scalable volumetric lighting & volumetric fog (`REND-12`: gateable `r_volumetrics 0|1|2`, Tier 2/3 compute 3D froxels + Tier 1 LRU-pooled half-res analytical raymarch fallback, unified global/height/underwater/noise/local fog media, exposure-preserving radiometry, `0` shadow-leak pixels, byte-identical `0` rollback), and the composable era-authentic retro hardware & display rendering suite (`REND-13`: 3dfx Voodoo2, PSX, N64, Rendition Verité, Matrox Mystique, PowerVR PCX2, NTSC/S-Video, 1998 TFT/LCD, Monochrome Amber/Green/White CRT phosphor) are closed. Open: AMD & Linux multi-vendor driver breadth (`REND-05`).

- **REND-05** Renderer correctness, Vulkan 1.0 spec compliance, and cross-platform driver breadth. *P1, partial.*
- **REND-14** Hi-Z Screen-Space Reflections (`r_ssr`, zero IBL double-counting) and Screen-Space Contact Shadows (`r_contact_shadows`). *P2, not started.*
- **REND-15** Single-TMU projected light cookies / octahedral gobo & IES photometric atlas, depth-occluded HDR coronas, and dynamic visibility-aware multi-bounce GI (`r_realtime_gi 3`). *P2, not started.*
- **REND-16** Extended PBR surface shading (Sub-Surface Scattering, Clearcoat, and dynamic outdoor weather wetness). *P2, not started.*
- **REND-17** Generalized 1-bounce render-to-texture portals, mirrors, and security cameras (`r_portals`). *P3, not started.*
- **REND-18** Blue-noise Vogel-disk shadow PCF, perforated cutout shadow dithering, environment-aware lit smoke, physically reactive decals, and scotopic / 3D strip-LUT grading. *P2, not started.*
- **REND-19** Contrast-adaptive sharpening upscale (`r_resolutionscale_filter 2`) and opt-in Halton-jittered TAA/TAAU (`r_taa`). *P2, not started.*
- **REND-20** Shape-preserving load-time model subdivision (`r_model_subdivision`) and clean-room `glTF 2.0` replacement model pipeline. *P2, not started.*

Closed: REND-01, REND-02, REND-03, REND-04, REND-06, REND-07, REND-08, REND-09, REND-10, REND-11, REND-12, REND-13.

Checkpoints, acceptance and evidence: [roadmap/rendering.md](roadmap/rendering.md).

## Renderer performance and optimization

All twelve foundational `PERF-01`–`PERF-12` roadmap tasks are closed: unified OpenGL/Vulkan `FNTECH2_PERF_JSON` telemetry ([baseline](2026-12-11-renderer-performance-baseline.md)), zero mid-frame stalls and GL persistent rings ([PERF-02](2026-12-11-perf02-stalls-and-streaming.md)), Vulkan VRAM suballocator + `VkPipelineCache` + GL binary cache + uniform blur ([PERF-03](2026-12-11-perf03-vram-caches-and-loading.md)), Vulkan PVS/areabits/frustum culling + indexed material-sorted world batching + collision-free GL buckets/static indices ([PERF-04](2026-12-11-perf04-world-culling-and-batching.md)), discard-free Early-Z + backface culling + opt-in depth pre-pass + VK MRT bloom / direct scene sampling / merged postprocess+UI / transient MSAA + lazy GL postfx / packed strides ([PERF-05](2026-12-12-perf05-earlyz-culling-and-postfx.md)), GPU-resident GL/VK shadow casting + compacted shadow frontend / static-dynamic layer reuse + double-buffered VK shadow arrays / `RG16F` 3-mip moments + planar-shadow dedup ([PERF-06](2026-12-12-perf06-shadow-gpu-and-frontend.md)), pre-multiplied `view_proj` + hardware GL `sampler2DArrayShadow` PCF + hoisted/specialized VK shadow filters + ALU/UB fixes + Ironwail-style `16×8×24` compute clustered dynamic lighting ([PERF-07](2026-12-12-perf07-shader-alu-and-clustered-lights.md)), GPU compute lightstyles + native GPU BC1–BC7 DDS passthrough + shared `R_ImageCodec` ([PERF-08](2026-12-13-perf08-lightstyles-and-bcn.md)), entity sorting + GPU instancing + bindless MDI + compute frustum/backface/Hi-Z culling ([PERF-09](2026-12-13-perf09-gpu-driven-submission.md)), double-buffered immutable frame snapshot + concurrent Vulkan shadow/world prep worker ([PERF-10](2026-12-13-perf10-render-thread-snapshot.md)), load-stage profiler + `O(1)` VFS index + shared local BSP cache + cross-map texture LRU + KTX2 + parallel archive I/O & cold VK pipeline warming ([PERF-11](2026-12-13-perf11-loading-pipeline.md)), and bounded parallel job system + truthful 4-tier `r_hw_caps_t` ladder + 32-bit VA/VRAM hardening + `glProgramKey_t` + render-graph + Tier 2+ SSBO scaling + unified `cvar_sync.c` ([PERF-12](2026-12-13-perf12-foundations.md)). Open post-1.0: progressive mip streaming, unified asset residency accounting, and adaptive/per-face/copy-free dual-cube point-shadow caching (`PERF-13`).

- **PERF-13** Progressive texture mip streaming (`r_mipStreaming`), unified `listAssetResidency` accounting, and adaptive shadow tiers / per-face & copy-free dual-cube point shadows. *P2, not started.*

Closed: PERF-01, PERF-02, PERF-03, PERF-04, PERF-05, PERF-06, PERF-07, PERF-08, PERF-09, PERF-10, PERF-11, PERF-12.

Checkpoints, acceptance and evidence: [roadmap/renderer-performance.md](roadmap/renderer-performance.md).

## Bots and runtime navigation

The clean-room runtime Recast/Detour navmesh, 3D `VolumeNav`, portal synthesis, and bot brain landed in `ff4d0fb6` with three C++ unit test suites (`bot_core_tests`, `bot_nav_tests`, `bot_combat_tests`). `BOT-02` closed gametype breadth (DM, TDM, CTF, Freeze Tag `role=thaw`, Horde Wave 1 `role=horde`, Co-op), official mission-pack (`xatrix`, `rogue`, `ctf`) and classic `q2`/`q2-demo` weapon/team support, lava-rim/replan tuning, Start Server bot controls in both `fntech2.menu` and RmlUi `multiplayer.rml`, and `bot_enable 0` / demo non-regression ([record](2026-12-14-bot02-gametype-classic-and-menu.md)). Open: dated multi-bot soak and cold/warm `.fnnav` cache qualification (`BOT-01`).

- **BOT-01** Runtime Recast/Detour navigation and bot core soak qualification. *P2, partial.*

Closed: BOT-02.

Checkpoints, acceptance and evidence: [roadmap/bots-and-nav.md](roadmap/bots-and-nav.md).

## Audio input UI and launcher

OpenAL Soft EFX reverb caching, per-map `.environments` overrides (`#9`, `#19`), `ogg_loop_count`/`ogg_ambient_track` (`#21`), the reworked input pipeline + SDL3 gamepad subsystem (`2026-12-12`), the native SDL3 + Dear ImGui `fntech2-launcher`, unified multi-arch (`win64` + `win32`) launcher dispatch with per-install Mod/Map/Skill pickers (`UXLN-03`), the vanilla-to-modern experience preset & transactional settings engine (`UXLN-04`), and the pinned MIT `RmlUi 6.3` + FreeType 2 runtime & symmetric OpenGL/Vulkan 2D geometry bridge (`UXLN-05`, plus initial `UXLN-06`/`UXLN-07` 9-screen/3-theme/Modern-HUD suite, [record](2026-12-12-rmlui-modern-ui.md)) are landed; KFont multiline line-height, `cgame.c` KFont `scale` metrics, and HUD `\n` newlines (`#11`, `#23` partial) are partially landed. Open: physical listening/HRTF/device-hotplug qualification, physical SDL3 gamepad hardware sign-off (`#27`), launcher QoL, full KFont UI/console expansion (`#23`) & classic menu exposure (`#24`), remaining RmlUi active tab/scroll & GPU SDF/worker prefetch budgets (`UXLN-06`), and save thumbnails / physical gamepad / Win32-Linux / mod overlay breadth (`UXLN-07`) before `ui_backend modern` graduates from opt-in.

- **AUD-01** OpenAL Soft spatial audio, EFX reverb, music, and device lifecycle qualification. *P1, partial.*
- **AUD-02** Live OpenAL device hotplug recovery, in-menu device/HRTF/spatial controls, and enhanced soundtrack UX. *P2, partial.*
- **AUD-03** fnTech3 spatial acoustic realism (wall/liquid occlusion, air absorption, Doppler, speaker modes, menu dry bus, `.azb` BSP acoustic zones). *P2, not started.*
- **AUD-04** Bounded async audio streaming, low-memory trimming, universal dialogue subtitles/captions, and independent dialogue volume. *P2, not started.*
- **INP-01** SDL3 gamepad and controller input support (`#27`) across gameplay and menus. *P1, partial.*
- **INP-02** Native SDL3 gyro aiming, Flick Stick, adaptive stick aiming, and combat/audio-driven haptics. *P2, partial.*
- **INP-03** High-rate mouse coalescing (`1–8 kHz`), opt-in presentation late look, multi-pad auto-handover, RmlUi on-screen keyboard, and interactive controller test panel. *P2, not started.*
- **UXLN-01** Standalone SDL3 + Dear ImGui game discovery launcher, demo browser, and QoL UX. *P2, partial.*
- **UXLN-02** Full KFont UI/HUD/console expansion (`#23`) and engine cvar/menu documentation (`#24`). *P2, partial.*
- **UXLN-06** RmlUi optimization architecture (fixed-slot active row updates, initial font warm-up, GPU SDF styling, `Com_QueueAsyncWork` prefetch, declared budgets). *P2, partial.*
- **UXLN-07** Modern RmlUi menu suite, save thumbnails, physical controller/Win32-Linux/mod overlay qualification, and optional modern HUD graduation. *P2, partial.*
- **UXLN-08** Ultrawide HUD anchoring, 4-digit/HD HUD scaling, viewmodel & vector crosshair UI, SP telemetry, and Launcher mod/companion ergonomics. *P2, not started.*
- **UXLN-09** In-game 3D Dear ImGui Entity, Lookdev & Live Profiler Editor (`entityeditor`) with live `.ent`, `.lights.json`, fog-volume, `.mat`, and residency workflows. *P2, not started.*
- **UXLN-10** Interactive modern console and pro screenshot / levelshot / cubemap / FFmpeg video & demo camera-rig suite. *P2, not started.*

Closed: UXLN-03, UXLN-04, UXLN-05.

Checkpoints, acceptance and evidence: [roadmap/ux-audio-input.md](roadmap/ux-audio-input.md).

## Optional online services

Promoted from `OPT-03` under strict `GPL-2.0-or-later` engine-only boundaries ([`ONLINE_SERVICES_ABI.md`](ONLINE_SERVICES_ABI.md)): fnTech2 exposes only a clean-room, versioned dual-slot C provider ABI and hardened quiet optional loader scoped strictly to `q1re` and `q2re`, never bundles or requires external bridge libraries, quietly blocks online features with zero synthesized success when absent, and keeps player-facing documentation silent on external bridge libraries.

- **ONL-02** Live `q1re` and `q2re` online-services verification and `Q1-06` Remaster alignment. *P2, not started.*

Closed: ONL-01.

Checkpoints, acceptance and evidence: [roadmap/online-services.md](roadmap/online-services.md).

## Platforms packaging and release qualification

Windows x64, Windows x86, and WSL2 Linux x64 (`-Dwerror=true`) builds and C/C++/Python automated test suites pass, alongside verified POSIX `0644` `game.so` discovery, audited unified Windows x64+x86 ZIP (live-booted), audited Linux x64 tarball, packaging recipes (`Flatpak`, `AppImage`, `AUR`, `Winget`, `Scoop`, macOS `.app`, `Homebrew`), ordinary draft `release.yml`, and `docs/MIGRATION.md`. Open for 1.0: full Linux x64 graphical OpenGL/Vulkan runtime sign-off, cross-platform regression breadth, and compatibility-ledger closure (`PLAT-01`, `REL-01`). Post-1.0 remaining: physical Steam Deck/macOS Apple Silicon/Linux ARM64 hardware runs (`PLAT-02`) and target-host Flatpak/macOS `.app` smoke tests & first tagged CI release (`REL-02`).

- **PLAT-01** Windows x64, Windows x86, and Linux x64 CI and runtime qualification. *P1, partial.*
- **PLAT-02** Native POSIX/64-bit game-module integration, Steam Deck, macOS (Apple Silicon), and Linux ARM64 support. *P2, partial.*
- **REL-01** Engine-only release packaging, compatibility-gate sign-off, and ordinary release verification. *P1, not started.*
- **REL-02** Turnkey cross-platform distribution channels and Yamagi / Q2PRO / KEX migration UX. *P2, partial.*
- **REL-03** Deterministic engine sidecar package (`fntech2-pkg.fnz`), plain-language player guides, and offline HTML player manual. *P2, not started.*

Checkpoints, acceptance and evidence: [roadmap/release.md](roadmap/release.md).

## Deferred design decisions

Six remaining deferred ambitions, not promised features: Vulkan hardware path tracing (`OPT-01`), additional id Tech 2 / Quake-lineage titles beyond the twenty-one registered profiles (`OPT-02`), higher-than-stock server tick rates (`OPT-04`), Weighted Blended OIT transparency (`OPT-05`), headset-free Stereoscopic 3D & OpenXR VR (`OPT-06`), and Android/iOS mobile clients (`OPT-07`; `OPT-03` promoted to `ONL-01` / `ONL-02`). Promote one into a scored task with scope, rollback, and acceptance before implementing it.

Checkpoints, acceptance and evidence: [roadmap/deferred-decisions.md](roadmap/deferred-decisions.md).
