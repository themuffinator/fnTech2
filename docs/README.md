# fnTech2 Documentation

fnTech2 is a unified, engine-only source port for **id Tech 2 games**, built on
[Paril/q2repro](https://github.com/Paril/q2repro) and organized after
[fnTech3](https://github.com/themuffinator/fnTech3). Designed to appeal equally
to **1996–1998 purists, retro-hardware fans, competitive/speedrun players,
low-spec/handheld users, and modern high-refresh remaster enthusiasts**, one
distribution — one client (`fntech2`), one dedicated server (`fntech2.ded`),
and one native desktop launcher (`fntech2-launcher`) — locks an immutable game
profile at startup and lets every player choose how each game looks, sounds,
and controls without compromise.

The active catalog covers **twenty-two registered profiles across nineteen
titles**: **Quake** (`q1`), **Quake Rerelease** (`q1re`), **QuakeWorld**
(`qw`), **Hexen II** (`hexen2`), **HexenWorld** (`hw`), **Quake II** (`q2`,
including `xatrix`, `rogue`, `ctf`, *Zaero*, *Juggernaut*, and community mods),
**Quake II Demo** (`q2-demo`), **Quake II Test** (`q2-test`), **Quake II
Rerelease** (`q2re`), **KMQuake2 / Lazarus** (`kmq2`), **SiN / SiN Gold**
(`sin`), **Heretic II** (`heretic2`), **Kingpin: Life of Crime** (`kingpin`),
**Daikatana** (`daikatana`), **Soldier of Fortune** (`sof`), **Anachronox**
(`anachronox`), **Gravity Bone** (`gravitybone`), **Thirty Flights of Loving**
(`tfol`), **AQtion** (`aqtion`), **D-Day: Normandy** (`dday`), **Digital Paint:
Paintball 2** (`paintball2`), and **UFO: Alien Invasion** (`ufoai`). **`q2-test`
has passed all four of its Windows x86 compatibility gates and `q2re` has
passed `7 / 8` Windows x64 gates, while unified sign-off across the `1.0` core
milestone and the full twenty-two-profile catalog is still in progress.** Check
the [compatibility ledger](fntech2/COMPATIBILITY.md) for observed evidence and
open gates.

## Player guides

- [Launcher Guide](LAUNCHER.md) — discovering local game installations,
  drag-and-drop mod installation, presets, companion GPL modules, and unified
  64-bit/32-bit dispatch with `fntech2-launcher`.
- [Getting Started](GETTING_STARTED.md) — installing, choosing a profile,
  14-tier presets, renderers, `basedir`/`homedir`, bots, console basics, and
  dedicated servers.
- [Games Guide](GAMES.md) — all twenty-two profiles (`q1`, `q1re`, `qw`,
  `hexen2`, `hw`, `q2`, `q2-demo`, `q2-test`, `q2re`, `kmq2`, `sin`, `heretic2`,
  `kingpin`, `daikatana`, `sof`, `anachronox`, `gravitybone`, `tfol`, `aqtion`,
  `dday`, `paintball2`, and `ufoai`), native-module architecture notes, and
  current compatibility status.
- [Display, Windowing, and Renderers](DISPLAY.md) — OpenGL and Vulkan
  switching, fullscreen/borderless modes, ultrawide HUD anchoring, MSAA,
  and Linear HDR output.
- [Visuals, Experience Presets, Crosshairs, and HUD](VISUALS.md) — 14-tier
  vanilla-to-retro/modern presets, lighting, liquids, vector crosshairs,
  viewmodel tuning, and SP HUD telemetry.
- [Audio, Spatial Acoustics, and Subtitles](AUDIO.md) — OpenAL Soft HRTF/EFX,
  live hotplug, `.azb` acoustic zones, occlusion, soundtracks, memory budgets,
  and universal closed captions.
- [Console, Configs, and Storage Commands](CONSOLE.md) — drop-down console,
  per-profile/mod configs, `fs_cachepath`, `paths`/`open*Folder`, `cache_clear`,
  and diagnostic commands.
- [Screenshots, Demos, and Captures](SCREENSHOTS.md) — timestamped screenshots,
  OS Pictures/Videos routing, demo recording, and timeline scrubbing.
- [Map Entity Overrides and Planned Entity Editor](ENTITY_EDITOR.md) —
  CRC-verified `sv_map_fixes`, external `.ent`/map sidecars, and the planned
  3D editor (`UXLN-09`).
- [CVar Reference](CVARS.md) — player-facing console variables across profiles,
  renderers, retro modes, audio, HUD, demos, input, saves, and optional presence.
- [Migration Guide](MIGRATION.md) — switching cleanly from Steam Quake II
  Rerelease (KEX), Yamagi Quake II, Q2PRO, KMQuake2, QuakeSpasm / Ironwail /
  vkQuake / FTEQW / Quake Rerelease, Hammer of Thyrion, or standalone retail
  installs (plus Steam Deck and macOS).
- [Offline HTML Player Manual](manual/README.md) — how `scripts/player_manual.py`
  renders all player guides into the searchable offline `manual/` bundled with
  every release archive.

## Building, releasing, and maintaining

- [Build Guide](../BUILD.md) — toolchains, Meson options, Windows x64/x86,
  Linux x64/ARM64, and macOS Apple Silicon builds and testing.
- [Platform Support Tiers & Native Modules](PLATFORMS.md) — Tier 1 (1.0) and
  Tier 2 platform matrix, POSIX companion game libraries, Steam Deck/Gamescope,
  macOS MoltenVK, and Linux ARM64 notes.
- [Architecture Overview](fntech2/ARCHITECTURE.md) — how immutable profiles,
  module boundaries, `q2proto`, filesystem, renderers, bots, audio, and input
  fit together.
- [Vanilla-to-Modern Presets & RmlUi Modern UI](fntech2/RMLUI_MODERN_UI.md) —
  14-tier experience preset ladder (`Vanilla / Purist` and era-authentic retro
  hardware modes through `Ultra`), transactional settings engine (`UXLN-04`),
  and opt-in MIT `RmlUi 6.3` modern UI architecture and budgets
  (`UXLN-05`–`UXLN-07`).
- [Compatibility Ledger](fntech2/COMPATIBILITY.md) — unified goal, evidence
  levels, per-profile gate matrices, and release sign-off rules.
- [Development Roadmap](fntech2/ROADMAP.md) — active development index, `1.0`
  gate, and category checklists under [`docs/fntech2/roadmap/`](fntech2/roadmap/maintaining.md).
- [Releasing Guide](fntech2/RELEASING.md) — versioning, changelog rules, and
  ordinary draft releases.
- [Engine Sidecar Package (`fntech2-pkg.fnz`)](fntech2/PACKAGES.md) —
  deterministic profile-namespaced engine sidecar contract and audit rules.
- [Changelog](../CHANGELOG.md) — reviewed user-visible history.
- [Mission and Contributor Rules](../AGENTS.md) — architecture invariants,
  evidence standards, reference pins, and runtime-test safety.
- [Credits](../CREDITS.md) and [Third-Party Notices](../THIRD_PARTY_NOTICES.md).

## Dated evidence records

- [2026-12-14 AUD-01..04 audio gates closure: spatial acoustics, `.azb` zones, Linux/Windows hotplug, bounded async streaming & universal subtitles](fntech2/2026-12-14-audio-gates-closure.md)
  ([JSON](fntech2/2026-12-14-audio-gates-closure.json)) — closed all four audio
  roadmap gates (`AUD-01`–`AUD-04`) across Win64 (`36/36`), Win32 x86 (`36/36`,
  `-Dwerror=true`), and WSL2 Linux x64 (`audio_hotplug_tests`,
  `audio_dsp_loopback_tests`, `presets_tests`, `rmlui_core_tests`,
  `core_features_tests`, `openal_source_tests.py` `7/7`), backed by objective
  `ALC_SOFT_loopback` PCM DSP measurements, offline `fntech2-audiozonesc`
  compilation across `IBSP` v38/`QBSP`/`BSP29`, live Windows WASAPI & Linux
  PulseAudio unplug/fallback/replug/auto-restore hotplug, DirectSound/SDL3 DMA
  fallback, LRU memory trimming (`SDL_EVENT_LOW_MEMORY`), worker-thread async
  OGG decoding, and Classic/Modern HUD subtitles (`captions/<profile>.json` +
  Heretic II `levelmsg.txt`).
- [2026-12-14 Q2CL-01..03: Classic Q2 Vulkan save interop & 109-map sweep, classic mods, and general KMQuake2 / Lazarus (`kmq2`)](fntech2/2026-12-14-q2cl01-q2cl02-q2cl03-completion.md)
  ([JSON](fntech2/2026-12-14-q2cl01-q2cl02-q2cl03-completion.json)) —
  Win32 Vulkan preferred DLL base reservation (`0x20000000`) + lazy
  `vk_md2_t::script_assets` (`-448.76 MiB` `.bss`), bidirectional 1998 retail
  `quake2.exe` ↔ fnTech2 GL & Vulkan saves, exhaustive `109 / 109` retail map
  sweep, `15 / 15` additional local classic mods + opt-in `fs_allow_pk3` HD
  packs, and full **`Q2CL-03`** closure (`kmq2` 20th startup profile +
  launcher companion card, generalized 32/64-bit `kmq2_proxy` across `11 / 11`
  real DLLs, `.pk3`/`.savz` cross-process save/load, `.arena` + `levelshots/`
  in Classic & RmlUi, and pixel-verified OpenGL/Vulkan world + model `.script`
  shader parity).
- [2026-12-13 REND-13 retro accelerators & display signal stages](fntech2/2026-12-13-rend13-retro-accelerators-and-display-signals.md)
  ([JSON](fntech2/2026-12-13-rend13-retro-accelerators-and-display-signals.json)) —
  14-tier retro hardware & display suite (`verite`, `mystique`, `powervr`,
  `voodoo2`, `psx`, `n64`, `software`), composable NTSC Composite / S-Video YIQ
  chroma & dot-crawl (`r_signal_ntsc*`), 1998 TFT/LCD subpixel grid + RGB666
  FRC + temporal motion ghosting (`r_display_lcd*`), Monochrome Amber/Green/White
  CRT phosphor with persistence (`r_display_mono*`), live-preset Vulkan
  sampler-lifetime fix (`vk_ui.c`), and `24/24` live GL/VK captures (`0` GL
  errors, `0` VUIDs, `PERF-01` verified).
- [2026-12-13 REND-08 & REND-09 presentation FX, linear HDR & OS HDR output](fntech2/2026-12-13-rend08-rend09-presentation-and-linear-hdr.md)
  ([JSON](fntech2/2026-12-13-rend08-rend09-presentation-and-linear-hdr.json)) —
  gateable `r_colorPipeline legacy|linear` with typed `IF_SRGB` uploads, linear
  CPU mipgen, exact IEC 61966-2-1 8-bit lightmaps preserving native FP16 Q1
  `.lit2`, 1-LSB triangular dithering, interactive HDR calibration
  (`r_hdrOutputCalibration 1|2`), `screenshotpfm` linear float export, Vulkan
  `VK_EXT_swapchain_colorspace`/`VK_EXT_hdr_metadata` OS HDR output with
  graceful SDR fallback, depth-fade soft particles, MSAA Alpha-to-Coverage,
  interactive liquid ripples, 200 ms cinematic underwater, camera motion blur,
  full cel shading, `maps/<map>.lights.json` sidecars, and `cl_playerHighlight`
  / `cl_viewShake` (`16/16` live GL/VK captures, `0` GL errors, `0` VUIDs).
- [2026-12-13 REND-06 & REND-07 visual FX, 1997 Software-Look, `gl_zfix` & ES 3.0](fntech2/2026-12-13-rend06-rend07-fx-and-software-look.md)
  ([JSON](fntech2/2026-12-13-rend06-rend07-fx-and-software-look.json)) — dual
  GL/VK BSP-clipped lit decals, tiered procedural GPU particles, analytical
  underwater caustics, single-bounce planar reflections, classic-`q2` dynamic-light
  shadowmaps, `r_lightmap_nearest` & `Software (1997)` parity, `gl_zfix` +
  non-cheat `gl_znear`, and Windows WGL `es3.0` + Linux Mesa `llvmpipe`
  qualification (`21/21` live captures, `0` GL errors, `0` VUIDs).
- [2026-12-13 REND-03 & REND-04 MSAA, render scaling & supersampling](fntech2/2026-12-13-rend03-rend04-msaa-and-scaling.md)
  ([JSON](fntech2/2026-12-13-rend03-rend04-msaa-and-scaling.json)) — OpenGL
  multisampled `FBO_SCENE` + `FBO_SCENE_RESOLVE`, Vulkan `VK_RecreateSceneTargets`
  depth/MSAA resizing & continuous MSAA under DOF/scaling, bridged
  `gl_resolution_scale` (`0.1..2.0` SSAA) & `r_resolutionscale_filter`
  (`linear`/`nearest`), full-swapchain Vulkan UI/CRT scaling, and `PERF-01`
  GPU-timed OpenGL adaptive scaling (`24/24` live GL/VK cases, `0` GL errors,
  `0` VUIDs).
- [2026-12-13 Gravity Bone full entity, temp-entity, decal & OpenGL/Vulkan effect parity](fntech2/2026-12-13-gravitybone-entities-and-effects.md)
  ([JSON](fntech2/2026-12-13-gravitybone-entities-and-effects.json)) —
  exhaustive Blendo/KMQuake2 `TE_*`/`EF_*`/`RF_*`/`EV_*`/`MZ_*`/`SVF_*`/`RDF_*`
  audit, textured/decal/additive particles, GL MD2 `tcmod scroll` + view-space
  spherical `envmap`, `RF_MIRRORMODEL`, zero-size `.sp2` elision, and paired
  OpenGL/Vulkan verification on `parlo1` & `hof1`.
- [2026-12-13 CORE-01 through CORE-04 closure](fntech2/2026-12-13-core-gates-closure.md)
  ([JSON](fntech2/2026-12-13-core-gates-closure.json)) — Linux SDL3/X11/Wayland
  runtime & pacing, Borderless Fullscreen, `vid_display`, `cl_pause_on_unfocus`,
  atomic rotating quicksaves & unified Save UI, `cl_loadpaused`, CRC-verified
  `sv_map_fixes`, per-mod config isolation, `vid_restart fast`, safe FBO gamma,
  `cl_gameIcon`, `com_headless 2`, and 32-bit VA/VRAM OOM hardening.
- [2026-12-13 AUD-02 OpenAL hotplug, Audio Settings UI & soundtrack UX](fntech2/2026-12-13-aud02-hotplug-audio-ux.md)
  ([JSON](fntech2/2026-12-13-aud02-hotplug-audio-ux.json)) — live
  `ALC_SOFT_system_events` / `ALC_EXT_disconnect` & `alcReopenDeviceSOFT`
  recovery, HRTF, Doppler, classic `s_bsp_soundpos`, `ogg_ignoretrack0` / Now
  Playing HUD, and Classic & Modern Audio Settings UIs.
- [2026-12-13 INP-02 SDL3 gyro, Flick Stick, haptics & input UX](fntech2/2026-12-13-inp02-gyro-flickstick-haptics.md)
  ([JSON](fntech2/2026-12-13-inp02-gyro-flickstick-haptics.json)) —
  gravity-aligned RWS gyro fusion, Flick Stick, outer-rim boost, dual-motor +
  impulse-trigger combat & audio-envelope haptics with gyro dampening,
  hardware glyph auto-detection, and Classic/Modern Controls & Gyro UIs.
- [2026-12-13 Modern renderer architecture & feature modernization plan](fntech2/2026-12-13-modern-renderer-architecture-plan.md)
  ([JSON](fntech2/2026-12-13-modern-renderer-architecture-plan.json)) — static
  renderer audit and four-track modernization plan (`PERF-12`, `REND-09` linear
  HDR, `REND-10` unified legacy+PBR/IBL, `REND-11` zero-tweak realtime lighting
  & Sun CSM, `REND-12` compute-froxel / Tier 1 raymarch volumetrics).
- [2026-12-13 fnTech3 sister-engine advancements review](fntech2/2026-12-13-fntech3-advancements-review.md)
  ([JSON](fntech2/2026-12-13-fntech3-advancements-review.json)) — review of
  `fnTech3` advancements mapped into `CORE-04`, `REND-08`, `PERF-11`, `AUD-03`,
  `UXLN-09`, `UXLN-10`, `REL-03`, and refined `OPT-01`.
- [2026-12-13 Yamagi Quake II & KMQuake2 UX scrutiny](fntech2/2026-12-13-yamagi-kmquake2-ux-scrutiny.md)
  ([JSON](fntech2/2026-12-13-yamagi-kmquake2-ux-scrutiny.json)) — player-UX
  scrutiny identifying everyday QoL, retro-look, audio, gyro, and Lazarus mod
  gaps mapped into `CORE-03`, `Q2CL-03`, `REND-06`, `REND-07`, `AUD-02`,
  `INP-02`, and `UXLN-08`.

- [2026-12-13 PERF-10 render-thread decoupling & immutable frame snapshot](fntech2/2026-12-13-perf10-render-thread-snapshot.md)
  ([JSON](fntech2/2026-12-13-perf10-render-thread-snapshot.json)) —
  double-buffered immutable `r_frame_snapshot_t` (`1.1 us` capture),
  `R_LightPoint` cache (`99.4–99.7%` hits), concurrent Vulkan shadow+world prep
  worker (`r_render_thread 1`), multi-map `Md5Weights` lifetime fix, and final
  cumulative 12-case `PERF-01` sweep (`qwi = 0`, closing the `PERF` track
  `12 / 12`).
- [2026-12-13 PERF-09 GPU-driven submission, bindless MDI & compute culling](fntech2/2026-12-13-perf09-gpu-driven-submission.md)
  ([JSON](fntech2/2026-12-13-perf09-gpu-driven-submission.json)) — opaque
  entity sorting, `O(B)` VK bmodel coalescing, GL alias/particle GPU
  instancing, GL/VK bindless Multi-Draw Indirect, and compute
  frustum/backface/Hi-Z culling (`-79.1%` GL / `-41.9%` VK draw collapse,
  `13/13` cases `0` VUIDs / `0` GL errors).
- [2026-12-13 PERF-11 loading & asset pipeline acceleration](fntech2/2026-12-13-perf11-loading-pipeline.md)
  ([JSON](fntech2/2026-12-13-perf11-loading-pipeline.json)) — `r_load_perf_log`
  stage profiler, `O(1)` loose-dir VFS index, shared local BSP cache,
  cross-map texture LRU, KTX2 parser, parallel archive I/O, and multi-threaded
  cold Vulkan pipeline warming (`46.4×` VK cold, `5.80×` GL warm).
- [2026-12-13 PERF-08 GPU compute lightstyles & native BC1–BC7 DDS](fntech2/2026-12-13-perf08-lightstyles-and-bcn.md)
  ([JSON](fntech2/2026-12-13-perf08-lightstyles-and-bcn.json)) — OpenGL &
  Vulkan GPU compute lightstyles (`r_gpu_lightstyles 1`), native GPU BC1–BC7
  `.dds` passthrough preserving mips, shared `R_ImageCodec`, and elimination
  of fresh-image `vkDeviceWaitIdle`.
- [2026-12-13 PERF-12 foundations: parallel jobs, hardware ladder & renderer hardening](fntech2/2026-12-13-perf12-foundations.md)
  ([JSON](fntech2/2026-12-13-perf12-foundations.json)) — bounded parallel job
  system (`jobs.c`, MT VK secondary shadow recording), truthful 4-tier
  `r_hw_caps_t`/`r_renderTier` ladder, 32-bit VA/VRAM hardening,
  `glProgramKey_t`, shared frame render-graph & LRU transient pool, Tier 2+
  256-light SSBO scaling, and unified `cvar_sync.c`.
- [2026-12-13 Quake II commercial expansions: Zaero & Juggernaut support](fntech2/2026-12-13-zaero-and-juggernaut-support.md)
  ([JSON](fntech2/2026-12-13-zaero-and-juggernaut-support.json)) — shared
  `q2_expansions` rules (`-zaero` / `-juggernaut`), Yamagi-compatible
  `sv_entfile` (`<map>@<crc>.ent` mapfixes), streaming VFS `.cin` fallback,
  classic sound-table overflow resilience (`sv_allow_index_overflow`), and full
  Win32 x86 OpenGL & Vulkan verification across all 20 retail *Zaero* maps and
  all 25 retail 1998 *Juggernaut* maps.
- [2026-12-13 Kingpin: Life of Crime (`kingpin`) standalone support & 1999 Demo verification](fntech2/2026-12-13-kingpin-support.md)
  ([JSON](fntech2/2026-12-13-kingpin-support.json)) — immutable `kingpin`
  profile (`main/` `base_game`), clean-room `IDPX` v4 MDX baker & embedded-palette
  PCX/`.tga` parity across OpenGL and Vulkan, frozen Retail & 1999 Demo ABI
  proxy (`main\gamex86.dll`), upstream-clean Protocol `31`/`32` codec (UDP
  `31510`, `.dm2` demos), Base85 savegames, OpenAL `voice_pitch`, Kingpin HUD,
  and live 1999 Kingpin Demo verification.
- [2026-12-13 SiN / SiN Gold (`sin`) profile, asset pipeline & v13/v14 ABI support](fntech2/2026-12-13-sin-support.md)
  ([JSON](fntech2/2026-12-13-sin-support.json)) — `base/` `base_game` (`2015`/
  `ctf` mods), `SPAK`/`SRPK` `.sin` archives, `RBSP` v1 (`180 B` texinfo,
  `36 B` faces, `16` lightmap styles, `BSPX`), `.swl` 256-slot magenta color-key
  textures, `SDEF`+`SBM`+`SAM` multi-frame animated models, `SPRT`, `.mus`
  music, SiN HUD, 90-slot `GetGameApi` v13/v14 `sin_proxy` + `Sin_Pmove` +
  Möller–Trumbore `fulltrace`, OpenGL & native Vulkan parity (`silo`, `museum`),
  `.dm2` (`3436`) demo round-trip, save/load, and Win64/Win32 verification.
- [2026-12-13 Heretic II (`heretic2`) support, clean-room `quake2.dll` shim & OpenGL/Vulkan parity](fntech2/2026-12-13-heretic2-support.md)
  ([JSON](fntech2/2026-12-13-heretic2-support.json)) — immutable `heretic2`
  profile (`base/`, `Htic2-*.pak`), `.m8`/`.m32`/16-node `.fm`/`.sp2`/`.fnt`/
  `.bk`/`.smk`/OGG asset pipeline with OpenGL & Vulkan parity, clean-room Win32
  `quake2.dll` shim & 77-slot proxy, Protocol `51` codec, third-person camera,
  Client Effects, native `CS_STATUSBAR` HUD, `.dm2` demos, cross-process retail
  saves + retail `save0`, UDP `28910` MP, Win64 probe, and multi-profile
  non-regression.
- [2026-12-13 John Romero's Daikatana (`daikatana`) clean-room support](fntech2/2026-12-13-daikatana-support.md)
  ([JSON](fntech2/2026-12-13-daikatana-support.json)) — `data/` `base_game`,
  72-byte compressed PAK, `IBSP` v41, WAL v3, BMP (+ magenta chroma-key), DKF,
  `CVSC` `.vsc`, Microsoft IMA ADPCM (`0x0011`) WAV, `DKMD` v1/v2 on OpenGL &
  Vulkan, architecture-neutral clean-room GPL runtime & native HUD, 9-map
  official Demo sweep, live GL ↔ VK ↔ GL switch, cross-process JSON saves,
  `.dm2` demos, and live UDP `27992` MP.
- [2026-12-13 Anachronox (`anachronox`) standalone support](fntech2/2026-12-13-anachronox-support.md)
  ([JSON](fntech2/2026-12-13-anachronox-support.json)) — `anoxdata/` `base_game`,
  all 11 retail `ADAT` v9 `.dat` archives (`18,645` files / `98` BSP maps),
  `ATD1`/`BMP`/`MD2` v15/`MDA1` clean-room codecs, two-sided alpha-tested
  foliage & world grates on OpenGL and Vulkan, architecture-neutral built-in RPG
  runtime, native `GRAPHICS.dat` HUD, cross-process JSON saves, and `.dm2` demos.
- [2026-12-13 UFO: Alien Invasion 2.5 (`ufoai`) full support, OpenGL/Vulkan `R_Mesh3D` parity & TCP Protocol `18` interop](fntech2/2026-12-13-ufoai-support.md)
  ([JSON](fntech2/2026-12-13-ufoai-support.json)) — immutable `ufoai` profile,
  `base/0*.pk3` mounting, unified OpenGL & Vulkan `R_Mesh3D` bridge with live
  `r_renderer` switching, official 32-bit `base/game.dll` (API v10) hosting &
  Win64 PE mismatch diagnostics, BSP v78 RMA, 3D Earth Geoscape / PHALANX Base /
  Equipment / 3D Battlescape, cross-process XML `.savx` saves, FreeType 2 + GNU
  `.mo` i18n, and bidirectional TCP Protocol `18` interop with official
  `ufoded.exe` & `ufo.exe`.
- [2026-12-13 Soldier of Fortune (`sof`) clean-room support & retail verification](fntech2/2026-12-13-sof-support.md)
  ([JSON](fntech2/2026-12-13-sof-support.json)) — `base/` `base_game`, `IBSP`
  v46 decoupled lightmaps & alpha-test, `.m32`/`.ifl`/`.adp`/`pics/sky/*.txt`/
  `.fnt`/`.rof`/`.sp`/`.ghb` codecs, architecture-neutral built-in
  `GetSoFGameAPI`, native `pics/interface2` HUD, OpenGL & Vulkan parity,
  52-map retail sweep, saves, `.dm2` demos, Protocol `36` MP, and launcher
  discovery.
- [2026-12-13 Hexen II (`hexen2`) full profile, HexenC VM, 8-hull BSP29, RAPO v50 & Protocol 18/19 support](fntech2/2026-12-13-hexen2-support.md)
  ([JSON](fntech2/2026-12-13-hexen2-support.json)) — `data1/` `base_game`
  (`portals` *Portal of Praevus* mod), 8-hull BSP29, `RAPO` v50 MDL, `IDSP` v2
  SPR, 64-bit-safe HexenC v6 VM (`progs.dat`/`progs2.dat`, 118 builtins),
  6-hull physics & `movechain`, Protocol `18`/`19` (UDP `26900`, `"HEXENII"`),
  `H2_CE_*` effects, hub persistence, Hexen II HUD & native menus, and OpenGL /
  Vulkan synthetic fixture verification.
- [2026-12-12 Quake II Rerelease (`q2re`), classic `q2`, community mods & MVD/HTTP verification](fntech2/2026-12-12-q2re-and-q2-full-compatibility-verification.md)
  ([JSON](fntech2/2026-12-12-q2re-and-q2-full-compatibility-verification.json)) —
  `cgame` lifecycle, KFont scaling (`#23` partial), KEX `2023` demo seek (`#22`),
  MVD `.mvd2` wire-codec & spectator-angle fixes, stock retail `game_x64.dll`
  across all 5 `q2re` campaigns/wheel/`SSV2`/demos/`Q2REPRO` interop, classic
  `q2` 17-map sweep + bidirectional 1998 `quake2.exe` saves, 8/8 classic mods +
  `BSPX`/`35.6 MB` `QBSP`, live GTV & `.mvd2` round-trips, and live Linux
  `libcurl 8.5.0` HTTP asset downloads.
- [2026-12-12 Quake II de facto ecosystem, multi-arch launcher, cross-platform & distribution](fntech2/2026-12-12-q2-defacto-ecosystem-and-distribution.md)
  ([JSON](fntech2/2026-12-12-q2-defacto-ecosystem-and-distribution.json)) —
  unified `win64`+`win32` launcher auto-dispatch & inline Mod/Map/Skill pickers
  (closing `UXLN-03`), safe `mod_switch` + Vulkan soft restart + in-game
  Mods/Maps browsers + HD pack (`Q2CL-02`), multi-master/filtered Server
  Browser + interactive `.dm2` scrubbing (`Q2MP-01`), WSL2 Linux x64 `0644`
  `game.so` discovery + Mach-O/MoltenVK/ARM64 (`PLAT-02`), and audited
  engine-only `package_release.py` + `packaging/` + `release.yml` +
  `MIGRATION.md` (`REL-02`).
- [2026-12-12 Vanilla-to-modern presets & RmlUi modern UI (`UXLN-04`–`UXLN-07`)](fntech2/2026-12-12-rmlui-modern-ui.md)
  ([JSON](fntech2/2026-12-12-rmlui-modern-ui.json)) — 7-tier experience preset
  ladder & 15 s Keep-or-Revert transactional settings (`UXLN-04`), pinned MIT
  `RmlUi 6.3` + FreeType 2 & symmetric OpenGL/Vulkan 2D geometry bridge
  (`UXLN-05`, `0` VUIDs, `0` leaks, zero `fntech2.ded` linkage), `rmlui_bench`,
  9 screens, 3 profile themes, live 3D Player Setup, and opt-in Modern HUD on
  Win64 `q2re` & `q1`.
- [2026-12-12 Quake 1 ecosystem, 2021 Remaster (`q1re`), CSQC & tooling (`Q1-05`–`Q1-07`)](fntech2/2026-12-12-q1-ecosystem-complete.md)
  ([JSON](fntech2/2026-12-12-q1-ecosystem-complete.json)) — `effectinfo.txt`,
  live `game <mod>` switching, multi-mod stacking, `.pk3`/`.zip`, Mods/Maps
  Browsers, widescreen HUD & scaling, 2021 Remaster (`QuakeEX.kpf`, `$qc_*`,
  `dopa`, `mg1`, live-toggleable `r_q1_md5` MD5 overrides), isolated
  `csprogs.dat` (`EXT_CSQC`), speedrun demo tooling, and `slist` Server Browser.
- [2026-12-12 `q1re` profile & quiet optional online-services boundary (`ONL-01`)](fntech2/2026-12-12-online-services-provider-boundary.md)
  ([JSON](fntech2/2026-12-12-online-services-provider-boundary.json)) —
  immutable `q1re` startup profile (`QuakeEX.kpf`, Steam App `2310`, launcher
  dual-install discovery) and strict clean-room engine-only offline boundary
  with zero console noise or synthesized state.
- [2026-12-12 Quake 1 extended QuakeC VM & community builtins (`Q1-04`)](fntech2/2026-12-12-q1-quakec-extensions.md)
  ([JSON](fntech2/2026-12-12-q1-quakec-extensions.json)) — FTE v7 16/32-bit
  `progs.dat`, `DP_*`/`FTE_*`/`KRIMZON_*`/sandboxed `FRIK_FILE` builtins,
  rotating bmodels, weather TEs, and Arcane Dimensions 1.80 verification.
- [2026-12-12 Quake 1 mega-map limits & visual/audio/`72 Hz` parity (`Q1-02`, `Q1-03`)](fntech2/2026-12-12-q1-megamap-and-visual-parity.md)
  ([JSON](fntech2/2026-12-12-q1-megamap-and-visual-parity.json)) — `32768`
  edicts, `4096` precaches, auto-promoting Protocol `15 → 666 → 999`,
  `BSPX`/`LIT2`/`.ent`/external textures, `2x` overbright, EXP2 fog, skyboxes,
  OGG soundtrack + underwater EFX, and fixed `72 Hz` physics.
- [2026-12-12 Retail Quake 1 (`q1`) support](fntech2/2026-12-12-q1-retail-support.md)
  ([JSON](fntech2/2026-12-12-q1-retail-support.json)) — immutable `q1` profile,
  WAD2/BSP29/`2PSB`/`BSP2`/MDL/SPR on OpenGL & Vulkan, 64-bit-safe QuakeC v6
  VM, `.dem`/`.sav`, and bidirectional Protocol `15` + `.sav` interop with
  `QuakeSpasm-Spiked` 0.93.2.
- [2026-12-12 Digital Paint: Paintball 2 (`paintball2`) standalone support](fntech2/2026-12-12-paintball2-support.md)
  ([JSON](fntech2/2026-12-12-paintball2-support.json)) — `pball/` `base_game`,
  Build 48 Win32 `gamex86.dll`, SKM1+SKP skeletal baker, `hr4/` textures & HD
  skyboxes on OpenGL & Vulkan, native HUD, and Protocol `34` retail server
  interop.
- [2026-12-12 D-Day: Normandy (`dday`) standalone support](fntech2/2026-12-12-dday-support.md)
  ([JSON](fntech2/2026-12-12-dday-support.json)) — `dday/` `base_game`, x64/x86
  `InFerYes/dday` ABI, scoped CWD, OpenGL & Vulkan Team/Class menus, and
  Protocol `36` MP verification.
- [2026-12-12 Input system rework & SDL3 gamepad subsystem](fntech2/2026-12-12-input-system-rework.md)
  ([JSON](fntech2/2026-12-12-input-system-rework.json)) — fnTech3-aligned
  `input_policy.c`, command-buffer headroom, CPI/power mouse accel, cross-backend
  SDL3 gamepad subsystem, and Win32/SDL3/X11/Wayland alignment.
- [2026-12-12 PERF-07 shader ALU, hardware GL PCF & clustered lighting](fntech2/2026-12-12-perf07-shader-alu-and-clustered-lights.md)
  ([JSON](fntech2/2026-12-12-perf07-shader-alu-and-clustered-lights.json)) —
  pre-multiplied `view_proj`, GL `sampler2DArrayShadow` PCF, specialized VK/GL
  shadow filters, and `16×8×24` compute clustered dynamic lighting.
- [2026-12-12 AQtion (`aqtion`) standalone support](fntech2/2026-12-12-aqtion-support.md)
  ([JSON](fntech2/2026-12-12-aqtion-support.json)) — `action/` `base_game`,
  non-`baseq2` filesystem generalization, x64/x86 `aq2-tng` ABI, and Protocol
  `36` MP verification.
- [2026-12-12 Classic `q2`, `q2-demo` & `q2-test` compatibility](fntech2/2026-12-12-q2-classic-demo-test-compatibility.md)
  ([JSON](fntech2/2026-12-12-q2-classic-demo-test-compatibility.json)) —
  Oct 1997 `q2-test` API v1 proxy & Protocol `25` demos (4/4 gates `PASS`),
  retail `3.20` `q2` (`baseq2`/`xatrix`/`rogue`/`ctf`) + bidirectional
  `quake2.exe` interop, retail classic `.sv2` saves, and `q2-demo` verification.
- [2026-12-12 PERF-06 GPU shadows, frontend pruning & planar dedup](fntech2/2026-12-12-perf06-shadow-gpu-and-frontend.md)
  ([JSON](fntech2/2026-12-12-perf06-shadow-gpu-and-frontend.json)) — GPU-resident
  shadow casting, `< 512 KiB` shadow frontend, static/dynamic layer reuse,
  double-buffered VK arrays, `RG16F` 3-mip moments, and planar-shadow dedup.
- [2026-12-12 PERF-05 Early-Z, culling & post-processing bandwidth](fntech2/2026-12-12-perf05-earlyz-culling-and-postfx.md)
  ([JSON](fntech2/2026-12-12-perf05-earlyz-culling-and-postfx.json)) —
  discard-free opaque VK shaders (`0 OpKill`), backface culling, VK MRT bloom,
  merged postprocess+UI pass, and lazy GL postfx targets.
- [2026-12-11 PERF-04 world culling & material batching](fntech2/2026-12-11-perf04-world-culling-and-batching.md)
  ([JSON](fntech2/2026-12-11-perf04-world-culling-and-batching.json)) — Vulkan
  PVS/areabits/frustum culling and indexed material-sorted world runs, plus
  collision-free GL material buckets and static world indices.
- [2026-12-11 PERF-03 VRAM suballocator, shader caches & load batching](fntech2/2026-12-11-perf03-vram-caches-and-loading.md)
  ([JSON](fntech2/2026-12-11-perf03-vram-caches-and-loading.json)) — Vulkan slab
  VRAM suballocator, persisted `VkPipelineCache`, GL program binary disk cache,
  batched registration uploads, and uniform-driven Gaussian blur.
- [2026-12-11 PERF-02 stalls & streaming rings](fntech2/2026-12-11-perf02-stalls-and-streaming.md)
  ([JSON](fntech2/2026-12-11-perf02-stalls-and-streaming.json)) — elimination
  of mid-frame Vulkan `vkQueueWaitIdle` stalls, fixed GL stale `dlightbits`,
  and triple-buffered GL persistent coherent rings.
- [2026-12-11 Renderer performance baseline (`PERF-01` & `REND-05`)](fntech2/2026-12-11-renderer-performance-baseline.md)
  ([JSON](fntech2/2026-12-11-renderer-performance-baseline.json)) — all 9 audit
  code/spec fixes, unified `FNTECH2_PERF_JSON` telemetry, and 12-case RTX 4060
  & Intel Iris Xe baseline budgets.
- [2026-12-11 Profile isolation & core pacing](fntech2/2026-12-11-profile-isolation-and-core-pacing.md)
  ([JSON](fntech2/2026-12-11-profile-isolation-and-core-pacing.json)) — PE/ELF
  architecture probing, cross-profile ABI/protocol isolation, `#20` freeze-frame
  lerp, sub-ms hybrid pacing, and adaptive vsync.
- [2026-12-11 Game management system, native launcher & Blendo Games verification](fntech2/2026-12-11-game-management-and-blendo-verification.md)
  ([JSON](fntech2/2026-12-11-game-management-and-blendo-verification.json)) —
  unified game management, SDL3 + Dear ImGui `fntech2-launcher`, KMQuake2 ABI
  proxy, live Gravity Bone OpenGL/Vulkan verification, live 64-bit TFoL ABI
  probe, and `q2`/`q2re` non-regression.
- [2026-12-11 Renderer performance audit](fntech2/2026-12-11-renderer-performance-audit.md)
  ([JSON](fntech2/2026-12-11-renderer-performance-audit.json)) — static GPU
  utilization, CPU bottleneck, and Ironwail-style modernization audit across
  OpenGL, Vulkan, shaders, shared frontend, and presentation drivers.
- [2026-12-11 `q2re` dynamic lighting & shadowmapping](fntech2/2026-12-11-q2re-dlight-shadowmapping.md)
  ([JSON](fntech2/2026-12-11-q2re-dlight-shadowmapping.json)) — end-to-end BSP
  `pvs2`, server replication, flashlight/dlight hardening, and GL/VK
  shadowmapping verification.
- [2026-12-11 Vulkan renderer parity](fntech2/2026-12-11-vulkan-renderer-parity.md)
  ([JSON](fntech2/2026-12-11-vulkan-renderer-parity.json)) — modular
  `refexport_t` dispatch, dynamic `VK_NO_PROTOTYPES` Vulkan backend, and
  OpenGL/Vulkan visual parity across `q2re` and `q2`.
- [2026-12-11 Bootstrap baseline](fntech2/2026-12-11-bootstrap-baseline.md)
  ([JSON](fntech2/2026-12-11-bootstrap-baseline.json)) — pinned `q2repro` /
  `q2proto` / `WORR` / `fnTech3` baseline, initial profile scaffold,
  and build/test verification.

## Inherited upstream documentation

Upstream `Q2PRO` / `q2repro` manuals remain under `doc/` (`doc/client.asciidoc`,
`doc/server.asciidoc`) and [`BUILDING.md`](../BUILDING.md) for historical
reference. They describe upstream lineage, not fnTech2's compatibility claims.
