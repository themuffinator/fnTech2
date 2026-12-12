# fnTech2 development roadmap

> **Development status:** This document describes the current source tree (`0.1.0` development) and its recorded evidence, not a finished compatibility release. No game profile has completed full compatibility sign-off yet. See the [compatibility ledger](COMPATIBILITY.md).

This is fnTech2's single active development plan: where each engineering track stands and what is still open. Each category's full checkpoints, acceptance conditions, and dated evidence live in its own document under [`roadmap/`](roadmap/maintaining.md), linked from its section below.

- [Maintaining the roadmap](roadmap/maintaining.md): layout rules, stable task IDs, completion estimates, and how to add, update, and close work items.
- [Baseline and dependencies](roadmap/baseline.md): pinned upstream/reference commits, behavior to preserve, and what depends on what.
- [Report and issue traceability](roadmap/traceability.md): GitHub issues and dated engineering records mapped to work items.
- [Compatibility ledger](COMPATIBILITY.md): authoritative per-profile gate matrix, evidence levels, and release sign-off for `q2`, `q2-demo`, `q2-test`, and `q2re`.

Status reconciled on 12 December 2026 against the task checkboxes, dated evidence records, and committed source (including `f7ae7bc2`, `84cda941`, `a0b6112b`, `24c16048`, `282f07b8`, `PERF-06` GPU shadow casting / frontend pruning / planar dedup work, `PERF-07` shader ALU / hardware GL PCF / shadow specialization / clustered dynamic lighting work, classic `q2`/`q2-demo`/`q2-test` compatibility closing `Q2DT-01`, retail Quake 1 `q1` baseline `b53505f9` plus the `Q1-01`–`Q1-07` community-ecosystem track, the de facto Quake II ecosystem, multi-arch launcher dispatch, POSIX/Steam Deck/macOS, and turnkey distribution additions `Q2CL-02`, `Q2MP-01`, `UXLN-03`, `PLAT-02`, and `REL-02`, and the vanilla-to-modern experience presets + openQ4-inspired RmlUi modern UI plan `UXLN-04`–`UXLN-07` in [`RMLUI_MODERN_UI.md`](RMLUI_MODERN_UI.md)). Uncommitted work and other branches are not credited.

## Progress overview

| Measure | Result |
| --- | --- |
| Roadmap tasks closed | **18 / 51** (33 open) |
| Categories | 9: 0 complete, 9 partial, 0 not started; the remaining OPT decisions are not scored |
| Profile compatibility gates | Tracked in [COMPATIBILITY.md](COMPATIBILITY.md) (`q2-test` 4/4 `PASS` on Win32 x86; `q1` playable on Win64/Win32 OpenGL & Vulkan with `id1`/`hipnotic`/`rogue` & `QuakeSpasm-Spiked` proto `15`/`.sav` interop; `q2` & `q2-demo` playable on Win32 x86 with proto 34 retail interop & demos `26`–`34`; `q2re` rendering `PARTIAL`; `gravitybone`, `aqtion`, `dday`, `paintball2` playable) |
| Renderer performance audit | Completed 11 December 2026 ([audit](2026-12-11-renderer-performance-audit.md)); `PERF-01` baseline recorded ([baseline](2026-12-11-renderer-performance-baseline.md)) |
| [1.0 gate](roadmap/version-1.md#the-10-gate) | 13 / 24 gate tasks closed (proposed, not yet approved) |

Completion estimates are engineering judgments, accurate to about ±10 points, not measured effort; do not average them. See [completion estimates](roadmap/maintaining.md#completion-estimates).

| Category | Estimate | Closed | Main remaining work |
| --- | ---: | ---: | --- |
| [Profiles (PROF) and core runtime (CORE)](#profiles-and-core-runtime) | 100% / 90% | 4 / 4, 0 / 2 | Linux x64 SDL3 (`CORE-01`) and X11/Wayland vsync/pacing (`CORE-02`) runtime qualification |
| [Initial game profiles (Q2CL/Q2DT/Q2RE/Q2MP)](#initial-game-profiles-and-compatibility) | 45% | 0 / 2, 1 / 2, 0 / 1, 0 / 1 | `q2re` campaigns/saves/KEX demos (`#22`) & peer interop, classic `3.05`–`3.19` & full campaigns, community mods/mega-maps (`Q2CL-02`), Q2PRO multiplayer/server browser/demo scrubbing (`Q2MP-01`) |
| [Quake 1 and community ecosystem (Q1)](#quake-1-and-community-ecosystem) | 70% | 3 / 7 | Live mod switcher & browser (`Q1-05`), 2021 Remaster (`Q1-06`), CSQC & server browser (`Q1-07`), 1997 WinQuake sign-off (`Q1-01`) |
| [Rendering architecture and parity (REND)](#rendering-architecture-and-feature-parity) | 68% | 2 / 5 | MSAA with GLSL post-processing (`#25`), supersampling & `gl_resolution_scale` (`#26`), AMD & Linux X11/Wayland driver qualification |
| [Renderer performance and optimization (PERF)](#renderer-performance-and-optimization) | 75% | 7 / 10 | Ironwail-style GPU lightstyles/BCn DDS, MDI/bindless/instancing/compute culling, render-thread feasibility |
| [Bots and runtime navigation (BOT)](#bots-and-runtime-navigation) | 65% | 0 / 2 | Dated `q2re`/`q2` soak & p95 qualification records, gametype breadth (CTF, Horde, Co-op, mission packs) & Start Server bot UI |
| [Audio (AUD), input (INP) and UX (UXLN)](#audio-input-ui-and-launcher) | 40% / 65% / 20% | 0 / 1, 0 / 1, 0 / 7 | OpenAL listening/HRTF/device hotplug, physical SDL3 gamepad hardware sign-off (`#27`), KFont & classic menu controls (`#23`/`#24`), unified multi-arch launcher dispatch (`UXLN-03`), vanilla-to-modern presets (`UXLN-04`), and RmlUi modern UI runtime, optimization budgets & screens (`UXLN-05`–`UXLN-07`) |
| [Optional online services (ONL)](#optional-online-services) | 50% | 1 / 2 | Live `q1re` (`Q1-06` alignment) and `q2re` (`Q2RE-01`) cross-platform online-services qualification (`ONL-02`) |
| [Platforms (PLAT) and release (REL)](#platforms-packaging-and-release-qualification) | 20% / 10% | 0 / 2, 0 / 2 | Windows x64/x86 & Linux x64 CI/runtime sign-off, 1.0 engine-only packages, native POSIX 64-bit modules & Steam Deck/macOS/ARM64 (`PLAT-02`), turnkey distribution & migration guides (`REL-02`) |
| [Deferred decisions (OPT)](#deferred-design-decisions) | Not scored | 4 open (OPT-03 promoted to ONL) | Choose scope and budgets before any implementation |

## Priorities and sequence

**P0** establishes safety, profile isolation, and baseline measurement, **P1** closes functional, performance, and compatibility gaps in the initial product, **P2** adds broader modernization and measured quality improvements, and **P3** is optional. Each delivery increment passes through the same stages; independent workstreams run in parallel.

1. **Bootstrap and baseline**, complete: version SSOT, immutable profile catalog, dual GL/VK boundary, and static renderer audit exist.
2. **Isolation, correctness, and measurement**, in progress: installation markers, strict module/protocol walls, audit spec fixes, and repeatable renderer telemetry (`PROF-02..04`, `CORE-01..02`, `REND-05`, `PERF-01..02`).
3. **Core game compatibility and frame-time budgets**: end-to-end retail `q2`/`q2-demo`/`q2-test`/`q2re` verification, MSAA/post-process parity, and structural GPU/CPU bottlenecks (`Q2CL-01`, `Q2DT-01..02`, `Q2RE-01`, `REND-03`, `PERF-03..07`, `AUD-01`, `INP-01`).
4. **Ironwail-style GPU modernization and player UX**: GPU lightstyles/BCn DDS, MDI/bindless/instanced submission, compute culling, render-thread evaluation, bots qualification, KFont/classic menus, unified launcher dispatch, vanilla-to-modern experience presets, and the openQ4-inspired RmlUi modern UI alternative (`PERF-08..10`, `REND-04`, `BOT-01..02`, `UXLN-01..07`).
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

`Q2DT-01` (`q2-test`) is closed on Windows x86 with all four compatibility gates `PASS` (Oct 1997 `gamex86.dll` proxy, `demo1`–`demo3` on OpenGL & Vulkan, classic saves + Oct 1997 `save0`, Protocol `25` demo). Classic `q2` (`baseq2`, `xatrix`, `rogue`, `ctf`, classic saves, protocols `26`–`34` demos, bidirectional Protocol `34` interop with retail `quake2.exe`) and `q2-demo` (3.20 demo subset, root-dir DLL fallback, protocols `26`–`34` demos) are playable on Windows x86. Closing `Q2RE-01` and `Q2CL-01` is the top compatibility priority before further profile expansion; post-1.0 community ecosystem breadth covers classic/Rerelease mods & `QBSP`/`BSPX` mega-maps (`Q2CL-02`) and Q2PRO competitive multiplayer, modernized server browser, and demo/MVD scrubbing (`Q2MP-01`).

- **Q2CL-01** Classic Quake II (`q2`) and mission packs (`xatrix`, `rogue`, `ctf`) compatibility and 3.20 interop. *P1, partial.*
- **Q2CL-02** Classic & Rerelease community mod, mega-map (`QBSP`/`BSPX`), and HD asset pack ecosystem. *P2, not started.*
- **Q2DT-02** Quake II official demo/shareware (`q2-demo`, `3.05`–`3.20`) protocol, archive, and module coverage. *P1, partial.*
- **Q2RE-01** Quake II Rerelease (`q2re`) retail `game_x64.dll`, campaigns, saves, KEX demos (`#22`), and peer interop. *P1, partial.*
- **Q2MP-01** Competitive Q2PRO multiplayer parity, modernized server browser, and demo/MVD tooling. *P2, not started.*

Closed: Q2DT-01.

Checkpoints, acceptance and evidence: [roadmap/games.md](roadmap/games.md).

## Quake 1 and community ecosystem

Retail Quake 1 (`q1`: `id1`, `hipnotic`, `rogue`, WAD2/BSP29/`2PSB`/`BSP2`/MDL/SPR/item-BSP on OpenGL & Vulkan with live switching, 64-bit-safe QuakeC v6 VM, `.dem` record/playback, retail `.sav`, and bidirectional Protocol `15`/`.sav` interop with `QuakeSpasm-Spiked` 0.93.2) landed in `b53505f9`, `Q1-02`/`Q1-03` closed mega-map limits (`32768` dynamic edicts, `4096` precaches, chunked signon, auto-promoting Protocol `15 → 666 → 999`, `BSPX`/`LIT2`/`.ent`/external textures) and Ironwail/vkQuake visual, audio, and `72 Hz` physics parity ([record](2026-12-12-q1-megamap-and-visual-parity.md)), and `Q1-04` closed the extended QuakeC VM (`PR_EXT_QC_32BIT` FTE v7 16/32-bit `progs.dat` + extended opcodes) and community builtins (`DP_SV_ROTATINGBMODEL`, $O(\log N)$ `DP_QC_GETSURFACE`, weather/particles, strings/`sprintf`, `KRIMZON_SV_PARSECLIENTCOMMAND`, `EXT_BITSHIFT`, sandboxed `FRIK_FILE`, `pr_checkextension = 1` + truthful `checkextension`) verified live on Arcane Dimensions 1.80 (`start`, `ad_sepulcher`, `ad_azad`, `ad_tears` with `[ENGINE] Advanced Engine` and `+ Weather System enabled`) ([record](2026-12-12-q1-quakec-extensions.md)). Open: 1997 `Winquake.exe` interactive interop & full campaign sign-off, live `game <mod>` switching & Mods/Maps Browser, 2021 Remaster (`dopa`/`mg1`/MD5), and CSQC (`csprogs.dat`) + speedrun/multiplayer browser tooling.

- **Q1-01** Retail Quake 1 (`id1`, `hipnotic`, `rogue`) baseline sign-off and 1997 WinQuake interop. *P1, partial.*
- **Q1-05** Live `game <mod>` switching, mod stacking, `.pk3`/`.zip` archives, in-game Mods/Maps Browser, and launcher catalog polish. *P2, not started.*
- **Q1-06** Quake 1 Enhanced (2021 Remaster) content, `$qc_*` localization, `dopa`/`mg1`/Add-Ons, and optional MD5 model parity. *P2, not started.*
- **Q1-07** Client-Side QuakeC (`csprogs.dat` / `EXT_CSQC`), speedrun demo tooling, and NetQuake multiplayer browser. *P2, not started.*

Closed: Q1-02, Q1-03, Q1-04.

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

OpenAL Soft EFX reverb caching, per-map `.environments` overrides (`#9`, `#19`), `ogg_loop_count`/`ogg_ambient_track` (`#21`), the reworked input pipeline + SDL3 gamepad subsystem (`2026-12-12`), and the native SDL3 + Dear ImGui `fntech2-launcher` are landed; KFont multiline line-height and HUD `\n` newlines (`#11`) are partially landed. Open: physical listening/HRTF/device-hotplug qualification, physical SDL3 gamepad hardware sign-off (`#27`), launcher QoL, full KFont UI/console expansion (`#23`) & classic menu exposure (`#24`), unified multi-arch (`win64` + `win32`) launcher dispatch (`UXLN-03`), vanilla-to-modern experience presets & transactional settings (`UXLN-04`), and the openQ4-inspired RmlUi modern UI alternative (`UXLN-05`–`UXLN-07`, architecture in [`RMLUI_MODERN_UI.md`](RMLUI_MODERN_UI.md)).

- **AUD-01** OpenAL Soft spatial audio, EFX reverb, music, and device lifecycle qualification. *P1, partial.*
- **INP-01** SDL3 gamepad and controller input support (`#27`) across gameplay and menus. *P1, partial.*
- **UXLN-01** Standalone SDL3 + Dear ImGui game discovery launcher, demo browser, and QoL UX. *P2, partial.*
- **UXLN-02** Full KFont UI/HUD/console expansion (`#23`) and engine cvar/menu documentation (`#24`). *P2, partial.*
- **UXLN-03** Unified multi-arch launcher dispatch (`win64` + `win32`) and per-install mod/map launch UX. *P1, not started.*
- **UXLN-04** Vanilla-to-modern experience presets and transactional settings engine (draft/apply/keep-or-revert, reset marks, capability gates). *P2, not started.*
- **UXLN-05** RmlUi 6.3 core runtime (`subprojects/rmlui.wrap`), dual OpenGL/Vulkan renderer bridge, HiDPI font engine, and `ui_backend classic|modern` fallback gate. *P2, not started.*
- **UXLN-06** RmlUi optimization architecture (zero-layout-at-rest, GPU-retained geometry/SDF styling, worker prefetch, virtualized lists, `rmlui_bench`, declared budgets). *P2, not started.*
- **UXLN-07** Modern RmlUi menu suite, controller glyph prompts, `100%–200%` accessibility, zero-retail-asset profile themes, and optional modern HUD/loading overlays. *P2, not started.*

Checkpoints, acceptance and evidence: [roadmap/ux-audio-input.md](roadmap/ux-audio-input.md).

## Optional online services

Promoted from `OPT-03` under strict `GPL-2.0-or-later` engine-only boundaries ([`ONLINE_SERVICES_ABI.md`](ONLINE_SERVICES_ABI.md)): fnTech2 exposes only a clean-room, versioned dual-slot C provider ABI and hardened quiet optional loader scoped strictly to `q1re` and `q2re`, never bundles or requires external bridge libraries, quietly blocks online features with zero synthesized success when absent, and keeps player-facing documentation silent on external bridge libraries.

- **ONL-02** Live `q1re` and `q2re` online-services verification and `Q1-06` Remaster alignment. *P2, not started.*

Closed: ONL-01.

Checkpoints, acceptance and evidence: [roadmap/online-services.md](roadmap/online-services.md).

## Platforms packaging and release qualification

Windows x64 and x86 Meson presets build and pass C/Python unit tests locally; CI workflow builds Linux and Windows. Open for 1.0: full Linux x64 OpenGL/Vulkan runtime sign-off, cross-platform regression breadth, engine-only package verification, and compatibility-ledger closure (`PLAT-01`, `REL-01`). Post-1.0: native POSIX 64-bit game-module integration + Steam Deck/macOS/Linux ARM64 (`PLAT-02`) and turnkey distribution channels + Yamagi/Q2PRO/KEX migration guides (`REL-02`).

- **PLAT-01** Windows x64, Windows x86, and Linux x64 CI and runtime qualification. *P1, partial.*
- **PLAT-02** Native POSIX/64-bit game-module integration, Steam Deck, macOS (Apple Silicon), and Linux ARM64 support. *P2, not started.*
- **REL-01** Engine-only release packaging, compatibility-gate sign-off, and ordinary release verification. *P1, not started.*
- **REL-02** Turnkey cross-platform distribution channels and Yamagi / Q2PRO / KEX migration UX. *P2, not started.*

Checkpoints, acceptance and evidence: [roadmap/release.md](roadmap/release.md).

## Deferred design decisions

Four remaining deferred ambitions, not promised features: Vulkan hardware path tracing, additional id Tech 2 titles beyond the initial four profiles, higher-than-stock server tick rates, and Weighted Blended OIT transparency (`OPT-03` promoted to `ONL-01` / `ONL-02`). Promote one into a scored task with scope, rollback, and acceptance before implementing it.

Checkpoints, acceptance and evidence: [roadmap/deferred-decisions.md](roadmap/deferred-decisions.md).
