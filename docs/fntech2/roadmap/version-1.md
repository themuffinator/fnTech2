# The road to 1.0

> **Development status:** This document describes the current source tree (`0.1.0` development) and its recorded evidence, not a finished compatibility release. See the [compatibility ledger](../COMPATIBILITY.md).

Part of the [fnTech2 development roadmap](../ROADMAP.md). It defines what fnTech2 1.0 is, which roadmap tasks form the 1.0 gate, which tasks continue after 1.0, and how version numbers advance. It defines no new tasks of its own: every task below is specified in its category document.

**Status: proposed 11 December 2026; scope and open decisions are awaiting project-owner approval.** Until approved, the roadmap's priorities stand as written.

## What 1.0 is

**fnTech2's overarching mission is to serve a broad id Tech 2 lineage for every kind of player — from purists to modern enthusiasts —** across all nineteen registered profiles, and **fnTech2 1.0** establishes its first full-sign-off milestone: a complete, engine-only, modern replacement for the original and remastered Quake II engines across the core four Quake II profiles — Quake II (`q2`, including `xatrix`, `rogue`, and `ctf`), Quake II Demo (`q2-demo`), Quake II Test (`q2-test`), and Quake II Rerelease (`q2re`) — running from the player's own legitimate installations on first-class platforms with both OpenGL and Vulkan renderers performing smoothly under default settings. Every sibling id Tech 2 profile (`q1`, `q1re`, `hexen2`, `sin`, `heretic2`, `kingpin`, `daikatana`, `sof`, `anachronox`, `gravitybone`, `tfol`, `aqtion`, `dday`, `paintball2`, `ufoai`) remains accessible in every `1.0` build with its documented status in [`COMPATIBILITY.md`](../COMPATIBILITY.md) and advances independently without blocking `1.0`.

- **Platforms:** Windows x64 (`q2re` and 64-bit play), Windows x86 (native 32-bit retail `gamex86.dll` support for `q2`, `q2-demo`, `q2-test`), and Linux x64 are the 1.0 platforms. macOS and ARM64 targets do not block 1.0.
- **Default-on features block 1.0; opt-in features do not.** Everything enabled by default (OpenGL and Vulkan renderers, shadow mapping, bloom/post-processing, MSAA, OpenAL spatial audio, SDL3 input) must pass its correctness and performance gates. Opt-in or experimental features (standalone launcher, Ironwail-style indirect/bindless fast paths if optional, runtime bots beyond core compatibility, deferred `OPT` tracks) continue after 1.0.
- **Compatibility gates:** Every applicable gate for `q2`, `q2-demo`, `q2-test`, and `q2re` in [`COMPATIBILITY.md`](../COMPATIBILITY.md) must reach `PASS` (or have an explicitly documented, accepted non-goal recorded in the ledger) before tagging `1.0.0`.
- **Out of scope for 1.0:** Everything listed in [After 1.0](#after-10). Those tasks stay active on the roadmap as `1.x` work.

## The 1.0 gate

**16 / 24 gate tasks closed.** A gate task closes 1.0 to the scope stated in its row; any broader ambition inside the task continues after 1.0.

| Task | Area | Scope for 1.0 |
| --- | --- | --- |
| **PROF-02** | Profiles | Deterministic marker probing and unambiguous `auto` detection across `q2`, `q2-demo`, `q2-test`, and `q2re`, rejecting mixed installs cleanly. *(Closed.)* |
| **PROF-03** | Profiles | Strict per-profile module ABI isolation and clear x86/x64 mismatch diagnostics (`gamex86.dll` vs. `game_x64.dll`). *(Closed.)* |
| **PROF-04** | Profiles | Profile-scoped `q2proto` handshake, server advertisement, and demo admission with zero cross-profile leakage. *(Closed.)* |
| **CORE-01** | Core | Core stability parity (`#20` freeze-frame lerp, `SCR_AddPOI` NULL guard, removal of renderer `CVAR_USERINFO`/`CVAR_SERVERINFO` pollution, Linux SDL3 check). *(Closed.)* |
| **CORE-02** | Core | High-refresh frame pacing without client 100% CPU busy-spin, accurate `r_maxfps`, adaptive vsync / `FIFO_RELAXED`, and X11/Wayland vsync fixes. *(Closed.)* |
| **Q2CL-01** | Games | Classic `q2` (`baseq2`, `xatrix`, `rogue`, `ctf`) retail `gamex86.dll` play, retail `3.20` saves, demos, and bidirectional peer interop. |
| **Q2DT-01** | Games | `q2-test` October 1997 pre-release retail contract audit, isolated x86 boundary adapter, single-player play, saves, and demos. *(Closed.)* |
| **Q2DT-02** | Games | `q2-demo` official shareware/demo (`3.05`–`3.20`, protocols `26`–`34`) archive, module, and demo-loop coverage. |
| **Q2RE-01** | Games | `q2re` retail `game_x64.dll`, campaigns, expansions, saves, KEX demos (`#22`), and bidirectional `quake2ex_steam.exe` interop. |
| **REND-01** | Rendering | Modular in-process `refexport_t` boundary, dynamic `VK_NO_PROTOTYPES` Vulkan backend, and Windows x64/x86 GL/VK parity. *(Closed.)* |
| **REND-02** | Rendering | End-to-end `q2re` dynamic lighting and shadowmapping pipeline across BSP `pvs2`, client, shared frontend, OpenGL, and Vulkan. *(Closed.)* |
| **REND-03** | Rendering | True MSAA with GLSL post-processing (`#25`) and Vulkan MSAA continuity across DOF and resolution scaling. *(Closed.)* |
| **REND-05** | Rendering | Resolution of every audit spec/correctness defect (64-bit `statebits`, GL shadow FBO, VK 128 B push constants, sync/LIFO hazards) plus Linux & multi-vendor Vulkan/GL driver breadth. |
| **PERF-01** | Performance | Unified OpenGL/Vulkan GPU/CPU telemetry, profiling bug fixes, repeatable benchmark suite, and declared frame-time budgets. *(Closed.)* |
| **PERF-02** | Performance | Elimination of mid-frame Vulkan `vkQueueWaitIdle` stalls, OpenGL stale `dlightbits`, and per-draw upload stalls via persistent/ring buffers. *(Closed.)* |
| **PERF-03** | Performance | Vulkan VRAM suballocation, persisted `VkPipelineCache`, OpenGL shader binary/parallel compile, and load-time upload batching. *(Closed.)* |
| **PERF-04** | Performance | Vulkan world PVS/areabits/frustum culling, indexed material-sorted world batches, OpenGL hash-collision fix, and per-batch dlight admission. *(Closed.)* |
| **PERF-05** | Performance | Hardware Early-Z restoration (discard-free opaque shaders), backface culling, and elimination of default Vulkan bloom extra geometry passes/copies. *(Closed.)* |
| **PERF-06** | Performance | GPU-resident shadow casting, shadow frontend CPU/memory pruning, static/dynamic caster split, and stopping redundant `gl_shadows 2` CPU planar shadows under shadowmaps. *(Closed.)* |
| **PERF-07** | Performance | Pre-multiplied `view_proj`, hardware GL PCF, hoisted VK pool switch, and clustered dynamic lighting meeting multi-dlight frame budgets. *(Closed.)* |
| **AUD-01** | Audio | OpenAL Soft spatial audio, EFX reverb, music, and physical listening/device-lifecycle verification on `q2` and `q2re`. |
| **INP-01** | Input | SDL3 gamepad and controller input (`#27`) verified for `q2re` and classic gameplay and menus. |
| **PLAT-01** | Platforms | Windows x64, Windows x86, and Linux x64 clean builds, CI suites, and runtime smoke/parity sign-off. |
| **REL-01** | Release | Engine-only final packages verified against `COMPATIBILITY.md` and published as ordinary releases per `RELEASING.md`. |

## Decisions before the gate is final

### D1. Linux x64 GPU vendor breadth for 1.0

Windows x64/x86 parity is currently verified on NVIDIA RTX 4060 and Intel Iris Xe; physical AMD hardware and Linux X11/Wayland Vulkan runs are still open (`REND-05`, `PLAT-01`).

- **Option A (proposed):** 1.0 qualifies Windows (x64 + x86) and Linux x64 across at least two GPU vendors on both OpenGL and Vulkan, with automatic fallback to OpenGL on untested drivers.
- **Option B:** 1.0 qualifies Windows first and ships Linux Vulkan marked *Experimental* until second-vendor Linux hardware evidence lands.

### D2. Demo and `q2-test` breadth vs. 1.0

`AGENTS.md` defines the `1.0` core milestone around all four foundational Quake II profiles (`q2`, `q2-demo`, `q2-test`, `q2re`), with `q2-test` (`Q2DT-01`) already closed (`4 / 4` `PASS`).

- **Option A (proposed):** Keep `Q2DT-01` (`q2-test`, closed) and `Q2DT-02` (`q2-demo`) inside the 1.0 gate, honoring the full core Quake II milestone.
- **Option B:** Allow an intermediate `0.x` milestone with `q2` + `q2re` complete while keeping `1.0.0` gated on all four core Quake II profiles.

### D3. Windows release signing

`REL-01` accepts either signed Windows binaries or an explicit documented decision to ship unsigned builds with SHA-256 manifests.

## After 1.0

Every other open task, keeping its assigned priority. These remain scheduled on the roadmap but do not block 1.0:

- **Core runtime & storage UX:** `CORE-05`.
- **Quake II ecosystem, KMQuake2/Lazarus mods, and multiplayer:** `Q2CL-02`, `Q2CL-03`, `Q2MP-01`.
- **Quake 1 and community ecosystem:** `Q1-01`.
- **Rendering (SSR/contact shadows, light cookies/IES/coronas/dynamic GI, extended PBR, optional 1-bounce portals/cameras, blue-noise PCF/lit smoke/reactive decals/LUTs, CAS/TAA, and model subdivision/`glTF 2.0`):** `REND-14`, `REND-15`, `REND-16`, `REND-17`, `REND-18`, `REND-19`, `REND-20`.
- **Renderer performance (progressive mip streaming, unified residency, & adaptive/per-face/dual-cube point shadows):** `PERF-13`.
- **Bots and navigation:** `BOT-01`.
- **Audio, motion/high-refresh input, UX, KFont, RmlUi modern UI, Entity/Lookdev/Profiler Editor, console/capture/camera-rig tools, and launcher:** `AUD-02`, `AUD-03`, `AUD-04`, `INP-02`, `INP-03`, `UXLN-01`, `UXLN-02`, `UXLN-06`, `UXLN-07`, `UXLN-08`, `UXLN-09`, `UXLN-10`.
- **Optional online services (`q1re` / `q2re`):** `ONL-02`.
- **Platforms, turnkey distribution, engine sidecar package, & offline HTML manual:** `PLAT-02`, `REL-02`, `REL-03`.

## Version numbers

- [`version/fntech2_version.h`](../../../version/fntech2_version.h) is the single source of truth (`MAJOR.MINOR.PATCH`, tags `vX.Y.Z`, `TWEAK = 0`).
- **Before 1.0 (`0.x`)**: feature or compatibility-milestone releases raise `MINOR` (`0.2.0`, `0.3.0`, ...); fix-only releases raise `PATCH`.
- **From 1.0 (`1.x`)**: `PATCH` preserves save, config, demo, and protocol compatibility; `MINOR` adds features while preserving existing profile contracts; `MAJOR` is reserved for breaking distribution/ABI changes.
- **Ordinary releases only**: Per [`AGENTS.md`](../../../AGENTS.md) and [`RELEASING.md`](../RELEASING.md), create ordinary draft releases for review and publish them as ordinary releases — never mark a GitHub release as a prerelease.

## Maintaining this gate

- When a gate task closes, update the count above (`**X / Y gate tasks closed.**`), its category document, and `ROADMAP.md` in the same commit. `tests/roadmap_contract_tests.py` fails when counts drift, an unknown or duplicate task appears, or any open roadmap task is omitted from both `The 1.0 gate` and `After 1.0`.
- New roadmap tasks default to [After 1.0](#after-10) unless the project owner explicitly promotes them into the gate.
