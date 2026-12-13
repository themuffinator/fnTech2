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
  the unified, everything-to-everyone id Tech 2 counterpart to
  [fnTech3](https://github.com/themuffinator/fnTech3)
  ([record](docs/fntech2/2026-12-11-bootstrap-baseline.md)).
- Introduce the immutable startup game profile catalog (`com_gameProfile`,
  `gameList`) and deterministic archive-marker prober
  (`Com_ProbeGameProfileMarkers`), locked read-only before filesystem, network,
  or module initialization, with explicit `+set homedir` isolation, portable
  mode (`fs_portable` / `portable.txt`), PE/ELF/Mach-O architecture probing,
  and strict per-profile ABI/protocol admission
  ([profile isolation](docs/fntech2/2026-12-11-profile-isolation-and-core-pacing.md)).
- Rebrand engine executables and metadata (`fntech2`, `fntech2.ded`,
  `fntech2-launcher`, `fntech2config.cfg`, `fntech2.menu`,
  `version/fntech2_version.h`), gate bundled reference game libraries behind
  opt-in Meson options (`build-game`, `build-rerelease-game`) for engine-only
  default builds, and add generated documentation, compatibility ledger,
  roadmap, and automated C/C++/Python test suites.
- Expand the immutable profile catalog to **nineteen registered id Tech 2
  profiles across seventeen titles**, all available in every build:
  - **Quake & Hexen II family**: retail **Quake** (`q1`, `id1`/`hipnotic`/
    `rogue`, 64-bit-safe QuakeC v6 & FTE v7 + isolated `EXT_CSQC` `csprogs.dat`
    VM, `BSP29`/`2PSB`/`BSP2`/`BSPX`/`LIT2`, `effectinfo.txt`, `32768` dynamic
    edicts, fixed `72 Hz` physics, live `game <mod>`, Mods/Maps/Server
    Browsers, speedrun demo tooling, and bidirectional `QuakeSpasm-Spiked`
    interop; [retail](docs/fntech2/2026-12-12-q1-retail-support.md),
    [mega-maps](docs/fntech2/2026-12-12-q1-megamap-and-visual-parity.md),
    [QuakeC](docs/fntech2/2026-12-12-q1-quakec-extensions.md),
    [ecosystem](docs/fntech2/2026-12-12-q1-ecosystem-complete.md)), **Quake
    Rerelease** (`q1re`, `QuakeEX.kpf`, `$qc_*` localization, `dopa`/`mg1`,
    Nine Inch Nails OGG tracks, live-toggleable `r_q1_md5` GPU-skinned MD5
    overrides, and quiet offline service boundary), and **Hexen II** (`hexen2`,
    `data1`/`portals`, 8-hull BSP29, `RAPO` v50, `IDSP` v2, HexenC v6 VM with
    118 builtins, 6-hull physics & `movechain`, hub persistence, `H2_CE_*`,
    Protocols `18`/`19`, fixture-verified;
    [record](docs/fntech2/2026-12-13-hexen2-support.md)).
  - **Quake II core & official releases**: classic **Quake II** (`q2`, retail
    `3.20` `baseq2`/`xatrix`/`rogue`/`ctf`, full retail *Zaero* and 1998
    *Juggernaut* commercial expansions with Yamagi `<map>@<crc>.ent` mapfixes
    and VFS `.cin` streaming, retail classic `137,216 B` `.sv2` saves, demos
    `26`–`34` + MVD/GTV, bidirectional Protocol `34` interop with retail
    `quake2.exe`; [classic/demo/test](docs/fntech2/2026-12-12-q2-classic-demo-test-compatibility.md),
    [Zaero & Juggernaut](docs/fntech2/2026-12-13-zaero-and-juggernaut-support.md)),
    **Quake II Demo** (`q2-demo`), **Quake II Test** (`q2-test`, October 1997
    pre-release `4 / 4` gates `PASS` with isolated 42-import API v1 proxy and
    Protocol `25` demos), and **Quake II Rerelease** (`q2re`, `6 / 8` gates
    `PASS` with stock `game_x64.dll`, `Q2Game.kpf`, all 5 campaigns up to
    `35.6 MB` `QBSP`, 20-weapon radial wheel + DOF, `SSV2` saves, KEX
    `2022`/`2023` + `1038` + `.mvd2` demos, and bidirectional `Q2REPRO`
    interop; [record](docs/fntech2/2026-12-12-q2re-and-q2-full-compatibility-verification.md)).
  - **Commercial id Tech 2 licensees**: **SiN / SiN Gold** (`sin`, `SPAK`/`SRPK`
    `.sin`, `RBSP` v1, `.swl`, `SDEF`/`SBM`/`SAM`, `SPRT`, `.mus`, 90-slot
    `GetGameApi` v13/v14 `sin_proxy`; [record](docs/fntech2/2026-12-13-sin-support.md)),
    **Heretic II** (`heretic2`, `Htic2-*.pak`, `.m8`/`.m32`/16-node `.fm`/
    `.sp2`/`.fnt`/`.bk`/`.smk`, clean-room Win32 `quake2.dll` shim + 77-import
    proxy, third-person camera, Protocol `51`; [record](docs/fntech2/2026-12-13-heretic2-support.md)),
    **Kingpin: Life of Crime** (`kingpin`, `main/`, `IDPX` v4 MDX multi-subobject
    actors, Retail & 1999 Demo proxy, Protocol `31`/`32`; [record](docs/fntech2/2026-12-13-kingpin-support.md)),
    **John Romero's Daikatana** (`daikatana`, 72-byte compressed PAK, `IBSP`
    v41, WAL v3, BMP chroma-key, `DKMD` v1/v2, IMA ADPCM WAV, architecture-neutral
    clean-room GPL runtime; [record](docs/fntech2/2026-12-13-daikatana-support.md)),
    **Soldier of Fortune** (`sof`, `IBSP` v46 decoupled lightmaps, `.m32`/`.ifl`/
    `.adp`/`pics/sky/*.txt`, full uncompressed & compressed `.ghb` GHOUL models,
    architecture-neutral clean-room `GetSoFGameAPI`, 52-map retail sweep;
    [record](docs/fntech2/2026-12-13-sof-support.md)), and **Anachronox**
    (`anachronox`, all 11 retail `ADAT` v9 `.dat` archives / `98` BSP maps,
    `ATD1`/`BMP`/`MD2` v15/`MDA1`, two-sided alpha-tested foliage,
    architecture-neutral clean-room RPG runtime; [record](docs/fntech2/2026-12-13-anachronox-support.md)).
  - **Indie & standalone community titles**: **Gravity Bone** (`gravitybone`,
    full entity/TE/decal/particle/envmap/scroll `.script` parity across OpenGL
    & Vulkan; [Blendo](docs/fntech2/2026-12-11-game-management-and-blendo-verification.md),
    [entities & effects](docs/fntech2/2026-12-13-gravitybone-entities-and-effects.md)),
    **Thirty Flights of Loving** (`tfol`, 59-import KMQuake2 0.20 ABI),
    **AQtion** (`aqtion`; [record](docs/fntech2/2026-12-12-aqtion-support.md)),
    **D-Day: Normandy** (`dday`; [record](docs/fntech2/2026-12-12-dday-support.md)),
    **Digital Paint: Paintball 2** (`paintball2`, SKM1+SKP skeletal baker,
    `hr4/`, Protocol `34` retail server interop; [record](docs/fntech2/2026-12-12-paintball2-support.md)),
    and **UFO: Alien Invasion 2.5** (`ufoai`, BSP v78 RMA, 3D Earth Geoscape /
    Bases / Battlescape on unified OpenGL & Vulkan `R_Mesh3D`, XML `.savx`,
    bidirectional TCP Protocol `18` interop; [record](docs/fntech2/2026-12-13-ufoai-support.md)).
- Add modular in-process **OpenGL / Vulkan renderer dispatch** (`r_renderer` =
  `opengl` | `vulkan`, live switching with zero leaks, dynamic `VK_NO_PROTOTYPES`
  loader on Win64 & Win32, `q2re` dynamic lighting & shadowmapping) and complete
  the full **`PERF-01`–`PERF-12` GPU-driven renderer, loading & parallel
  jobbing program**: unified `FNTECH2_PERF_JSON` telemetry, zero mid-frame
  `vkQueueWaitIdle` stalls, persistent coherent GL rings, Vulkan slab VRAM
  suballocator & `VkPipelineCache`, GL shader binary disk cache, PVS/frustum
  world batching, Early-Z discard-free opaque pipelines, VK MRT bloom & merged
  postprocess+UI pass, GPU-resident shadowmaps with static/dynamic layer reuse,
  hardware GL PCF, `16×8×24` compute clustered dynamic lighting, GPU compute
  lightstyles, native BC1–BC7 `.dds` + `.ktx2`, bindless MDI & compute
  frustum/backface/Hi-Z culling, double-buffered immutable render-thread frame
  snapshots, `O(1)` VFS index, cross-map texture LRU, parallel archive I/O &
  cold Vulkan pipeline warming (`46.4×` VK cold), bounded parallel job system,
  and truthful 4-tier `r_hw_caps_t` / `r_renderTier` hardware ladder
  ([Vulkan parity](docs/fntech2/2026-12-11-vulkan-renderer-parity.md),
  [PERF-10](docs/fntech2/2026-12-13-perf10-render-thread-snapshot.md),
  [PERF-11](docs/fntech2/2026-12-13-perf11-loading-pipeline.md),
  [PERF-12](docs/fntech2/2026-12-13-perf12-foundations.md)).
- Add the **11-tier vanilla-to-modern & era-authentic retro experience preset
  ladder** (`Vanilla / Purist`, `Retro CRT`, `Software (1997)`, `3dfx Voodoo2`,
  `PlayStation 1`, `Nintendo 64`, `Low Power`, `Competitive`, `Balanced`,
  `Quality`, `Ultra`) with truthful hardware auto-detect, 15 s Keep-or-Revert
  transactional display guard, per-row reset marks, dependent-row capability
  gates, and an opt-in MIT **`RmlUi 6.3` + FreeType 2 modern client UI**
  (`ui_backend classic|modern`, defaulting to `classic` with zero overhead and
  zero dedicated-server linkage; [record](docs/fntech2/2026-12-12-rmlui-modern-ui.md)).
- Complete **`CORE-01`–`CORE-04` desktop, save & stability gates** across
  Windows x64, Windows x86, and Linux x64 (SDL3 `3.4.22`, native X11, native
  Wayland): sub-millisecond hybrid pacing & adaptive vsync, Borderless Windowed
  Fullscreen (`vid_fullscreen 0/1/2`) & `vid_display`, `vid_restart fast`
  window reuse, FBO-first Alt+Tab-safe gamma (`r_ignorehwgamma 1`), atomic
  rotating quicksaves/autosaves + unified Save UI, `cl_loadpaused`, opt-in
  CRC-verified `sv_map_fixes`, per-mod delta config isolation, per-game
  high-DPI window icons (`cl_gameIcon`), `com_headless 2`, and Win32
  `/LARGEADDRESSAWARE` + graceful 4-stage OOM fallback
  ([record](docs/fntech2/2026-12-13-core-gates-closure.md)).
- Upgrade **OpenAL Soft spatial audio & input/motion controls**: automatic live
  output hotplug & disconnect recovery (`ALC_SOFT_system_events` /
  `alcReopenDeviceSOFT`), in-menu Audio Output Device/HRTF/Doppler/`s_bsp_soundpos`
  controls, Now Playing HUD ([AUD-02](docs/fntech2/2026-12-13-aud02-hotplug-audio-ux.md)),
  fnTech3-aligned input policy + raw/CPI mouse accel, cross-backend SDL3
  gamepads, gravity-aligned RWS **gyro aiming**, **Flick Stick**, outer-rim
  boost, and 12-voice combat/audio-envelope **haptics** with gyro dampening
  ([input rework](docs/fntech2/2026-12-12-input-system-rework.md),
  [INP-02](docs/fntech2/2026-12-13-inp02-gyro-flickstick-haptics.md)).
- Add clean-room runtime **Recast/Detour navmesh + 3D `VolumeNav` + bot brain**
  behind `inc/server/bot_api.h`, unified multi-arch `win64`+`win32`
  **`fntech2-launcher`** auto-dispatch with inline Mod/Map/Skill pickers,
  multi-master filtered Server Browser, interactive `.dm2` scrubbing, POSIX
  `0644` `game.so` / Mach-O / Steam Deck / MoltenVK support, audited engine-only
  `scripts/package_release.py` + `packaging/` manifests, and `docs/MIGRATION.md`
  ([ecosystem record](docs/fntech2/2026-12-12-q2-defacto-ecosystem-and-distribution.md)).
