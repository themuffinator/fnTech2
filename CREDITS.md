# Credits

## Project lineage

fnTech2 is built on a GPL-2.0-or-later id Tech 2 engine lineage:

- [Paril/q2repro](https://github.com/Paril/q2repro) (`rerelease-game` branch),
  by Jonathan "Paril" Barkley and contributors, supplies the direct engine
  foundation for Quake II and Quake II Rerelease support. Pinned baseline
  commit:
  [`d9b759715e798cdba37200998607152480231850`](https://github.com/Paril/q2repro/commit/d9b759715e798cdba37200998607152480231850).
- [res2k/q2proto](https://github.com/res2k/q2proto), by Frank Richter and
  contributors, supplies the modular Quake II network and demo protocol codec
  library (`q2proto/` submodule), pinned at
  [`17cdce41baa1032dee9e79cfe2f110a90f7b13e8`](https://github.com/res2k/q2proto/commit/17cdce41baa1032dee9e79cfe2f110a90f7b13e8).
- [Q2PRO](https://github.com/skullernet/q2pro), by Andrey "skuller" Nazarov and
  contributors, is the upstream engine foundation of `q2repro`.
- id Software's [Quake source release](https://github.com/id-Software/Quake)
  (GPL-2.0-or-later) is the reference specification for fnTech2's Quake 1 (`q1`)
  asset, WAD2/BSP29/MDL/SPR, QuakeC v6 VM (`progs.dat`), hull physics,
  NetQuake Protocol `15`, `.dem`, and `.sav` compatibility subsystem
  (`inc/q1/`, `src/q1/`).
- id Software's [Quake II source release](https://github.com/id-Software/Quake-2)
  (GPL-2.0-or-later) is the original id Tech 2 engine foundation.

These upstream engine sources use GPL-2.0-or-later headers and are compatible
with fnTech2's GPLv2 license. Original file headers and provenance comments
remain authoritative.

## Incorporated and adapted GPL-2.0-or-later components

- [WORR](https://github.com/DarkMatter-Productions/WORR) (GPL-2.0-or-later,
  pinned reference
  [`cae4f51b8c6a6cda5a18419ac54645c0a767adb9`](https://github.com/DarkMatter-Productions/WORR/commit/cae4f51b8c6a6cda5a18419ac54645c0a767adb9)):
  the Vulkan renderer (`src/rend_vk/` and GLSL shaders under
  `src/rend_vk/shaders/`), shared renderer front-end modules (`inc/renderer/`
  and `src/renderer/`), and OpenGL renderer parity improvements
  (`src/refresh/`) are adapted from WORR's `GPL-2.0-or-later` renderer stack.
  fnTech2 extends this stack with a dynamic `VK_NO_PROTOTYPES` Vulkan loader
  (`src/rend_vk/qvk.{h,c}`), engine-codec image I/O (`src/renderer/image_codec.c`,
  avoiding vendored `stb` headers), logical `.wal`/`.pcx` override dimensions,
  MD3 multi-mesh support, classic planar `gl_shadows` stencil projection,
  `gl_dotshading`, bidirectional `gl_*`/`vk_*` cvar synchronization,
  inverted-viewport fast-lit culling and MSAA fixes, `q2re` dynamic
  lighting/shadowmapping refinements (2-hop `pvs2_matrix` caster replication,
  torso-mounted `EF_FLASHLIGHT`, stable-key priority/hysteresis dlight
  selection, wide-cone cubemap fallback, BSP+PVS shadow traversal, and
  depth-scaled FP16 EVSM), and client weapon/inventory wheel, multi-mode weapon
  bar, and contextual depth-of-field architecture (`src/client/wheel.c`,
  `src/client/view.c`, and OpenGL/Vulkan optical bokeh DOF pipelines, with
  clean-room Q2RE layout fixes, `drop_index` localization independence,
  procedural arrow rendering, and independent Vulkan DOF/bloom blur kernels).
- [fnTech3](https://github.com/themuffinator/fnTech3) (GPL-2.0-or-later, pinned
  reference
  [`0e007edab1cab21a785e3505b11188ab3641eef3`](https://github.com/themuffinator/fnTech3/commit/0e007edab1cab21a785e3505b11188ab3641eef3))
  defines the unified profile-driven architecture, compatibility gate ledger,
  evidence discipline, version/documentation generation workflow, and release
  practices mirrored by fnTech2. `scripts/fntech2_meta.py`,
  `scripts/generate_docs.py`, the `.install/README.html` template, the unified
  game management system (`inc/common/game_manager.h`,
  `src/common/game_profile.cpp`), the native SDL3 + Dear ImGui launcher
  (`src/launcher/`), and the reworked client input architecture (pure shared
  policy/math/filter/Unicode helpers in `inc/client/input_policy.h` and
  `src/client/input_policy.c`, reserved command-buffer headroom and generation
  tags, modifier-pair aggregation, multi-style mouse acceleration/CPI/view
  filtering, pointer presentation/projection alignment across Win32/SDL3/X11/
  Wayland, and SDL3 gamepad lifecycle handling in `src/client/gamepad.c`),
  decoration-aware window placement, multi-monitor fullscreen/DPI management,
  and debounced interactive resize scheduling (`inc/client/video.h`,
  `src/client/vid_policy.c`, `src/client/refresh.c`,
  `src/unix/video/sdl_macos_window.{h,m}`, and Win32/SDL3/X11/Wayland backend
  handling), the
  final-pass CRT emulation (`inc/renderer/crt_params.h`, OpenGL `GLS_CRT` in
  `src/refresh/shader.c`, and Vulkan `src/rend_vk/shaders/vk_crt.frag`), and the
  spatial acoustics design (reference for clean-room C99 ray-traced occlusion,
  speaker output mode mapping, strict UI dry-bus isolation, `FQAZ` v1/v2/v3
  `.azb` binary sidecars, and offline BSP acoustic zone compiler in
  `src/client/sound/acoustics.{h,c}`, `src/client/sound/audio_zones.{h,c}`, and
  `tools/audiozones/fntech2_audiozonesc.c`), and the deterministic engine
  sidecar packaging, offline HTML player manual, and PE/ELF/layout release
  auditing pipeline (`scripts/sidecar_pkg.py`, `scripts/build_sidecar_pkg.py`,
  `scripts/player_manual.py`, `docs/manual/{manual.css,manual.js}`,
  `scripts/verify_release_layout.py`, `scripts/windows_pe.py`,
  `scripts/check_windows_runtime_deps.py`, and `scripts/check_elf_glibc.py`)
  adapt or reference fnTech3's GPL-2.0-or-later architecture and tooling.
- [KMQuake2](https://www.markshan.com/knightmare/) (by Knightmare,
  GPL-2.0-or-later) and Blendo Games' open-source
  [Gravity Bone](https://github.com/blendogames/gravitybone) and
  [Thirty Flights of Loving](https://github.com/blendogames/thirtyflightsofloving)
  releases (by Brendon Chung / Blendo Games, GPL-2.0-or-later): used as
  reference specifications for the frozen KMQuake2 game ABI
  (`inc/shared/kmq2_game.h`), isolated server proxy (`src/server/kmq2_proxy/`),
  `.script` material parser (`inc/common/kmq2_script.h`,
  `src/common/kmq2_script.c`), and Blendo client/HUD/cinematic/audio contracts.
- [Digital Paint: Paintball 2](https://github.com/rorgoroth/DigitalPaintball2)
  (by Nathan "jitspoe" Wulf / Digital Paint, GPL-2.0-or-later) and Victor
  Luchits' QFusion SKM1 skeletal format (GPL-2.0-or-later): used as format and
  protocol reference specifications for fnTech2's SKM1+SKP skeletal baker
  (`inc/format/skm.h`, `src/common/skm.c`), Paintball 2 `hr4/` texture scaling,
  Protocol 34 print/temp-entity extensions, and client HUD layout.
- Raven Software's GPL-2.0-or-later *Hexen II* & *HexenWorld* source releases,
  the GPL-2.0-or-later [Hammer of Thyrion (`uhexen2`)](https://github.com/sezero/uhexen2)
  port (by Ozkan Sezer and contributors), and the GPL-2.0-or-later
  [FTEQW](https://github.com/fte-team/fteqw) engine (reference observations
  only): consulted for exact Hexen II (`hexen2`) and HexenWorld (`hw`) file
  formats, 8-hull BSP29, `RAPO` v50 MDL, HexenC opcode/builtin tables,
  Protocol `18`/`19`, HexenWorld Protocol `24`/`25`/`26`, Raven Software's
  static Huffman packet compression table, 6-hull `HW_PlayerMove`, and Siege
  wire/VM contracts implemented clean-room in `inc/q1/h2_defs.h`,
  `inc/q1/hw_defs.h`, `src/q1/h2_*.c`, and `src/q1/hw_*.c`.
- [Yamagi Quake II](https://github.com/yquake2/yquake2) (GPL-2.0-or-later) and
  Team Evolve's GPL-2.0-or-later *Zaero* game source release: used strictly as
  compatibility reference observations (no code copied) for the `sv_entfile`
  `<map>@<crc>.ent` mapfix naming convention (used by community *Juggernaut* and
  *Zaero* entity fixes) and retail *Zaero* item/userinfo/sound-table contracts
  implemented cleanly in `src/common/q2_expansions.c` and `src/common/cmodel.c`.
- [KMKingpin](https://github.com/hypov8/KMKingpin) (by hypov8 and
  contributors, GPL-2.0-or-later) and Xatrix Entertainment's published Kingpin
  v1.21 game mod SDK: used as reference specifications for fnTech2's clean-room
  MDX (`IDPX` v4) multi-subobject model baker (`inc/format/mdx.h`,
  `src/common/mdx.c`), frozen Kingpin Retail & 1999 Demo ABI layouts
  (`inc/shared/kingpin_game.h`), isolated server game proxy
  (`src/server/kingpin_proxy/`), Protocol `31`/`32` wire & `.dm2` demo codec
  (`inc/common/kingpin_proto.h`, `src/common/kingpin_proto.c`), and Kingpin
  client/HUD/audio/effects subsystem (`src/client/kingpin_client.{h,c}`).
- **SiN clean-room interoperability subsystem**: `inc/format/sin.h`,
  `src/common/sin_assets.c`, `src/common/sin_model.c`, `inc/shared/sin_game.h`,
  and `src/server/sin_proxy/` are clean-room `GPL-2.0-or-later` implementations
  built from published id Tech 2 / SiN format specifications, Ritual
  Entertainment's published SiN mod SDK conventions, and lawful black-box
  interoperability observation of user-supplied SiN installations. No retail
  SiN game data, `.sin` archives, or DLLs are redistributed.
- **Heretic II clean-room interoperability subsystem**: `inc/format/heretic2.h`,
  `src/common/heretic2_assets.c`, `inc/shared/heretic2_game.h`,
  `src/common/h2_quake2_shim.c`, `src/common/h2_shim_host.c`,
  `src/server/heretic2_proxy/`, `inc/common/heretic2_proto.h`,
  `src/common/heretic2_proto.c`, and `src/client/heretic2_client.c` are
  clean-room `GPL-2.0-or-later` implementations built from published Quake II /
  Heretic II format specifications, official mod SDK conventions, and lawful
  black-box interoperability observation of user-supplied retail installations.
- [Yamagi Quake II `pakextract`](https://github.com/yquake2/pakextract)
  (BSD-2-Clause), [Yamagi Quake II `ref_vk`](https://github.com/yquake2/ref_vk)
  (GPL-2.0-or-later), and [TrenchBroom](https://github.com/TrenchBroom/TrenchBroom)
  (GPL-3.0, consulted solely as public binary format documentation): used as
  public format references alongside black-box inspection of official April 2000
  Daikatana Demo assets for fnTech2's clean-room GPL-2.0-or-later Daikatana
  codecs (`inc/format/daikatana.h`, `src/common/daikatana_assets.c`,
  `inc/format/dkm.h`, `src/common/dkm.c`), built-in clean-room server runtime
  (`src/daikatana/`), and HUD (`src/client/daikatana_hud.c`). No proprietary or
  unlicensed Daikatana engine/DLL code was consulted or incorporated.
- **Anachronox clean-room interoperability subsystem**: `inc/format/anachronox.h`,
  `inc/format/anox_model.h`, `src/common/anox_assets.c`,
  `src/common/anox_model.c`, `src/anachronox/`, and `src/client/anox_hud.c` are
  clean-room `GPL-2.0-or-later` implementations built from published id Tech 2 /
  Anachronox format specifications and lawful black-box interoperability
  observation of user-supplied retail and official demo installations. No
  proprietary Anachronox game data, `.dat` archives, or retail DLLs are
  redistributed.
- [UFO: Alien Invasion](https://github.com/ufoaiorg/ufoai) (`ufoai_2.5` branch,
  by the UFO:AI team and contributors, GPL-2.0-or-later, pinned reference
  [`59e97870caaab03960e4ea7d16b2de3c18898c94`](https://github.com/ufoaiorg/ufoai/commit/59e97870caaab03960e4ea7d16b2de3c18898c94)):
  the UFO:AI 2.5 game runtime adapted under `src/ufoai/` (BSP v78 multi-tile
  loading, Random Map Assembly, 3D grid routing, `.ufo` script parsing, TCP
  Protocol 18 networking, Battlescape, Campaign / Geoscape / Bases / Research /
  Equipment, and declarative UI engine) is adapted from UFO:AI's
  `GPL-2.0-or-later` source release with original copyright and license headers
  preserved. fnTech2 replaces UFO:AI's legacy `SDL 1.2`, direct OpenGL,
  `SDL_mixer`, `SDL_ttf`, `mxml`, and `libintl` dependencies with fnTech2's
  unified OpenGL + Vulkan `R_Mesh3D`/`R_UI` renderer bridge, OpenAL Soft +
  FFmpeg audio, FreeType 2 font rasterizer, SDL3/Win32/X11/Wayland input,
  self-contained C++ XML DOM (`src/ufoai/common/xml.cpp`), and self-contained
  GNU `.mo` reader (`src/ufoai/client/cl_i18n.cpp`). No UFO:AI game data,
  archives, or native `game.dll` modules are redistributed.
- **Soldier of Fortune clean-room interoperability subsystem**:
  `inc/format/sof.h`, `src/common/sof_assets.c`, `src/common/sof_ghoul.c`,
  `src/sof/`, and `src/client/sof_hud.c` are clean-room `GPL-2.0-or-later`
  implementations built from published id Tech 2 format specifications and
  lawful black-box interoperability observation of user-supplied retail and
  official demo installations. No proprietary or unlicensed Soldier of Fortune
  engine or DLL code was consulted or incorporated.
- [Ironwail](https://github.com/andrei-drexler/ironwail) (GPL-2.0-or-later,
  architectural reference only — no code copied): inspired fnTech2's clean-room
  GPU-driven rendering optimizations (persistent coherent rings, compute
  clustered dynamic lighting, GPU compute lightstyles, bindless MDI, and
  compute culling across OpenGL and Vulkan).

## Third-party libraries and components

fnTech2 consumes maintained open-source libraries via system packages or Meson
wraps under `subprojects/*.wrap`:

- [zlib-ng](https://github.com/zlib-ng/zlib-ng) / [zlib](https://zlib.net/) —
  DEFLATE compression/decompression for archives, protocols, and PNGs.
- [SDL3](https://github.com/libsdl-org/SDL) — cross-platform windowing, input,
  and audio output (Meson build overlay adapted from
  [Meson WrapDB](https://github.com/mesonbuild/wrapdb), MIT License).
- [OpenAL Soft](https://openal-soft.org/) — spatial 3D audio and EFX reverb.
- [libpng](http://www.libpng.org/pub/png/libpng.html) and
  [libjpeg-turbo](https://libjpeg-turbo.org/) — PNG and JPEG texture and
  screenshot codecs.
- [libcurl](https://curl.se/libcurl/) — HTTP content downloads.
- [FFmpeg](https://ffmpeg.org/) (`libavcodec`, `libavformat`, `libavutil`,
  `libswresample`, `libswscale`) — cinematic (`idcin`, `roq`/`roq_dpcm`,
  `smackvideo`/`smackaudio` `.smk`, Ogg Theora) and music (Ogg Vorbis, MP3,
  PCM) decoding.
- [Dear ImGui](https://github.com/ocornut/imgui) (`v1.92.9b`, MIT License) —
  immediate-mode GUI toolkit powering the standalone `fntech2-launcher`
  (`subprojects/imgui.wrap`).
- [RmlUi](https://github.com/mikke89/RmlUi) (`6.3`, MIT License) — HTML/CSS-like
  retained UI library powering fnTech2's optional modern client UI
  (`ui_backend modern`, `subprojects/rmlui.wrap` + clean-room
  `subprojects/packagefiles/rmlui/meson.build`, client-only, never linked into
  `fntech2.ded`). Architectural and UX concepts for the preset ladder,
  transactional settings engine, and retained UI optimization pillars draw
  clean-room inspiration from
  [openQ4](https://github.com/themuffinator/openQ4) without copying code or
  assets.
- [FreeType 2](https://freetype.org/) (`2.15.0`, FreeType License /
  GPL-2.0-or-later) — vector glyph rasterization for HiDPI RmlUi typography and
  UFO: Alien Invasion (`ufoai`) TrueType UI fonts (`subprojects/freetype2.wrap`,
  client-only).
- [Khronos Vulkan-Headers](https://github.com/KhronosGroup/Vulkan-Headers)
  (Apache-2.0 / MIT) — compile-time Vulkan C API headers used with
  `VK_NO_PROTOTYPES` dynamic runtime loading (no static `vulkan-1.lib`
  dependency).
- [jsmn](https://github.com/zserge/jsmn) — minimal JSON tokenizer (`inc/common/jsmn.h`).
- [RecastNavigation](https://github.com/recastnavigation/recastnavigation)
  (`Recast` and `Detour`, zlib License) — runtime navigation mesh voxelization
  and polygon mesh generation.
- Martin Pool's `strnatcmp` (`src/common/natsort.c`, `inc/common/natsort.h`) —
  natural archive sorting matching Quake II Rerelease.

See [`THIRD_PARTY_NOTICES.md`](THIRD_PARTY_NOTICES.md) for license details and
provenance summaries.

## Trademarks

Quake, Quake Rerelease, Hexen II, Portal of Praevus, Quake II, Quake II: The
Reckoning, Quake II: Ground Zero, Quake II Rerelease, Zaero, Juggernaut: The
New Story, SiN, Wages of Sin, Heretic II, Kingpin: Life of Crime, Daikatana,
Soldier of Fortune, Anachronox, Gravity Bone, Thirty Flights of Loving, AQtion,
D-Day: Normandy, Digital Paint: Paintball 2, UFO: Alien Invasion, id Tech,
Steam, GOG, Xbox, 3dfx Voodoo, PlayStation, and Nintendo 64 are trademarks of
their respective owners. fnTech2 is an independent, non-affiliated open-source
engine project.
