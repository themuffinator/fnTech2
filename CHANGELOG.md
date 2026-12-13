# fnTech2 Changelog

Reviewed, user-visible changes to fnTech2. Add changes under **Unreleased** as
they land; freeze them into a dated release entry before tagging. Released
entries are retained.

fnTech2 starts at **0.1.0**. Upstream `q2repro` and `Q2PRO` revisions and
release notes are historical upstream lineage, not fnTech2 release history. See
the [release guide](docs/fntech2/RELEASING.md) for versioning and publication
rules.

## [Unreleased]

### Highlights

- Bootstrap **fnTech2** (`0.1.0`) from pinned
  [Paril/q2repro](https://github.com/Paril/q2repro) (`d9b75971`) with
  [res2k/q2proto](https://github.com/res2k/q2proto) (`17cdce41`), structured as
  the id Tech 2 counterpart to [fnTech3](https://github.com/themuffinator/fnTech3)
  ([record](docs/fntech2/2026-12-11-bootstrap-baseline.md)).
- Introduce the immutable startup game profile catalog and selection boundary
  (`com_gameProfile`, `gameList`) covering Quake II (`q2`), Quake II Demo
  (`q2-demo`), Quake II Test (`q2-test`), and Quake II Rerelease (`q2re`),
  activated before filesystem initialization and locked read-only for the
  process lifetime.
- Preserve explicit `+set homedir` isolation on Windows so rerelease auto-home
  discovery never overwrites an explicitly configured writable home directory.
- Rebrand engine executables and metadata (`fntech2`, `fntech2.ded`,
  `fntech2config.cfg`, `fntech2.menu`, `version/fntech2_version.h`), gate
  bundled game libraries behind opt-in Meson options (`build-game`,
  `build-rerelease-game`) for engine-only default builds, and add generated
  documentation, compatibility ledger, roadmap, and automated C/Python unit
  tests.
- Upgrade bundled **SDL3** to `3.4.22` (with Windows WASAPI audio, HIDAPI /
  RawInput controller support, static fallback linking, and dummy test drivers)
  and complete SDL3 driver modernization across video, input, audio, and Windows
  lifecycle: fix `SDL_AudioStream` format negotiation and ring-buffer wrap
  handling, 64-bit `SDL_WindowFlags`, indexed window-icon palette creation,
  `SDL_GetWindowDisplayScale` HiDPI scaling, sub-pixel relative mouse
  accumulation, high-resolution integer mouse-wheel stepping, primary-selection
  paste, nanosecond event timestamp conversion, and clean Windows `SDL_Quit` /
  `fatal_shutdown` handling.
- Add modular in-process **OpenGL / Vulkan renderer dispatch** (`r_renderer` =
  `opengl` | `vulkan`, live switching with zero leaks, automatic OpenGL
  fallback, dynamic `VK_NO_PROTOTYPES` loader on Win64 & Win32, engine-codec
  image I/O, bidirectional `gl_*`/`vk_*` cvar sync) and end-to-end `q2re`
  **dynamic lighting and shadowmapping** across OpenGL & Vulkan
  ([Vulkan parity](docs/fntech2/2026-12-11-vulkan-renderer-parity.md),
  [`q2re` shadowmapping](docs/fntech2/2026-12-11-q2re-dlight-shadowmapping.md)).
- Complete the **`PERF-01`–`PERF-07` renderer optimization program** across
  OpenGL and Vulkan: unified `FNTECH2_PERF_JSON` telemetry, zero mid-frame
  Vulkan `vkQueueWaitIdle` stalls, persistent coherent GL rings, Vulkan slab
  VRAM suballocation & persisted `VkPipelineCache`, GL shader binary disk
  cache, Vulkan PVS/`areabits`/frustum culling & indexed material-sorted world
  batches, Early-Z discard-free opaque pipelines, VK MRT bloom & merged
  postprocess+UI pass, GPU-resident shadow casting with static/dynamic layer
  reuse, hardware GL `sampler2DArrayShadow` PCF, specialized shadow filters,
  and Ironwail-style `16×8×24` compute clustered dynamic lighting.
- Complete **profile isolation & core pacing** (`PROF-02`–`PROF-04`, `CORE-01`–`CORE-02`
  on Windows): deterministic archive marker probing (`Com_ProbeGameProfileMarkers`),
  PE/ELF binary architecture probing, strict per-profile ABI & `q2proto`
  admission, sub-millisecond hybrid client pacing, adaptive vsync, and the
  standalone SDL3 + Dear ImGui **`fntech2-launcher`**
  ([profile isolation](docs/fntech2/2026-12-11-profile-isolation-and-core-pacing.md),
  [launcher & Blendo](docs/fntech2/2026-12-11-game-management-and-blendo-verification.md)).
- Add **classic `q2`, `q2-demo`, and October 1997 `q2-test` compatibility** on
  Windows x86: isolated 42-import `q2test_proxy`, Protocol `25` demo decoder,
  pure retail classic `137,216 B` `.sv2` / `server.ssv` save codec, API v1/v2/v3
  + pre-3.20 root-dir `gamex86.dll` fallback, and bidirectional Protocol `34`
  multiplayer interop with retail `quake2.exe` (closing all four `q2-test`
  gates; [record](docs/fntech2/2026-12-12-q2-classic-demo-test-compatibility.md)).
- Expand the immutable profile catalog to **10 profiles**, adding **Gravity
  Bone** (`gravitybone`), **Thirty Flights of Loving** (`tfol`), **AQtion**
  (`aqtion`), **D-Day: Normandy** (`dday`), **Digital Paint: Paintball 2**
  (`paintball2`, with shared SKM1+SKP skeletal baker), and retail **Quake 1**
  (`q1`, with 64-bit-safe QuakeC v6 VM, `id1`/`hipnotic`/`rogue`, OpenGL &
  Vulkan parity, `.dem`/`.sav`, and bidirectional Protocol `15` + `.sav` interop
  with `QuakeSpasm-Spiked` 0.93.2; [q1 record](docs/fntech2/2026-12-12-q1-retail-support.md)).
- Add clean-room runtime **Recast/Detour navmesh + 3D `VolumeNav` + bot brain**
  behind `inc/server/bot_api.h`, reworked fnTech3-aligned **input pipeline +
  cross-backend SDL3 gamepad subsystem** ([input rework](docs/fntech2/2026-12-12-input-system-rework.md)),
  upgraded Q2RE weapon/inventory wheels & optical bokeh DOF, and OpenAL Soft
  WASAPI / EFX reverb / Ogg music fixes.
- Add the shared **vanilla-to-modern experience preset & transactional settings
  engine** (`UXLN-04`: `Vanilla / Purist` through `Ultra`, hardware auto-detect,
  15 s Keep-or-Revert display guard, reset marks, capability gates) and an
  opt-in MIT **`RmlUi 6.3` + FreeType 2 modern client UI** (`UXLN-05`, initial
  `UXLN-06`/`UXLN-07`, `-Drmlui=auto|enabled|disabled`, `ui_backend
  classic|modern` defaulting to `classic` with zero classic overhead and zero
  dedicated-server linkage, symmetric OpenGL & Vulkan `refexport_t` 2D geometry
  bridge, 9 screens, 3 profile themes, live 3D Player Setup, optional Modern
  HUD, `presets_tests`, `rmlui_core_tests`, and `rmlui_bench`;
  [record](docs/fntech2/2026-12-12-rmlui-modern-ui.md)).
- Add standalone **Anachronox** (`anachronox`, aliases `anox`, `anoxdata`)
  support across Windows x64 and x86 (and portable POSIX targets): `ADAT` v9
  `.dat` archive mounting (all 11 retail archives / `18,645` files / `98` BSP
  maps), `IBSP` v38 surface flag sanitization, `ATD1` and 8/24/32-bit `BMP`
  textures, multi-surface `MD2` v15 (`ver_hi=0/1/2`) & `MDA1` model baker with
  two-sided alpha-tested foliage and world grates on OpenGL and Vulkan, VFS MP3
  music, `entity.dat`/`.gdb`/`textureinfo.dat`/`.ape`/`.bed` loaders, an
  architecture-neutral built-in clean-room RPG server runtime with cross-process
  JSON saves, native `GRAPHICS.dat` HUD, `.dm2` demos, and launcher Steam App
  `242940` / `MAPS.dat` discovery
  ([record](docs/fntech2/2026-12-13-anachronox-support.md)).
