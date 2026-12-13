# Roadmap baseline and dependencies

> **Development status:** This document describes the current source tree (`0.1.0` development) and its recorded evidence, not a finished compatibility release. See the [compatibility ledger](../COMPATIBILITY.md).

Part of the [fnTech2 development roadmap](../ROADMAP.md): review provenance, pinned upstream lineage, behavior every change must preserve, and the dependency order between workstreams.

## Review provenance

Reconciled 11 December 2026 against committed source through `4f837f738e36bf7a6c86552c63ca2e57c3f92c64` and the four dated engineering records in `docs/fntech2/`:

- [2026-12-11 bootstrap baseline](../2026-12-11-bootstrap-baseline.md) (`9dfedd9d`)
- [2026-12-11 Vulkan renderer parity](../2026-12-11-vulkan-renderer-parity.md) (`b1c3041c`)
- [2026-12-11 `q2re` dlight & shadowmapping](../2026-12-11-q2re-dlight-shadowmapping.md) (`4f837f73`)
- [2026-12-11 renderer performance audit](../2026-12-11-renderer-performance-audit.md) (`4f837f73`, static `Source` audit)

Uncommitted changes and other branches are not credited. This roadmap reorganization and renderer audit did not rerun gameplay benchmarks or qualify a release package; each dated record keeps its own tested commit, architecture, host GPU, and limits.

## Status reconciliation in this review

- **Profiles and core runtime**: Since bootstrap (`9dfedd9d`), commits `54e36278`, `0f2e0eb1`, `c588572d`, `df658279`, and `01faf568` landed classic API v3 dispatch (`#1`), deferred DLL unload (`#2`), portable mode (`#16`), local-first `basedir` diagnostics (`#15`), classic `mapdb` fallback (`#14`), `restart_level` (`#17`), `SVF_INSTANCED` (`#18`), `bobskip` (`#5`), `RDF_NO_WEAPON_LERP` (`#6`), `PRINT_NO_NOTIFY` (`#7`), `PF_LocalSound` (`#8`), EFX reverb caching/overrides (`#9`, `#19`), Ogg loop/ambient music (`#21`), SDL3 `3.4.22`, and unified wide/tall `common/aspect.h` scaling. Installation marker probing (`PROF-02`), strict arch/ABI boundaries (`PROF-03`), protocol isolation (`PROF-04`), `#20`, and audit-discovered client/vsync defects remain open.
- **Rendering architecture**: `REND-01` (modular GL/VK boundary + Windows x64/x86 parity) and `REND-02` (`q2re` dlight/shadowmapping pipeline) are closed on Windows x64/x86 with dated records. Linux/macOS driver breadth, MSAA with GLSL post-processing (`#25`), supersampling (`#26`), and audit-discovered spec/correctness defects are split cleanly into `REND-03`, `REND-04`, and `REND-05`, while optional hardware path tracing is deferred to `OPT-01`.
- **Renderer performance**: Static inspection at `4f837f73` identified critical structural bottlenecks under default settings (Vulkan full-map unculled world rendering, mid-frame 10 Hz lightmap `vkQueueWaitIdle` stalls, OpenGL stale `surf->dlightbits`, disabled Early-Z/backface culling, double planar+mapped shadow rendering, per-view CPU shadow rebuilding, monolithic 64-dlight shader loops, and zero `VkPipelineCache` / VRAM suballocator). These are planned systematically into `PERF-01` through `PERF-10`, incorporating Ironwail-style GPU-driven techniques where measurements justify them.
- **Bots and navigation**: Clean-room Recast/Detour navmesh + 3D `VolumeNav` + bot brain landed in `ff4d0fb6` with unit tests; dated soak/p95 records and gametype/classic-profile breadth are tracked under `BOT-01` and `BOT-02`.

## Pinned upstream and reference baseline

| Source | Role | License / policy | Pinned commit |
| --- | --- | --- | --- |
| [Paril/q2repro](https://github.com/Paril/q2repro) (`rerelease-game`) | Direct engine baseline | GPL-2.0-or-later | `d9b759715e798cdba37200998607152480231850` |
| [res2k/q2proto](https://github.com/res2k/q2proto) | Wire/demo protocol submodule | GPL-2.0-or-later | `17cdce41baa1032dee9e79cfe2f110a90f7b13e8` |
| [themuffinator/fnTech3](https://github.com/themuffinator/fnTech3) | Sister unified engine, launcher, audio/render/tooling/RT & loading patterns | GPL-2.0-or-later | `0e007edab1cab21a785e3505b11188ab3641eef3` (baseline), inspected through `b2f4f37e35e5d06dadb94892c386a86c8b947131` ([2026-12-13 review](../2026-12-13-fntech3-advancements-review.md)) |
| [DarkMatter-Productions/WORR](https://github.com/DarkMatter-Productions/WORR) | Vulkan/GL parity & renderer adaptation | GPL-2.0-or-later | `cae4f51b8c6a6cda5a18419ac54645c0a767adb9` |
| [andrei-drexler/ironwail](https://github.com/andrei-drexler/ironwail) | GPU-driven rendering architectural reference | GPL-2.0-or-later (reference only) | Architectural patterns only (no code imported) |
| [id-Software/Quake](https://github.com/id-Software/Quake) | Quake 1 (`q1`) engine, QuakeC VM & NetQuake reference specification | GPL-2.0-or-later (reference specification) | Retail `1.09` / WinQuake baseline |
| [themuffinator/openQ4](https://github.com/themuffinator/openQ4) | RmlUi retained UI, transactional settings/presets, bounded jobbing, shadowmapping/CSM, volumetric radiometry, HDR output & PBR math inspiration | GPL-3.0 engine / SDK-EULA game (reference only — no code imported) | Architectural, UX & optimization patterns only (`RMLUI_MODERN_UI.md`, [2026-12-13 modern renderer plan](../2026-12-13-modern-renderer-architecture-plan.md), inspected at `f171761c31731cd644eb839a5d32ce1c5ae81fc0`) |
| [mikke89/RmlUi](https://github.com/mikke89/RmlUi) | Planned modern retained UI core library (`UXLN-05`–`UXLN-07`) | MIT (`GPL-2.0-or-later` compatible) | Planned `6.3` via `subprojects/rmlui.wrap` |
| [yquake2/yquake2](https://github.com/yquake2/yquake2) | Yamagi Quake II UX & feature comparison reference (`CORE-03`, `REND-07`, `AUD-02`, `INP-02`, `UXLN-08`) | GPL-2.0-or-later (reference only — no code imported) | UX & architectural patterns only ([2026-12-13 UX scrutiny](../2026-12-13-yamagi-kmquake2-ux-scrutiny.md)) |
| [Knightmare66/kmquake2](https://github.com/Knightmare66/kmquake2) | KMQuake2 / Lazarus UX, visual FX & mod-ecosystem reference (`Q2CL-03`, `REND-06`, `UXLN-08`) | GPL-2.0-or-later (reference only — no code imported) | UX & architectural patterns only ([2026-12-13 UX scrutiny](../2026-12-13-yamagi-kmquake2-ux-scrutiny.md)) |

## Current baseline to preserve

All twelve architecture invariants in [`AGENTS.md`](../../../AGENTS.md) remain binding across every track:

| Area | Current implementation and boundary |
| --- | --- |
| Startup profiles | `com_gameProfile` (`q1`, `q2`, `q2-demo`, `q2-test`, `q2re`, `gravitybone`, `tfol`, `aqtion`, `dday`, `paintball2`, `auto`) initializes before `FS_Init`, network setup, or module loading and locks `CVAR_ROM` for the process lifetime. All ten registered profiles stay accessible in every build. |
| Native module boundaries | Retail `q2`, `q2-demo`, and `q2-test` ship 32-bit x86 `gamex86.dll` (`win32-dev`), while retail `q2re` ships 64-bit x64 `game_x64.dll` (`win64-dev`). Never mix structures across frozen classic API v3 (`game3_proxy`) and `q2re` (`GetGameAPI`/`GetCGameAPI`) boundaries. |
| Clean-room & packaging | Strictly engine-only `GPL-2.0-or-later`. Never redistribute retail assets, retail DLLs, `Q2Game.kpf`, or proprietary runtimes; never use proprietary or reverse-engineered engine code (including KEX). Isolated `+set homedir` never writes to retail folders or `Saved Games`. |
| Dual renderers | Modular in-process `refexport_t` dispatch (`r_renderer` = `opengl` or `vulkan`, live switching via `CL_RestartRefresh`, automatic OpenGL fallback, dynamic `VK_NO_PROTOTYPES` loader on x64 and x86). Every optimization must preserve GL/VK visual parity and classic-hardware fallback. |
| Aspect ratio & SDL3 | Shared `common/aspect.h` Hor+/Vert+ FOV and rotationally symmetric UI scaling (`320x240` floor), bundled SDL3 `3.4.22` video/audio/input drivers, and `win32wgl` desktop fallback. |
| Bots & navigation | Narrow `extern "C"` server facade (`inc/server/bot_api.h`) keeping Recast/Detour and bot brain isolated from frozen `game.h` / `game3_proxy` POD layouts; `bot_nav_backend legacy` preserves `.nav` loading. |

## Delivery sequence and dependencies

| Stage | Work to conduct | Exit condition |
| --- | --- | --- |
| 1. Bootstrap and baseline — complete | `PROF-01`, `REND-01`, `REND-02`, and the 11 December renderer performance audit | Immutable profile catalog, dual GL/VK parity on Windows, `q2re` dlight/shadowmapping pipeline, and line-pinned static audit exist. |
| 2. Isolation, correctness, and measurement — in progress | `PROF-02` through `PROF-04`, `CORE-01`, `CORE-02`, `REND-05`, `PERF-01`, `PERF-02` | Profiles self-detect and isolate cleanly, audit crash/spec/sync hazards are fixed, and repeatable OpenGL/Vulkan frame-time telemetry and budgets are live. |
| 3. Core game compatibility and renderer budgets | `Q2CL-01`, `Q2DT-01`, `Q2DT-02`, `Q2RE-01`, `REND-03`, `PERF-03` through `PERF-07`, `AUD-01`, `INP-01` | All four initial profiles pass applicable runtime/interop gates in `COMPATIBILITY.md`, MSAA works with post-processing, and structural GPU/CPU bottlenecks meet declared budgets. |
| 4. Ironwail-style GPU modernization and UX | `PERF-08` through `PERF-10`, `REND-04`, `BOT-01`, `BOT-02`, `UXLN-01`, `UXLN-02`, `UXLN-04` through `UXLN-07` | GPU-driven lighting/lightstyles/indirect/bindless paths, supersampling, bots soak, full KFont/docs, standalone launcher, vanilla-to-modern presets, and RmlUi modern UI meet their acceptance & performance gates with classic fallback intact. |
| 5. Platform and release qualification | `PLAT-01`, `REL-01` | Exact engine-only packages pass Windows x64, Windows x86, and Linux x64 automated, visual, and compatibility-ledger release gates. |
| 6. De facto Quake II ecosystem & turnkey distribution | `CORE-03`–`04`, `Q2CL-02`–`03`, `Q2MP-01`, `REND-06`–`08`, `PERF-11`, `AUD-02`–`03`, `INP-02`, `UXLN-03`, `UXLN-08`–`10`, `PLAT-02`, `REL-02`–`03` | Unified Windows x64+x86 auto-dispatch, native POSIX 64-bit game modules, Steam Deck / macOS / Linux ARM64, community & KMQuake2/Lazarus mod/mega-map & Q2PRO multiplayer parity, opt-in combat/retro/HDR/liquid/visibility FX & GLES 3.0, loading acceleration, native gyro/Flick Stick/haptics, acoustic occlusion/hotplug/zones & SP/window QoL, 3D Entity Editor & interactive console/capture suite, and turnkey Flatpak/AppImage/installer distribution, `fntech2-pkg.fnz` sidecars & offline HTML manual are verified. |
| 7. Next-generation modern rendering & multi-core jobbing | `PERF-12`, `REND-09`, `REND-10`, `REND-11`, `REND-12` | Bounded parallel job system, truthful 4-tier hardware capability ladder & renderer ceiling fixes (`PERF-12`), true scene-referred linear HDR & color/gamma management (`REND-09`), unified legacy + PBR materials & IBL (`REND-10`), zero-tweak realtime modern lighting + openQ4-inspired shadowing/Sun CSM (`REND-11`), and scalable froxel/raymarch volumetric lighting & fog (`REND-12`) meet GL/VK parity, hardware-tier scaling, and exact zero-cost rollback gates. |

Independent workstreams may run in parallel once their predecessors close. Key dependencies:

| Work | Required predecessor or boundary |
| --- | --- |
| Game-profile retail sign-off (`Q2CL-01`, `Q2DT-01..02`, `Q2RE-01`) | `PROF-02` marker probing, `PROF-03` strict ABI/arch checks, and `PROF-04` protocol admission isolation should close first so profile tests never cross-contaminate. |
| Every renderer optimization (`PERF-02` through `PERF-10`) | `PERF-01` unified telemetry, benchmark scenes, and declared budgets first so every optimization proves real frame-time / tail improvement and pixel parity on both OpenGL and Vulkan. |
| Vulkan world MDI/bindless & compute culling (`PERF-09`) | Requires `PERF-03` (`VkPipelineCache` + VRAM suballocator), `PERF-04` (indexed, material-sorted PVS/frustum world batches), and `PERF-05` (Early-Z / discard-free opaque pipelines). Classic non-bindless / non-MDI fallback must remain functional. |
| Clustered dynamic lighting (`PERF-07`) & GPU lightstyles (`PERF-08`) | Builds on `PERF-02` persistent ring/async uploads and `PERF-04` per-batch lighting admission. Classic UBO dlight loops and CPU lightmap fallback stay selectable for GL < 4.3 / constrained Vulkan 1.0 hardware. |
| GPU-resident shadow casting (`PERF-06`) | Coordinates with `REND-05` (64-bit `statebits`, shadow FBO draw-buffer fix, 128 B push-constant fix) and `PERF-05` (Early-Z / culling). Keeps exact pixel parity against `2026-12-11-q2re-dlight-shadowmapping.md` captures. |
| MSAA + post-processing (`REND-03`) & supersampling (`REND-04`) | Coordinate with `PERF-05` (MSAA `STORE_OP_DONT_CARE` / transient attachments, merged post+UI pass) and `REND-05` (fixing `VK_RecreateSceneTargets` attachment resize and `renderArea` scaling). |
| Render-thread decoupling (`PERF-10`) | Gated by `PERF-01` through `PERF-07` measurements showing main-thread submission remains a real bottleneck after CPU waste is removed; must keep single-threaded deterministic fallback. |
| Standalone launcher (`UXLN-01`) & dual-arch dispatch (`UXLN-03`) | Reuse `PROF-02` (`Com_ProbeGameProfileMarkers`) and `PROF-03` (`Com_ProbeBinaryArchitecture`) so launcher detection and x64/x86 binary selection never diverge from engine profile validation. |
| Vanilla-to-modern presets (`UXLN-04`) & RmlUi modern UI (`UXLN-05`–`UXLN-07`) | `UXLN-04` supplies the shared preset/transaction layer for both classic and modern UIs; `UXLN-05` builds on `PERF-02`/`PERF-03`/`PERF-05` GL/VK rings, slab suballocator, and merged UI pass; `UXLN-06` enforces `PERF-01`-aligned UI telemetry & budgets before `UXLN-07` surfaces `INP-01` gamepad glyphs, `BOT-02` server controls, `Q2MP-01`/`Q1-07` browsers, and `Q2CL-02`/`Q1-05` mod pickers while keeping `ui_backend classic` permanently zero-cost and intact. |
| Community mods & Q2PRO multiplayer ecosystem (`Q2CL-02`, `Q2CL-03`, `Q2MP-01`) | Build on closed `Q2CL-01` and `Q2RE-01` core compatibility gates plus `UXLN-02` KFont/menu upgrades so mod switching, KMQuake2/Lazarus campaigns, server filtering, and demo scrubbing preserve strict profile walls (`Q2CL-03` coordinates `func_reflect` planar mirrors with `REND-06`). |
| Yamagi/KMQuake2-surpassing UX, audio, motion input & retro/FX polish (`CORE-03`, `REND-06`, `REND-07`, `AUD-02`, `INP-02`, `UXLN-08`) | `AUD-02` builds on `AUD-01`, `INP-02` builds on `INP-01` SDL3 gamepad infrastructure, `REND-06` builds on `PERF-06`/`PERF-07` GPU shadowmaps & clustered lights, `REND-07` coordinates with `REND-04` render scaling and `UXLN-04` presets, and `UXLN-08` builds on `UXLN-03`/`UXLN-04`/`UXLN-07` while keeping every modern FX strictly opt-in with zero `Vanilla`/`Competitive` overhead. |
| fnTech3 sister-engine advancements (`CORE-04`, `REND-08`, `PERF-11`, `AUD-03`, `UXLN-09`, `UXLN-10`, `REL-03`) | `CORE-04` complements `CORE-03` windowing/gamma/OOM safety; `REND-08` builds on `REND-03` MSAA, `REND-06` particles, and `PERF-06`/`PERF-07` shadowmaps (coordinating OS HDR output with `REND-09` and `.lights.json` sidecars with `REND-11`); `PERF-11` extends `PERF-03`/`PERF-08` and consumes `PERF-12`'s bounded job system; `AUD-03` builds on `AUD-01`/`AUD-02`; `UXLN-09` pairs with `CORE-03` `.ent` overrides and reuses `subprojects/imgui`; `UXLN-10` reuses linked FFmpeg for video capture; and `REL-03` packages engine-owned `.azb`/`.lights.json`/`.fog`/`.ent` sidecars & offline HTML guides strictly under engine-only release audits. |
| Holistic modern renderer suite (`PERF-12`, `REND-09`–`REND-12`) | `PERF-12` (bounded parallel job system, 4-tier hardware capability ladder, GL `glProgramKey_t`, lightweight GL/VK render-graph, SSBO light/shadow/cluster scaling, 32-bit VA/VRAM hardening) unblocks `REND-09`–`REND-12` and accelerates `PERF-08`–`PERF-11`; `REND-09` (linear HDR & color/gamma) precedes `REND-10` (unified legacy + PBR/IBL), `REND-11` (zero-tweak realtime lighting & openQ4-inspired shadowing/Sun CSM), and `REND-12` (compute froxel + Tier 1 raymarch volumetrics), while preserving exact zero-cost classic/Tier 0–1 rollback throughout. |
| POSIX native modules, Steam Deck/macOS (`PLAT-02`) & turnkey distribution (`REL-02`) | Require `PLAT-01` Linux x64 sign-off, `REL-01` engine-only release audits, `INP-01` physical controller qualification, and `UXLN-03` unified Windows multi-arch launcher dispatch. |
| Quake 1 mega-map & community track (`Q1-02`–`Q1-07`) | Builds on the `Q1-01` retail baseline (`b53505f9`), shares the dual OpenGL/Vulkan renderer (`REND-01`/`PERF-04`–`PERF-09` benefit massive `BSP2`/`BSPX` maps like *Arcane Dimensions*), reuses `src/common/md5.c` for optional 2021 Remaster models (`Q1-06`), and reuses `PROF-02` / `UXLN-01` for launcher mod discovery (`Q1-05`). |
| Deferred ambitions (`OPT-01` through `OPT-05`) | Require an explicit scope, clean-room license, target hardware, and rollback decision before entering a scored roadmap category; never block `1.0`. |
