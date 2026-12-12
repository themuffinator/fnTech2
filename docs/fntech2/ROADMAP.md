# fnTech2 development roadmap

> **Development status:** This document describes the current source tree (`0.1.0` development) and its recorded evidence, not a finished compatibility release. No game profile has completed full compatibility sign-off yet. See the [compatibility ledger](COMPATIBILITY.md).

This is fnTech2's single active development plan: where each engineering track stands and what is still open. Each category's full checkpoints, acceptance conditions, and dated evidence live in its own document under [`roadmap/`](roadmap/maintaining.md), linked from its section below.

- [Maintaining the roadmap](roadmap/maintaining.md): layout rules, stable task IDs, completion estimates, and how to add, update, and close work items.
- [Baseline and dependencies](roadmap/baseline.md): pinned upstream/reference commits, behavior to preserve, and what depends on what.
- [Report and issue traceability](roadmap/traceability.md): GitHub issues and dated engineering records mapped to work items.
- [Compatibility ledger](COMPATIBILITY.md): authoritative per-profile gate matrix, evidence levels, and release sign-off for `q2`, `q2-demo`, `q2-test`, and `q2re`.

Status reconciled on 12 December 2026 against the task checkboxes, dated evidence records, and committed source (including `f7ae7bc2`, `84cda941`, `a0b6112b`, `24c16048`, `282f07b8`, `PERF-06` GPU shadow casting / frontend pruning / planar dedup work, `PERF-07` shader ALU / hardware GL PCF / shadow specialization / clustered dynamic lighting work, classic `q2`/`q2-demo`/`q2-test` compatibility closing `Q2DT-01`, retail Quake 1 `q1` baseline `b53505f9` plus the `Q1-01`–`Q1-07` community-ecosystem track, and the de facto Quake II ecosystem, multi-arch launcher dispatch closing `UXLN-03`, and partial `Q2CL-02`, `Q2MP-01`, `PLAT-02`, and `REL-02` verification). Uncommitted work and other branches are not credited.

## Progress overview

| Measure | Result |
| --- | --- |
| Roadmap tasks closed | **15 / 45** (30 open) |
| Categories | 8: 0 complete, 8 partial, 0 not started; the five OPT decisions are not scored |
| Profile compatibility gates | Tracked in [COMPATIBILITY.md](COMPATIBILITY.md) (`q2-test` 4/4 `PASS` on Win32 x86; `q2re` 7/8 `PASS` on Win64 x64 across all 5 campaigns, weapon wheel, `SSV2` saves, KEX `2022`/`2023` + `1038` + `.mvd2` demos, and bidirectional `Q2REPRO` interop; `q1` playable on Win64/Win32 OpenGL & Vulkan with `id1`/`hipnotic`/`rogue` & `QuakeSpasm-Spiked` proto `15`/`.sav` interop; `q2` & `q2-demo` playable on Win32 x86 with bidirectional retail `quake2.exe` saves & proto 34 interop, demos `26`–`34`, 8 classic mods, MVD/GTV, and Linux `libcurl` HTTP downloads; `gravitybone`, `aqtion`, `dday`, `paintball2` playable) |
| Renderer performance audit | Completed 11 December 2026 ([audit](2026-12-11-renderer-performance-audit.md)); `PERF-01` baseline recorded ([baseline](2026-12-11-renderer-performance-baseline.md)) |
| [1.0 gate](roadmap/version-1.md#the-10-gate) | 13 / 24 gate tasks closed (proposed, not yet approved) |

Completion estimates are engineering judgments, accurate to about ±10 points, not measured effort; do not average them. See [completion estimates](roadmap/maintaining.md#completion-estimates).

| Category | Estimate | Closed | Main remaining work |
| --- | ---: | ---: | --- |
| [Profiles (PROF) and core runtime (CORE)](#profiles-and-core-runtime) | 100% / 90% | 4 / 4, 0 / 2 | Linux x64 SDL3 (`CORE-01`) and X11/Wayland vsync/pacing (`CORE-02`) runtime qualification |
| [Initial game profiles (Q2CL/Q2DT/Q2RE/Q2MP)](#initial-game-profiles-and-compatibility) | 85% | 0 / 2, 1 / 2, 0 / 1, 0 / 1 | `q2re` physical audio/controller sign-off (`AUD-01`/`INP-01`), classic `3.05`–`3.19` installers & full manual campaigns, remaining external classic mods (`Q2CL-02`), and live public internet MP servers (`Q2MP-01`) |
| [Quake 1 and community ecosystem (Q1)](#quake-1-and-community-ecosystem) | 25% | 0 / 7 | Mega-map limits & Protocol `666`/`999`/`BSPX`, fog/skyboxes/`2x` overbright/music/`72 Hz` physics, AD/Copper/Alkaline QuakeC extensions, live mod switcher, 2021 Remaster, CSQC & server browser |
| [Rendering architecture and parity (REND)](#rendering-architecture-and-feature-parity) | 68% | 2 / 5 | MSAA with GLSL post-processing (`#25`), supersampling & `gl_resolution_scale` (`#26`), AMD & Linux X11/Wayland driver qualification |
| [Renderer performance and optimization (PERF)](#renderer-performance-and-optimization) | 75% | 7 / 10 | Ironwail-style GPU lightstyles/BCn DDS, MDI/bindless/instancing/compute culling, render-thread feasibility |
| [Bots and runtime navigation (BOT)](#bots-and-runtime-navigation) | 65% | 0 / 2 | Dated `q2re`/`q2` soak & p95 qualification records, gametype breadth (CTF, Horde, Co-op, mission packs) & Start Server bot UI |
| [Audio (AUD), input (INP) and UX (UXLN)](#audio-input-ui-and-launcher) | 40% / 65% / 60% | 0 / 1, 0 / 1, 1 / 3 | OpenAL listening/HRTF/device hotplug, physical SDL3 gamepad hardware sign-off (`#27`), launcher QoL, KFont & modern menu controls (`#23`/`#24`) |
| [Platforms (PLAT) and release (REL)](#platforms-packaging-and-release-qualification) | 45% / 45% | 0 / 2, 0 / 2 | Linux x64 graphical OpenGL/Vulkan runtime sign-off (`PLAT-01`), 1.0 compatibility sign-off (`REL-01`), physical Steam Deck/macOS/ARM64 hardware runs (`PLAT-02`), target-host Flatpak/macOS `.app` & first tagged release (`REL-02`) |
| [Deferred decisions (OPT)](#deferred-design-decisions) | Not scored | 5 decisions | Choose scope and budgets before any implementation |

## Priorities and sequence

**P0** establishes safety, profile isolation, and baseline measurement, **P1** closes functional, performance, and compatibility gaps in the initial product, **P2** adds broader modernization and measured quality improvements, and **P3** is optional. Each delivery increment passes through the same stages; independent workstreams run in parallel.

1. **Bootstrap and baseline**, complete: version SSOT, immutable profile catalog, dual GL/VK boundary, and static renderer audit exist.
2. **Isolation, correctness, and measurement**, in progress: installation markers, strict module/protocol walls, audit spec fixes, and repeatable renderer telemetry (`PROF-02..04`, `CORE-01..02`, `REND-05`, `PERF-01..02`).
3. **Core game compatibility and frame-time budgets**: end-to-end retail `q2`/`q2-demo`/`q2-test`/`q2re` verification, MSAA/post-process parity, and structural GPU/CPU bottlenecks (`Q2CL-01`, `Q2DT-01..02`, `Q2RE-01`, `REND-03`, `PERF-03..07`, `AUD-01`, `INP-01`).
4. **Ironwail-style GPU modernization and player UX**: GPU lightstyles/BCn DDS, MDI/bindless/instanced submission, compute culling, render-thread evaluation, bots qualification, KFont/modern menus, and unified launcher dispatch (`PERF-08..10`, `REND-04`, `BOT-01..02`, `UXLN-01..03`).
5. **Platform and release qualification**: exact engine-only packages pass Windows x64, Windows x86, and Linux x64 compatibility gates (`PLAT-01`, `REL-01`).
6. **De facto ecosystem and turnkey distribution**: classic/Rerelease community mods & mega-maps, Q2PRO multiplayer/server browser/demo scrubbing, native POSIX 64-bit game modules & Steam Deck/macOS/ARM64, and turnkey Flatpak/AppImage/unified Windows packages + migration UX (`Q2CL-02`, `Q2MP-01`, `PLAT-02`, `REL-02`, alongside `Q1-01..07`).

Dependencies between workstreams are recorded in [delivery sequence and dependencies](roadmap/baseline.md#delivery-sequence-and-dependencies).

## The road to 1.0

Proposed 11 December 2026, awaiting project-owner approval. fnTech2 1.0 is a complete, engine-only, high-performance replacement for classic Quake II (`q2` + mission packs), Quake II Demo (`q2-demo`), Quake II Test (`q2-test`), and Quake II Rerelease (`q2re`) on Windows (x64 + x86) and Linux x64, meeting every applicable gate in [`COMPATIBILITY.md`](COMPATIBILITY.md) on both OpenGL and Vulkan. 24 tasks form the 1.0 gate (13 already closed); every other open task continues cleanly after 1.0. Releases keep `0.x` numbering and publish as ordinary releases (never GitHub prereleases).

Gate, open decisions, and version-number policy: [roadmap/version-1.md](roadmap/version-1.md).

## Profiles and core runtime

All four profile foundation tasks (`PROF-01`–`PROF-04`) are closed: immutable 10-profile catalog, deterministic archive marker probing, PE/ELF architecture & cross-profile ABI boundary checks, and strict per-profile `q2proto` admission. Windows core stability (`#20`, `SCR_AddPOI`, renderer cvar hygiene) and sub-millisecond hybrid pacing / adaptive vsync (`CORE-01`, `CORE-02`) are landed and verified; only Linux x64 runtime qualification remains open.

- **CORE-01** Core client/server parity, SDL3 runtime, and stability fixes. *P1, partial.*
- **CORE-02** High-refresh frame pacing, sub-millisecond frame cap, and vsync/present fixes. *P1, partial.*

Closed: PROF-01, PROF-02, PROF-03, PROF-04.

Checkpoints, acceptance and evidence: [roadmap/foundation.md](roadmap/foundation.md).

## Initial game profiles and compatibility

`Q2DT-01` (`q2-test`) is closed on Windows x86 with all four compatibility gates `PASS` (Oct 1997 `gamex86.dll` proxy, `demo1`–`demo3` on OpenGL & Vulkan, classic saves + Oct 1997 `save0`, Protocol `25` demo). `q2re` now has `7 / 8` compatibility gates `PASS` on Windows x64 (stock retail `game_x64.dll`, all 5 campaigns up to `35.6 MB` `QBSP`, weapon wheel + DOF, `SSV2` saves, KEX `2022`/`2023` + `1038` + `.mvd2` demos resolving `#22`, bidirectional Protocol `1038` `Q2REPRO` interop, and honest offline service failure). Classic `q2` (17-map multi-unit sweep, bidirectional retail `quake2.exe` saves & Protocol `34` interop, 8 classic community mods, `BSPX`/`QBSP` maps, live GTV/`.mvd2` round-trips, multi-protocol demo scrubbing, and Linux `libcurl` HTTP downloads) and `q2-demo` (3.20 demo subset, root-dir DLL fallback, protocols `26`–`34` demos) are playable on Windows x86.

- **Q2CL-01** Classic Quake II (`q2`) and mission packs (`xatrix`, `rogue`, `ctf`) compatibility and 3.20 interop. *P1, partial.*
- **Q2CL-02** Classic & Rerelease community mod, mega-map (`QBSP`/`BSPX`), and HD asset pack ecosystem. *P2, partial.*
- **Q2DT-02** Quake II official demo/shareware (`q2-demo`, `3.05`–`3.20`) protocol, archive, and module coverage. *P1, partial.*
- **Q2RE-01** Quake II Rerelease (`q2re`) retail `game_x64.dll`, campaigns, saves, KEX demos (`#22`), and peer interop. *P1, partial.*
- **Q2MP-01** Competitive Q2PRO multiplayer parity, modernized server browser, and demo/MVD tooling. *P2, partial.*

Closed: Q2DT-01.

Checkpoints, acceptance and evidence: [roadmap/games.md](roadmap/games.md).

## Quake 1 and community ecosystem

Retail Quake 1 (`q1`: `id1`, `hipnotic`, `rogue`, WAD2/BSP29/`2PSB`/`BSP2`/MDL/SPR/item-BSP on OpenGL & Vulkan with live switching, 64-bit-safe QuakeC v6 VM, `.dem` record/playback, retail `.sav`, and bidirectional Protocol `15`/`.sav` interop with `QuakeSpasm-Spiked` 0.93.2) landed in `b53505f9`. Open: 1997 `Winquake.exe` interactive interop & full campaign sign-off, mega-map limits & `BSPX`/`LIT2`/`.ent` mapper pipeline, visual/audio/`72 Hz` physics parity, community QuakeC extensions (`DP_*`/`FTE_*`/`FRIK_FILE`/weather/rotating bmodels), live `game <mod>` switching & Mods/Maps Browser, 2021 Remaster (`dopa`/`mg1`/MD5), and CSQC (`csprogs.dat`) + speedrun/multiplayer browser tooling.

- **Q1-01** Retail Quake 1 (`id1`, `hipnotic`, `rogue`) baseline sign-off and 1997 WinQuake interop. *P1, partial.*
- **Q1-02** Mega-map limits, auto-promoting Protocol `666`/`999`, and `BSPX` / `LIT2` / `.ent` mapper pipeline. *P1, not started.*
- **Q1-03** Q1 visual, audio, and `72 Hz` decoupled physics parity (`2x` overbright, fog, skyboxes, liquid alpha, music, ambient/EFX). *P1, not started.*
- **Q1-04** Extended QuakeC VM & community builtins (`DP_*`, `FTE_*`, `FRIK_FILE`, `EXT_BITSHIFT`, rotating bmodels, weather/particles). *P1, not started.*
- **Q1-05** Live `game <mod>` switching, mod stacking, `.pk3`/`.zip` archives, in-game Mods/Maps Browser, and launcher catalog polish. *P2, not started.*
- **Q1-06** Quake 1 Enhanced (2021 Remaster) content, `$qc_*` localization, `dopa`/`mg1`/Add-Ons, and optional MD5 model parity. *P2, not started.*
- **Q1-07** Client-Side QuakeC (`csprogs.dat` / `EXT_CSQC`), speedrun demo tooling, and NetQuake multiplayer browser. *P2, not started.*

Checkpoints, acceptance and evidence: [roadmap/quake1.md](roadmap/quake1.md).

## Rendering architecture and feature parity

The pluggable OpenGL/Vulkan boundary (`REND-01`) and end-to-end `q2re` dynamic lighting and shadowmapping pipeline (`REND-02`, `#28` core) are closed on Windows x64 and x86. Open: true MSAA under GLSL post-processing (`#25`), supersampling and `gl_resolution_scale` (`#26`), correctness and Vulkan 1.0 spec defects surfaced by the 11 December audit, and Linux/multi-vendor driver breadth.

- **REND-03** True MSAA anti-aliasing with GLSL post-processing (`#25`) and Vulkan MSAA continuity. *P1, not started.*
- **REND-04** Unified render scaling, supersampling (`gl_resolution_scale`, `#26`), and upscale filtering. *P2, partial.*
- **REND-05** Renderer correctness, Vulkan 1.0 spec compliance, and cross-platform driver breadth. *P1, partial.*

Closed: REND-01, REND-02.

Checkpoints, acceptance and evidence: [roadmap/rendering.md](roadmap/rendering.md).

## Renderer performance and optimization

`PERF-01`–`PERF-07` are closed (every 1.0 performance gate task complete): unified OpenGL/Vulkan `FNTECH2_PERF_JSON` telemetry ([baseline](2026-12-11-renderer-performance-baseline.md)), zero mid-frame stalls and GL persistent rings ([PERF-02](2026-12-11-perf02-stalls-and-streaming.md)), Vulkan VRAM suballocator + `VkPipelineCache` + GL binary cache + uniform blur ([PERF-03](2026-12-11-perf03-vram-caches-and-loading.md)), Vulkan PVS/areabits/frustum culling + indexed material-sorted world batching + collision-free GL buckets/static indices ([PERF-04](2026-12-11-perf04-world-culling-and-batching.md)), discard-free Early-Z + backface culling + opt-in depth pre-pass + VK MRT bloom / direct scene sampling / merged postprocess+UI / transient MSAA + lazy GL postfx / packed strides ([PERF-05](2026-12-12-perf05-earlyz-culling-and-postfx.md)), GPU-resident GL/VK shadow casting + compacted shadow frontend / static-dynamic layer reuse + double-buffered VK shadow arrays / `RG16F` 3-mip moments + planar-shadow dedup ([PERF-06](2026-12-12-perf06-shadow-gpu-and-frontend.md)), and pre-multiplied `view_proj` + hardware GL `sampler2DArrayShadow` PCF + hoisted/specialized VK shadow filters + ALU/UB fixes + Ironwail-style `16×8×24` compute clustered dynamic lighting ([PERF-07](2026-12-12-perf07-shader-alu-and-clustered-lights.md)). Next (post-1.0 P2): GPU lightstyles/BCn DDS, MDI/bindless/instancing/compute culling, and render-thread feasibility.

- **PERF-08** Ironwail-style GPU lightstyles / compute lightmaps, native GPU BC1–BC7 DDS passthrough, and async decode. *P2, not started.*
- **PERF-09** Ironwail-style GPU-driven submission: cross-entity instancing, bindless textures, Multi-Draw Indirect, and compute culling. *P2, not started.*
- **PERF-10** Render-thread decoupling feasibility and immutable frame-snapshot command queue. *P2, not started.*

Closed: PERF-01, PERF-02, PERF-03, PERF-04, PERF-05, PERF-06, PERF-07.

Checkpoints, acceptance and evidence: [roadmap/renderer-performance.md](roadmap/renderer-performance.md).

## Bots and runtime navigation

The clean-room runtime Recast/Detour navmesh, 3D `VolumeNav`, portal synthesis, and bot brain landed in `ff4d0fb6` with three C++ unit test suites (`bot_core_tests`, `bot_nav_tests`, `bot_combat_tests`). Open: dated multi-bot soak and p95 qualification records and full gametype/classic-profile breadth.

- **BOT-01** Runtime Recast/Detour navigation and bot core soak qualification. *P2, partial.*
- **BOT-02** Bot combat, gametype breadth (CTF, Horde, Co-op, mission packs), and classic profile qualification. *P2, not started.*

Checkpoints, acceptance and evidence: [roadmap/bots-and-nav.md](roadmap/bots-and-nav.md).

## Audio input UI and launcher

OpenAL Soft EFX reverb caching, per-map `.environments` overrides (`#9`, `#19`), `ogg_loop_count`/`ogg_ambient_track` (`#21`), the reworked input pipeline + SDL3 gamepad subsystem (`2026-12-12`), the native SDL3 + Dear ImGui `fntech2-launcher`, and unified multi-arch (`win64` + `win32`) launcher dispatch with per-install Mod/Map/Skill pickers (`UXLN-03`, closed) are landed; KFont multiline line-height and HUD `\n` newlines (`#11`) are partially landed. Open: physical listening/HRTF/device-hotplug qualification, physical SDL3 gamepad hardware sign-off (`#27`), launcher QoL, and full KFont UI/console expansion (`#23`) & modern menu exposure (`#24`).

- **AUD-01** OpenAL Soft spatial audio, EFX reverb, music, and device lifecycle qualification. *P1, partial.*
- **INP-01** SDL3 gamepad and controller input support (`#27`) across gameplay and menus. *P1, partial.*
- **UXLN-01** Standalone SDL3 + Dear ImGui game discovery launcher, demo browser, and QoL UX. *P2, partial.*
- **UXLN-02** Full KFont UI/HUD/console expansion (`#23`) and engine cvar/menu documentation (`#24`). *P2, partial.*

Closed: UXLN-03.

Checkpoints, acceptance and evidence: [roadmap/ux-audio-input.md](roadmap/ux-audio-input.md).

## Platforms packaging and release qualification

Windows x64, Windows x86, and WSL2 Linux x64 (`-Dwerror=true`) builds and C/C++/Python automated test suites pass, alongside verified POSIX `0644` `game.so` discovery, audited unified Windows x64+x86 ZIP (live-booted), audited Linux x64 tarball, packaging recipes (`Flatpak`, `AppImage`, `AUR`, `Winget`, `Scoop`, macOS `.app`, `Homebrew`), ordinary draft `release.yml`, and `docs/MIGRATION.md`. Open for 1.0: full Linux x64 graphical OpenGL/Vulkan runtime sign-off, cross-platform regression breadth, and compatibility-ledger closure (`PLAT-01`, `REL-01`). Post-1.0 remaining: physical Steam Deck/macOS Apple Silicon/Linux ARM64 hardware runs (`PLAT-02`) and target-host Flatpak/macOS `.app` smoke tests & first tagged CI release (`REL-02`).

- **PLAT-01** Windows x64, Windows x86, and Linux x64 CI and runtime qualification. *P1, partial.*
- **PLAT-02** Native POSIX/64-bit game-module integration, Steam Deck, macOS (Apple Silicon), and Linux ARM64 support. *P2, partial.*
- **REL-01** Engine-only release packaging, compatibility-gate sign-off, and ordinary release verification. *P1, not started.*
- **REL-02** Turnkey cross-platform distribution channels and Yamagi / Q2PRO / KEX migration UX. *P2, partial.*

Checkpoints, acceptance and evidence: [roadmap/release.md](roadmap/release.md).

## Deferred design decisions

Five deferred ambitions, not promised features: Vulkan hardware path tracing, additional id Tech 2 titles beyond the initial four profiles, optional online services (Steam/PlayFab/GOG), higher-than-stock server tick rates, and Weighted Blended OIT transparency. Promote one into a scored task with scope, rollback, and acceptance before implementing it.

Checkpoints, acceptance and evidence: [roadmap/deferred-decisions.md](roadmap/deferred-decisions.md).
