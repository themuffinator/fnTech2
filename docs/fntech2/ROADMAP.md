# fnTech2 development roadmap

> **Development status:** This document describes the current source tree (`0.1.0` development) and its recorded evidence, not a finished unified compatibility release. `q2-test` has passed all `4 / 4` Windows x86 gates and `q2re` has passed `7 / 8` Windows x64 gates, while full sign-off across the `1.0` core milestone and all twenty-two registered id Tech 2 profiles remains in progress. See the [compatibility ledger](COMPATIBILITY.md).

This is fnTech2's single active development plan: where each engineering track stands and what is still open. Each category's full checkpoints, acceptance conditions, and dated evidence live in its own document under [`roadmap/`](roadmap/maintaining.md), linked from its section below.

- [Maintaining the roadmap](roadmap/maintaining.md): layout rules, stable task IDs, completion estimates, and how to add, update, and close work items.
- [Baseline and dependencies](roadmap/baseline.md): pinned upstream/reference commits, behavior to preserve, and what depends on what.
- [Report and issue traceability](roadmap/traceability.md): GitHub issues and dated engineering records mapped to work items.
- [Compatibility ledger](COMPATIBILITY.md): authoritative per-profile gate matrices, evidence levels, and release sign-off across all twenty-two registered id Tech 2 profiles.

Status reconciled on 15 December 2026 against the task checkboxes, dated evidence records, and committed source (including `774bd435`, `PERF-06`–`PERF-13`, `REND-03`–`REND-04`/`REND-06`–`REND-20`, `AUD-01`–`AUD-04`, `BOT-01`–`BOT-02` ([BOT-01](2026-12-15-bot01-soak-qualification.md)), `ONL-01`–`ONL-02` ([ONL-02](2026-12-15-onl02-online-services-qualification.md)), `CORE-05` ([CORE-05](2026-12-15-core05-files-and-storage.md)), `INP-03` ([INP-03](2026-12-15-inp03-input-hygiene-and-controller-ux.md)), `UXLN-06` ([UXLN-06](2026-12-15-uxln06-rmlui-optimization-budgets.md)), `UXLN-08` ([UXLN-08](2026-12-15-uxln08-hud-crosshair-launcher-ux.md)), classic `q2`/`q2-demo`/`q2-test` closing `Q2DT-01`, general KMQuake2 / Lazarus `kmq2` closing `Q2CL-03` plus `Q2CL-01` Vulkan 1998 save interop & 109-map sweep and `Q2CL-02` classic mod breadth in [`2026-12-14-q2cl01-q2cl02-q2cl03-completion.md`](2026-12-14-q2cl01-q2cl02-q2cl03-completion.md), Quake 1 `Q1-02`–`Q1-07` & `q1re`/`ONL-01`, vanilla-to-modern presets + RmlUi 6.3 modern UI closing `UXLN-04`/`UXLN-05`, de facto Quake II ecosystem + multi-arch launcher dispatch closing `UXLN-03`, full `q2re`/`q2` compatibility verification in [`2026-12-12-q2re-and-q2-full-compatibility-verification.md`](2026-12-12-q2re-and-q2-full-compatibility-verification.md), the Yamagi Quake II & KMQuake2 UX scrutiny in [`2026-12-13-yamagi-kmquake2-ux-scrutiny.md`](2026-12-13-yamagi-kmquake2-ux-scrutiny.md), the sister-engine fnTech3 advancements review in [`2026-12-13-fntech3-advancements-review.md`](2026-12-13-fntech3-advancements-review.md), the holistic modern renderer architecture plan in [`2026-12-13-modern-renderer-architecture-plan.md`](2026-12-13-modern-renderer-architecture-plan.md), the peer id Tech 1/2 renderer comparison review in [`2026-12-14-peer-renderer-enhancements-review.md`](2026-12-14-peer-renderer-enhancements-review.md), and the clean-room openQ4 gap analysis in [`2026-12-14-openq4-gap-analysis.md`](2026-12-14-openq4-gap-analysis.md)). Uncommitted work and other branches are not credited.

## Progress overview

| Measure | Result |
| --- | --- |
| Roadmap tasks closed | **63 / 82** (19 open) |
| Categories | 9: 4 complete, 5 partial, 0 not started; the remaining OPT decisions are not scored |
| Profile compatibility gates | Tracked in [COMPATIBILITY.md](COMPATIBILITY.md) (`q2-test` 4/4 `PASS` on Win32 x86; `q2re` 7/8 `PASS` on Win64 x64 across all 5 campaigns, weapon wheel, `SSV2` saves, KEX `2022`/`2023` + `1038` + `.mvd2` demos, bidirectional `Q2REPRO` interop, and fail-closed optional online services; `kmq2` `Q2CL-03` closed on Win64/Win32 across `11/11` real DLLs, `.pk3`/`.savz`/`.arena` + `levelshots/`, and OpenGL/Vulkan world+model `.script` shader parity; `q1` & `q1re` playable on Win64/Win32 OpenGL & Vulkan with `id1`/`hipnotic`/`rogue`/AD 1.80/`QuakeEX.kpf`/CSQC, `QuakeSpasm-Spiked` proto `15`/`.sav` interop, and `q1re` online `PASS`; `q2` & `q2-demo` playable on Win32 x86 with full *Zaero* (20/20) & *Juggernaut* (25/25), 109/109 retail map sweep, bidirectional retail `quake2.exe` saves on both OpenGL & Vulkan & proto 34 interop, demos `26`–`34`, 25+ classic mods + opt-in `fs_allow_pk3` HD packs, MVD/GTV, and Linux `libcurl` HTTP downloads; `gravitybone`, `aqtion`, `dday`, `paintball2`, `kingpin` (1999 Demo), `heretic2`, `daikatana`, `anachronox`, `ufoai`, `sof`, and `qw` playable; `sin` assets & v14 ABI verified; `hexen2` and `hw` fixture-verified awaiting retail data) |
| Renderer performance audit | Completed 11 December 2026 ([audit](2026-12-11-renderer-performance-audit.md)); `PERF-01` baseline recorded ([baseline](2026-12-11-renderer-performance-baseline.md)) |
| [1.0 gate](roadmap/version-1.md#the-10-gate) | 17 / 24 gate tasks closed (proposed, not yet approved) |

Completion estimates are engineering judgments, accurate to about ±10 points, not measured effort; do not average them. See [completion estimates](roadmap/maintaining.md#completion-estimates).

| Category | Estimate | Closed | Main remaining work |
| --- | ---: | ---: | --- |
| [Profiles (PROF) and core runtime (CORE)](#profiles-and-core-runtime) | 100% / 100% | 4 / 4, 5 / 5 | All `PROF-01`–`PROF-04` and `CORE-01`–`CORE-05` gates complete across Win64, Win32 x86, and Linux x64 (including `fs_cachepath` cache/data separation, OS media routing, and Files & Storage UI) |
| [Initial game profiles (Q2CL/Q2DT/Q2RE/Q2MP)](#initial-game-profiles-and-compatibility) | 85% | 1 / 3, 1 / 2, 0 / 1, 0 / 1 | `q2re` physical controller sign-off (`INP-01`), classic `3.05`–`3.19` installers & full manual campaigns (`Q2CL-01`), remaining external classic mods (`Q2CL-02`), and live public internet MP servers (`Q2MP-01`); `Q2CL-03` (`kmq2`) closed |
| [Quake 1 and community ecosystem (Q1)](#quake-1-and-community-ecosystem) | 92% | 6 / 7 | 1997 WinQuake interactive interop, full retail campaign playthroughs & physical audio/controller checks (`Q1-01`) |
| [Rendering architecture and parity (REND)](#rendering-architecture-and-feature-parity) | 95% | 19 / 20 | Physical AMD GPU & native Linux x64 driver qualification (`REND-05`); all `REND-01`–`REND-04` and `REND-06`–`REND-20` gates closed across OpenGL & Vulkan |
| [Renderer performance and optimization (PERF)](#renderer-performance-and-optimization) | 100% | 13 / 13 | All `PERF-01`–`PERF-13` gates complete across OpenGL & Vulkan (including progressive mip streaming, unified residency, & adaptive/per-face/dual-cube point shadows) |
| [Bots and runtime navigation (BOT)](#bots-and-runtime-navigation) | 100% | 2 / 2 | All `BOT-01`–`BOT-02` gates complete across `q2re` and `q2` (`BOT-01` multi-bot soak & cold/warm `.fnnav` cache qualification + `BOT-02` gametype, mission-pack, and Start Server UI breadth) |
| [Audio (AUD), input (INP) and UX (UXLN)](#audio-input-ui-and-launcher) | 100% / 75% / 68% | 4 / 4, 1 / 3, 5 / 10 | All audio gates (`AUD-01`–`AUD-04`), `INP-03`, and `UXLN-03`–`06`/`UXLN-08` closed; remaining: physical gamepad/gyro sign-off (`INP-01`/`INP-02`), launcher demo/QoL polish (`UXLN-01`), KFont/classic menu docs (`UXLN-02`), RmlUi modern menu graduation (`UXLN-07`), 3D Entity/Lookdev/Profiler Editor (`UXLN-09`), and interactive console + pro capture/camera-rig suite (`UXLN-10`) |
| [Optional online services (ONL)](#optional-online-services) | 100% | 2 / 2 | All `ONL-01`–`ONL-02` gates complete across `q1re` and `q2re` on Win64, Win32, and Linux x64 (with `q1re` and `q2re` online compatibility gates `PASS` and audited engine-only release packages) |
| [Platforms (PLAT) and release (REL)](#platforms-packaging-and-release-qualification) | 45% / 35% | 0 / 2, 0 / 3 | Linux x64 graphical OpenGL/Vulkan sign-off (`PLAT-01`), 1.0 sign-off (`REL-01`), Steam Deck/macOS/ARM64 hardware runs (`PLAT-02`), target-host Flatpak/macOS `.app` & first release (`REL-02`), and `fntech2-pkg.fnz` sidecar package + offline HTML player manual (`REL-03`) |
| [Deferred decisions (OPT)](#deferred-design-decisions) | Not scored | 6 open (OPT-03 promoted to ONL) | Choose scope and budgets before any implementation |

## Priorities and sequence

**P0** establishes safety, profile isolation, and baseline measurement, **P1** closes functional, performance, and compatibility gaps in the initial product, **P2** adds broader modernization and measured quality improvements, and **P3** is optional. Each delivery increment passes through the same stages; independent workstreams run in parallel.

1. **Bootstrap and baseline**, complete: version SSOT, immutable profile catalog, dual GL/VK boundary, and static renderer audit exist (`PROF-01`, `REND-01`, `REND-02`).
2. **Isolation, correctness, and measurement**, mostly complete: installation markers, strict module/protocol walls, core pacing, and baseline/streaming renderer telemetry are closed (`PROF-02..04`, `CORE-01..02`, `PERF-01..02`); multi-vendor Linux/AMD driver qualification stays open (`REND-05`).
3. **Core game compatibility and frame-time budgets**: `PERF-03..07`, `Q2DT-01`, `REND-03`, and `AUD-01` are closed; remaining work closes `q2`/`q2-demo`/`q2re` compatibility and physical controller sign-off (`Q2CL-01`, `Q2DT-02`, `Q2RE-01`, `INP-01`).
4. **Ironwail-style GPU modernization and player UX**: `PERF-08..10`, `REND-04`, `UXLN-04..06`, and `BOT-01..02` are closed; remaining work closes KFont/classic menu exposure and modern RmlUi menu graduation (`UXLN-01..02`, `UXLN-07`).
5. **Platform and release qualification**: exact engine-only packages pass Windows x64, Windows x86, and Linux x64 compatibility gates (`PLAT-01`, `REL-01`).
6. **De facto id Tech 2 ecosystem and turnkey distribution**: `CORE-03..05`, `Q2CL-03`, `PERF-11`, `REND-06..08`, `REND-13`, `AUD-02..03`, `UXLN-03`, `UXLN-08`, `ONL-01..02`, and `Q1-02..07` are closed, alongside all twenty-two registered id Tech 2 profiles (`q1`, `q1re`, `qw`, `hexen2`, `hw`, `q2`, `q2-demo`, `q2-test`, `q2re`, `kmq2`, `sin`, `heretic2`, `kingpin`, `daikatana`, `sof`, `anachronox`, `gravitybone`, `tfol`, `aqtion`, `dday`, `paintball2`, `ufoai`); remaining work closes remaining external classic mods, Q2PRO multiplayer, gyro/Flick Stick/haptics physical sign-off, 3D Entity Editor, pro console/capture, native POSIX/Steam Deck/macOS/ARM64 qualification, and turnkey packages + `fntech2-pkg.fnz`/offline manual (`Q1-01`, `Q2CL-02`, `Q2MP-01`, `INP-02`, `UXLN-09..10`, `PLAT-02`, `REL-02..03`).
7. **Next-generation modern rendering, audio, input & multi-core jobbing**: `CORE-05`, `INP-03`, `PERF-12`, `PERF-13`, `REND-09`–`REND-20`, and `AUD-04` are closed across Win64 & Win32 OpenGL and Vulkan ([PERF-13](2026-12-14-perf13-residency-mip-streaming-and-shadows.md), [REND-14..20](2026-12-14-rend14-to-rend20-modern-rendering-extensions.md), [AUD-01..04](2026-12-14-audio-gates-closure.md), [CORE-05](2026-12-15-core05-files-and-storage.md), [INP-03](2026-12-15-inp03-input-hygiene-and-controller-ux.md)); remaining post-1.0 tracks cover lookdev/profiler/camera-rig workflows (`UXLN-09`/`UXLN-10`).

Dependencies between workstreams are recorded in [delivery sequence and dependencies](roadmap/baseline.md#delivery-sequence-and-dependencies).

## The road to 1.0

Proposed 11 December 2026, awaiting project-owner approval. While fnTech2 ships all twenty-two registered id Tech 2 profiles in every build toward its full unified ecosystem vision, **fnTech2 1.0** establishes the foundational milestone: a complete, engine-only, high-performance replacement for classic Quake II (`q2` + mission packs), Quake II Demo (`q2-demo`), Quake II Test (`q2-test`), and Quake II Rerelease (`q2re`) on Windows (x64 + x86) and Linux x64, meeting every applicable gate in [`COMPATIBILITY.md`](COMPATIBILITY.md) on both OpenGL and Vulkan. 24 tasks form the 1.0 gate (17 already closed); every other open task and all sibling id Tech 2 profiles continue cleanly alongside and after 1.0. Releases keep `0.x` numbering and publish as ordinary releases (never GitHub prereleases).

Gate, open decisions, and version-number policy: [roadmap/version-1.md](roadmap/version-1.md).

## Profiles and core runtime

All four profile foundation tasks (`PROF-01`–`PROF-04`) and all five core runtime tasks (`CORE-01`–`CORE-05`) are closed across Win64, Win32 x86 (`-Dwerror=true`, `/LARGEADDRESSAWARE`), and WSL2 Linux x64 (SDL3, native X11, and native Wayland): immutable profile catalog, deterministic archive marker probing, PE/ELF architecture & cross-profile ABI boundary checks, strict per-profile `q2proto` admission, `#20` freeze-frame lerp & renderer cvar hygiene, sub-millisecond hybrid pacing & adaptive vsync, borderless/multi-monitor windowing (`vid_display`, `cl_pause_on_unfocus`), atomic rotating quicksaves/autosaves & unified non-blocking Classic/Modern Save UI, `cl_loadpaused 0/1/2`, opt-in CRC-verified `sv_map_fixes`, per-mod delta config isolation, `vid_restart fast` window reuse & work-area clamping, FBO-first safe Alt+Tab gamma guard (`r_ignorehwgamma 1`), shared per-game `cl_gameIcon 0/1/2` & themed console, `com_headless 2`, 32-bit VA/VRAM OOM graceful degradation ([CORE-01..04](2026-12-13-core-gates-closure.md)), and `fs_cachepath` cache/data separation, OS media routing (`fs_screenshotPath` / `fs_videoPath`), fail-closed `paths` / `open*Folder` commands, and Classic + Modern RmlUi **Files & Storage** pages with native SDL3 folder picker and safe cache cleaning ([CORE-05](2026-12-15-core05-files-and-storage.md)).

Closed: PROF-01, PROF-02, PROF-03, PROF-04, CORE-01, CORE-02, CORE-03, CORE-04, CORE-05.

Checkpoints, acceptance and evidence: [roadmap/foundation.md](roadmap/foundation.md).

## Initial game profiles and compatibility

`Q2DT-01` (`q2-test`) is closed on Windows x86 with all four compatibility gates `PASS`, and **`Q2CL-03`** (general KMQuake2 / Lazarus `kmq2` profile, generalized 32/64-bit `kmq2_proxy` across `11 / 11` real DLLs, `.pk3`/`.savz`/`.arena` + `levelshots/`, and OpenGL/Vulkan world + model `.script` shader parity) is closed across Windows x64 and x86 ([record](2026-12-14-q2cl01-q2cl02-q2cl03-completion.md)). `q2re` now has `7 / 8` compatibility gates `PASS` on Windows x64 (stock retail `game_x64.dll`, all 5 campaigns up to `35.6 MB` `QBSP`, weapon wheel + DOF, `SSV2` saves, KEX `2022`/`2023` + `1038` + `.mvd2` demos resolving `#22`, bidirectional Protocol `1038` `Q2REPRO` interop, and fail-closed optional online services via `ONL-02`). Classic `q2` (exhaustive 109/109 retail map sweep, bidirectional retail `quake2.exe` saves on **both OpenGL and Vulkan** & Protocol `34` interop, 25+ classic community mods/expansions + opt-in `fs_allow_pk3` HD packs, `BSPX`/`QBSP` maps, live GTV/`.mvd2` round-trips, multi-protocol demo scrubbing, and Linux `libcurl` HTTP downloads) and `q2-demo` (3.20 demo subset, root-dir DLL fallback, protocols `26`–`34` demos) are playable on Windows x86.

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

The pluggable OpenGL/Vulkan boundary (`REND-01`), end-to-end `q2re` dynamic lighting and shadowmapping pipeline (`REND-02`, `#28` core), true MSAA with GLSL post-processing & Vulkan MSAA continuity (`REND-03`, `#25`), unified render scaling, supersampling (`gl_resolution_scale`, `#26`), upscale filtering, & GPU-timed OpenGL adaptive scaling (`REND-04`), optional dual-GL/VK combat & atmospheric visual FX (`REND-06`), the authentic 1997 Software-Look GPU pipeline, `gl_zfix`, non-cheat `gl_znear`, & OpenGL ES 3.0 / `llvmpipe` fallback (`REND-07`), the fnTech3 modern presentation & visibility suite (`REND-08`), true scene-referred linear HDR & modern color/gamma management (`REND-09`), unified legacy + PBR materials & IBL (`REND-10`), zero-tweak realtime modern lighting & openQ4-inspired unified shadowmapping / Sun CSM (`REND-11`), scalable volumetric lighting & volumetric fog (`REND-12`), the composable era-authentic retro hardware & display rendering suite (`REND-13`), Forward+ Hi-Z SSR & contact shadows (`REND-14`), single-TMU light cookies/octahedral gobos/IESNA LM-63 photometric atlas, depth-occluded HDR coronas & dynamic multi-bounce GI (`REND-15`), extended PBR SSS/clearcoat/outdoor sky-gated wetness (`REND-16`), optional 1-bounce portals/mirrors/security cameras (`REND-17`), clean-room Void-and-Cluster blue-noise Vogel-disk PCF, cutout shadow dithering, lit smoke, reactive decals & scotopic / 3D strip-LUT grading (`REND-18`), CAS sharpening upscale & opt-in Halton-jittered TAA/TAAU (`REND-19`), and crease-preserving load-time model subdivision & clean-room `glTF 2.0` replacement models (`REND-20`) are closed ([REND-14..20 record](2026-12-14-rend14-to-rend20-modern-rendering-extensions.md)). Open: physical AMD GPU & native Linux x64 driver breadth (`REND-05`).

- **REND-05** Renderer correctness, Vulkan 1.0 spec compliance, and cross-platform driver breadth. *P1, partial.*

Closed: REND-01, REND-02, REND-03, REND-04, REND-06, REND-07, REND-08, REND-09, REND-10, REND-11, REND-12, REND-13, REND-14, REND-15, REND-16, REND-17, REND-18, REND-19, REND-20.

Checkpoints, acceptance and evidence: [roadmap/rendering.md](roadmap/rendering.md).

## Renderer performance and optimization

All thirteen `PERF-01`–`PERF-13` roadmap tasks are closed across OpenGL and Vulkan: unified OpenGL/Vulkan `FNTECH2_PERF_JSON` telemetry ([baseline](2026-12-11-renderer-performance-baseline.md)), zero mid-frame stalls and GL persistent rings ([PERF-02](2026-12-11-perf02-stalls-and-streaming.md)), Vulkan VRAM suballocator + `VkPipelineCache` + GL binary cache + uniform blur ([PERF-03](2026-12-11-perf03-vram-caches-and-loading.md)), Vulkan PVS/areabits/frustum culling + indexed material-sorted world batching + collision-free GL buckets/static indices ([PERF-04](2026-12-11-perf04-world-culling-and-batching.md)), discard-free Early-Z + backface culling + opt-in depth pre-pass + VK MRT bloom / direct scene sampling / merged postprocess+UI / transient MSAA + lazy GL postfx / packed strides ([PERF-05](2026-12-12-perf05-earlyz-culling-and-postfx.md)), GPU-resident GL/VK shadow casting + compacted shadow frontend / static-dynamic layer reuse + double-buffered VK shadow arrays / `RG16F` 3-mip moments + planar-shadow dedup ([PERF-06](2026-12-12-perf06-shadow-gpu-and-frontend.md)), pre-multiplied `view_proj` + hardware GL `sampler2DArrayShadow` PCF + hoisted/specialized VK shadow filters + ALU/UB fixes + Ironwail-style `16×8×24` compute clustered dynamic lighting ([PERF-07](2026-12-12-perf07-shader-alu-and-clustered-lights.md)), GPU compute lightstyles + native GPU BC1–BC7 DDS passthrough + shared `R_ImageCodec` ([PERF-08](2026-12-13-perf08-lightstyles-and-bcn.md)), entity sorting + GPU instancing + bindless MDI + compute frustum/backface/Hi-Z culling ([PERF-09](2026-12-13-perf09-gpu-driven-submission.md)), double-buffered immutable frame snapshot + concurrent Vulkan shadow/world prep worker ([PERF-10](2026-12-13-perf10-render-thread-snapshot.md)), load-stage profiler + `O(1)` VFS index + shared local BSP cache + cross-map texture LRU + KTX2 + parallel archive I/O & cold VK pipeline warming ([PERF-11](2026-12-13-perf11-loading-pipeline.md)), bounded parallel job system + truthful 4-tier `r_hw_caps_t` ladder + 32-bit VA/VRAM hardening + `glProgramKey_t` + render-graph + Tier 2+ SSBO scaling + unified `cvar_sync.c` ([PERF-12](2026-12-13-perf12-foundations.md)), and progressive texture mip streaming (`r_mipStreaming`, `r_textureMemoryLimit`), unified 5-category `listAssetResidency`, adaptive shadow tiers (`128..2048 px`) with `80–90%` dual-watermark VRAM auto-budgeting, per-face (`0..5`) cube invalidation, & copy-free dual-cube point shadows ([PERF-13](2026-12-14-perf13-residency-mip-streaming-and-shadows.md)).

Closed: PERF-01, PERF-02, PERF-03, PERF-04, PERF-05, PERF-06, PERF-07, PERF-08, PERF-09, PERF-10, PERF-11, PERF-12, PERF-13.

Checkpoints, acceptance and evidence: [roadmap/renderer-performance.md](roadmap/renderer-performance.md).

## Bots and runtime navigation

All bot and runtime navigation gates (`BOT-01` and `BOT-02`) are closed. The clean-room runtime Recast/Detour navmesh, 3D `VolumeNav`, portal synthesis, and bot brain landed in `ff4d0fb6` with three C++ unit test suites (`bot_core_tests`, `bot_nav_tests`, `bot_combat_tests`). `BOT-01` closed long-duration multi-bot soak qualification and cold/warm `.fnnav` cache verification across `q2re` and `q2` ([BOT-01](2026-12-15-bot01-soak-qualification.md)), and `BOT-02` closed gametype breadth (DM, TDM, CTF, Freeze Tag `role=thaw`, Horde Wave 1 `role=horde`, Co-op), official mission-pack (`xatrix`, `rogue`, `ctf`) and classic `q2`/`q2-demo` weapon/team support, lava-rim/replan tuning, Start Server bot controls in both `fntech2.menu` and RmlUi `multiplayer.rml`, and `bot_enable 0` / demo non-regression ([BOT-02](2026-12-14-bot02-gametype-classic-and-menu.md)).

Closed: BOT-01, BOT-02.

Checkpoints, acceptance and evidence: [roadmap/bots-and-nav.md](roadmap/bots-and-nav.md).

## Audio input UI and launcher

All four audio gates (`AUD-01`, `AUD-02`, `AUD-03`, `AUD-04`) are closed across Windows (x64 + x86) and WSL2 Linux x64 ([record](2026-12-14-audio-gates-closure.md)): OpenAL Soft spatial audio, HRTF, EFX reverb & per-map `.environments`, Ogg/Vorbis/FLAC/Opus/MP3/WAV music, DirectSound/SDL3 Software DMA fallback, seamless Windows WASAPI & Linux PulseAudio live hotplug recovery, ray-traced wall/door/liquid occlusion (`s_alOcclusion`), per-source air absorption (`s_alAirAbsorption`), Doppler, speaker output modes (`s_alOutputMode`), named HRTF profiles (`s_alHrtfId`/`s_alListHrtfs`), strict UI dry-bus isolation, offline BSP Acoustic Zone Compiler (`fntech2-audiozonesc`) & `.azb` sidecars, bounded LRU audio budgets (`s_memoryBudgetMB`/`listSounds`/`snd_trim`/`SDL_EVENT_LOW_MEMORY`), worker-thread async stream decoding (`s_asyncStreamDecode`), universal playback-driven subtitles (`cl_subtitles`, `captions/<profile>.json`, Heretic II `levelmsg.txt`, Classic & Modern HUDs), and independent `s_dialogueVolume`. Also closed: `INP-03` (`1–8 kHz` mouse report coalescing & `inputStats`, opt-in presentation-only `in_lateLook`, concurrent multi-pad auto-handover + Steam Input/DS4Windows virtual-twin remapper guard + SP disconnect pause + low-battery HUD warning, built-in RmlUi OSK `ui_onScreenKeyboard`, and interactive Controller Test Panel, [record](2026-12-15-inp03-input-hygiene-and-controller-ux.md)), unified multi-arch (`win64` + `win32`) launcher dispatch with per-install Mod/Map/Skill pickers (`UXLN-03`), vanilla-to-modern presets & transactional settings engine (`UXLN-04`), pinned MIT `RmlUi 6.3` + FreeType 2 runtime & symmetric OpenGL/Vulkan 2D geometry bridge (`UXLN-05`, [record](2026-12-12-rmlui-modern-ui.md)), RmlUi optimization architecture passing all 288 Section 6.2 budgets across Win64/Win32/Linux with zero-reflow stacked Settings tabs, overlap-safe batching, async RML/RCSS prefetch, and symmetric OpenGL/Vulkan GPU SDF rounded-panel shaders + bounded offscreen layer pools (`UXLN-06`, [record](2026-12-15-uxln06-rmlui-optimization-budgets.md)), and ultrawide HUD anchoring (`scr_hud_aspect`), 4-digit auto-squeeze & 128×128 HD icon scaling, archived viewmodel cvars + `r_gunfov`, zero-asset GPU SDF procedural vector crosshairs (`cl_crosshair_vector 0..5`) on OpenGL & Vulkan, canonical `r_crt` parity, cross-profile SP telemetry, `^0`–`^9` HUD/console colors, timestamped auto-named screenshots (`r_screenshot_timestamp`), and launcher drag-drop mod install, per-mod presets, and guided Companion GPL Game-Module Manager (`UXLN-08`, [record](2026-12-15-uxln08-hud-crosshair-launcher-ux.md)). Open: physical SDL3 gamepad/gyro hardware sign-off (`INP-01`/`INP-02`, `#27`), launcher demo/QoL polish (`UXLN-01`), full KFont UI/console expansion (`#23`) & classic menu exposure (`#24`, `UXLN-02`), save thumbnails / physical gamepad / Win32-Linux / mod overlay breadth (`UXLN-07`) before `ui_backend modern` graduates from opt-in, 3D Entity/Lookdev/Profiler Editor (`UXLN-09`), and interactive modern console + pro capture/camera-rig suite (`UXLN-10`).

- **INP-01** SDL3 gamepad and controller input support (`#27`) across gameplay and menus. *P1, partial.*
- **INP-02** Native SDL3 gyro aiming, Flick Stick, adaptive stick aiming, and combat/audio-driven haptics. *P2, partial.*
- **UXLN-01** Standalone SDL3 + Dear ImGui game discovery launcher, demo browser, and QoL UX. *P2, partial.*
- **UXLN-02** Full KFont UI/HUD/console expansion (`#23`) and engine cvar/menu documentation (`#24`). *P2, partial.*
- **UXLN-07** Modern RmlUi menu suite, save thumbnails, physical controller/Win32-Linux/mod overlay qualification, and optional modern HUD graduation. *P2, partial.*
- **UXLN-09** In-game 3D Dear ImGui Entity, Lookdev & Live Profiler Editor (`entityeditor`) with live `.ent`, `.lights.json`, fog-volume, `.mat`, and residency workflows. *P2, not started.*
- **UXLN-10** Interactive modern console and pro screenshot / levelshot / cubemap / FFmpeg video & demo camera-rig suite. *P2, not started.*

Closed: AUD-01, AUD-02, AUD-03, AUD-04, INP-03, UXLN-03, UXLN-04, UXLN-05, UXLN-06, UXLN-08.

Checkpoints, acceptance and evidence: [roadmap/ux-audio-input.md](roadmap/ux-audio-input.md).

## Optional online services

All optional online services gates (`ONL-01` and `ONL-02`) are closed under strict `GPL-2.0-or-later` engine-only boundaries ([`ONLINE_SERVICES_ABI.md`](ONLINE_SERVICES_ABI.md), [ONL-02](2026-12-15-onl02-online-services-qualification.md)): fnTech2 exposes only a clean-room, versioned dual-slot C provider ABI and hardened quiet optional loader scoped strictly to `q1re` and `q2re`, never bundles or requires external bridge libraries, quietly blocks online features with zero synthesized success when absent across Windows x64, Windows x86, and Linux x64, and keeps player-facing documentation silent on external bridge libraries. Both `q1re` and `q2re` optional online services compatibility gates are now `PASS` in [`COMPATIBILITY.md`](COMPATIBILITY.md).

Closed: ONL-01, ONL-02.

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
