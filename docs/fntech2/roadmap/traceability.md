# Report and issue traceability

> **Development status:** This document describes the current source tree (`0.1.0` development) and its recorded evidence, not a finished compatibility release. See the [compatibility ledger](../COMPATIBILITY.md).

Part of the [fnTech2 development roadmap](../ROADMAP.md): GitHub issues and dated engineering records mapped to the roadmap work items that own them.

Locally reconciled 11 December 2026 against `themuffinator/fnTech2` issues `#1`–`#28` and committed source through `4f837f73`. GitHub remains the source of truth for live issue discussion; this table connects every tracked issue to its owning roadmap task without creating a second backlog.

## Open GitHub issues

| Issue | Owning task | Current status and remaining acceptance |
| --- | --- | --- |
| [#20: Fix level exit freeze-frame view angle, origin, and color fade lerp](https://github.com/themuffinator/fnTech2/issues/20) | `CORE-01` | Fixed in source (Slice 1: `check_player_lerp` `PM_FREEZE` transition dup, `ps->pmove.pm_type < PM_DEAD` origin prediction guard, `lerp_screen_blend()` fixing fade-in snap & fade-out RGB darkening, covered by `core_pacing_isolation_source_tests.py`). |
| [#22: Complete cgame lifecycle and demo playback verification for Rerelease demos](https://github.com/themuffinator/fnTech2/issues/22) | `Q2RE-01` | Open: requires retail KEX (`2022`) and Q2REPRO (`1038`) demo recording/playback and `cgame` init/shutdown/seek verification recorded in a dated `q2re` evidence report. |
| [#23: Expand KFont rendering support across UI, HUD, and console components](https://github.com/themuffinator/fnTech2/issues/23) | `UXLN-02` | Partially fixed (`SCR_DrawKStringMultiStretch` line height in `0f2e0eb1`). Still open: `CG_SCR_FontLineHeight(scale)` and `CG_MeasureKFontWidth()` (`src/client/cgame.c:238-285`) omit `* scale`, and menus/console/engine HUD still hardcode fixed-width `conchars`. |
| [#24: Document new and changed engine cvars and expose key settings in menus](https://github.com/themuffinator/fnTech2/issues/24) | `UXLN-02` | Open: audit and document fnTech2/q2repro/renderer/bot cvars in player guides and expose key player-facing controls cleanly in `fntech2.menu`. |
| [#25: Support MSAA anti-aliasing with GLSL shader post-processing (`gl_shaders 1`)](https://github.com/themuffinator/fnTech2/issues/25) | `REND-03` | Open: OpenGL `FBO_SCENE` (`src/refresh/texture.c:1718-1753`) is single-sampled, discarding 3D MSAA whenever default `gl_bloom 1` or `gl_color_correction 1` is active; Vulkan supports MSAA resolve but falls back to 1× under DOF or resolution scaling (`vk_main.c:4709-4729`). |
| [#26: Add `gl_resolution_scale` render-scale and supersampling cvar](https://github.com/themuffinator/fnTech2/issues/26) | `REND-04` | Partially implemented via `r_resolutionscale` (`0.1..1.0` on GL and VK). Still open: `gl_resolution_scale` cvar alias, `> 1.0` supersampling, nearest/linear upscale filter option, GPU-timed GL adaptive mode, and fixing VK scaled `renderArea` / attachment resize defects. |
| [#27: Add SDL3 gamepad and controller input support](https://github.com/themuffinator/fnTech2/issues/27) | `INP-01` | Open: bundled SDL3 `3.4.22` enables HIDAPI/RawInput controller backends (`df658279`), but engine gamepad binding, stick/trigger curves, aim/menu navigation, and hotplug lifecycle are not yet implemented. |
| [#28: Add shadow mapping support for shadow-casting lights](https://github.com/themuffinator/fnTech2/issues/28) | `REND-02`, `PERF-06`, `PERF-07` | Core `q2re` shadowmapping pipeline landed and verified in `4f837f73` ([record](../2026-12-11-q2re-dlight-shadowmapping.md), closing `REND-02`). Issue remains open on GitHub until GPU-resident shadow casting, frontend pruning, and performance/sun-shadow refinements (`PERF-06`, `PERF-07`) are triaged for closure. |

## Closed GitHub issues (committed on `main`)

| Issues | Commit(s) | Owning task | Summary |
| --- | --- | --- | --- |
| [#1](https://github.com/themuffinator/fnTech2/issues/1), [#2](https://github.com/themuffinator/fnTech2/issues/2), [#4](https://github.com/themuffinator/fnTech2/issues/4), [#7](https://github.com/themuffinator/fnTech2/issues/7), [#8](https://github.com/themuffinator/fnTech2/issues/8), [#10](https://github.com/themuffinator/fnTech2/issues/10), [#17](https://github.com/themuffinator/fnTech2/issues/17), [#18](https://github.com/themuffinator/fnTech2/issues/18) | `54e36278` | `PROF-03`, `CORE-01` | Profile-scoped API v3 dispatch, deferred DLL unload past `longjmp`, `SV_Endgame_f` fix, `PRINT_NO_NOTIFY`, `PF_LocalSound`, `SV_GetSaveInfo` side-effect fix, `restart_level`, `SVF_INSTANCED`. |
| [#3](https://github.com/themuffinator/fnTech2/issues/3) | `b4675207` | `PROF-01` | Documented `git clone --recurse-submodules` in `BUILD.md` and `README.md`. |
| [#5](https://github.com/themuffinator/fnTech2/issues/5), [#6](https://github.com/themuffinator/fnTech2/issues/6), [#9](https://github.com/themuffinator/fnTech2/issues/9), [#11](https://github.com/themuffinator/fnTech2/issues/11), [#12](https://github.com/themuffinator/fnTech2/issues/12), [#13](https://github.com/themuffinator/fnTech2/issues/13), [#19](https://github.com/themuffinator/fnTech2/issues/19), [#21](https://github.com/themuffinator/fnTech2/issues/21) | `0f2e0eb1` | `CORE-01`, `AUD-01`, `UXLN-02` | `bobskip`, `RDF_NO_WEAPON_LERP`, reverb `.environments` cache & per-map overrides, HUD `\n` & KFont `line_height`, `GL_Ortho` rounding fix, `RF_STAIR_STEP` smoothing, `ogg_loop_count`/`ogg_ambient_track`. |
| [#14](https://github.com/themuffinator/fnTech2/issues/14), [#15](https://github.com/themuffinator/fnTech2/issues/15), [#16](https://github.com/themuffinator/fnTech2/issues/16) | `c588572d` | `CORE-01` | Classic `mapdb` campaign fallback, local-first `basedir` diagnostics, portable homedir mode (`fs_portable` / `portable.txt`), regression tests. |

## Dated engineering records

| Record | Owning task(s) | Scope |
| --- | --- | --- |
| [2026-12-11 bootstrap baseline](../2026-12-11-bootstrap-baseline.md) | `PROF-01` | Repository bootstrap, pinned upstream baseline, immutable `com_gameProfile` catalog, `homedir` isolation, initial C/Python tests. |
| [2026-12-11 Vulkan renderer parity](../2026-12-11-vulkan-renderer-parity.md) | `REND-01`, `Q2CL-01`, `Q2RE-01` | Modular `refexport_t` dispatch, dynamic `VK_NO_PROTOTYPES` loader (Win64/Win32), OpenGL/Vulkan visual parity and zero-leak live switching. |
| [2026-12-11 `q2re` dlight & shadowmapping](../2026-12-11-q2re-dlight-shadowmapping.md) | `REND-02`, `Q2RE-01` | End-to-end BSP `pvs2`, server replication, flashlight/dlight hardening, shared shadow frontend, and GL/VK shadowmapping verification (`0` Vulkan VUIDs). |
| [2026-12-11 renderer performance audit](../2026-12-11-renderer-performance-audit.md) | `PERF-01`–`PERF-10`, `REND-03`–`REND-05`, `CORE-01`–`CORE-02` | Line-pinned static GPU/CPU bottleneck audit across OpenGL, Vulkan, shaders, shared frontend, client submission, and presentation drivers, plus Ironwail-style modernization plan. |
| [2026-12-11 game management & Blendo verification](../2026-12-11-game-management-and-blendo-verification.md) | `PROF-02`, `UXLN-01` | Unified 6-profile game manager (`Com_ProbeGameProfileMarkers`), native SDL3 + Dear ImGui `fntech2-launcher`, and Gravity Bone / TFoL KMQuake2 support. |
| [2026-12-11 profile isolation & core pacing](../2026-12-11-profile-isolation-and-core-pacing.md) | `PROF-02`–`PROF-04`, `CORE-01`, `CORE-02` | PE/ELF binary architecture probing, cross-profile ABI/protocol isolation, `#20` freeze-frame lerp, `SCR_AddPOI` guard, renderer cvar hygiene, sub-ms hybrid pacing, and adaptive vsync. |
| [2026-12-11 renderer performance baseline](../2026-12-11-renderer-performance-baseline.md) | `PERF-01`, `REND-05` | All 9 audit code/spec defects fixed, NVIDIA RTX 4060 `0`-VUID validation, unified `FNTECH2_PERF_JSON` telemetry, `scripts/bench_renderers.py`, and 12-case RTX 4060 / Iris Xe baseline budgets. |
| [2026-12-11 PERF-02 stalls & streaming](../2026-12-11-perf02-stalls-and-streaming.md) | `PERF-02` | Per-frame Vulkan image staging ring with batched dirty-rect `vkCmdCopyBufferToImage`, frame-fenced shadow-pool retirement, paired auto-exposure descriptors, MD5 set-3 caching, fixed GL stale `dlightbits`, and triple-buffered GL persistent coherent rings. |
