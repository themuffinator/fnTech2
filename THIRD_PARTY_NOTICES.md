# Third-party notices

This file records externally sourced code and dependencies that warrant notice
beyond preserved per-file license headers. It supplements, and does not
replace, [`LICENSE`](LICENSE) or the licenses shipped with each dependency.

## Inherited engine lineage

- **Quake II / Q2PRO / q2repro**: The core engine source tree is inherited from
  [Paril/q2repro](https://github.com/Paril/q2repro) at commit
  `d9b759715e798cdba37200998607152480231850`, descending from
  [skullernet/q2pro](https://github.com/skullernet/q2pro) and id Software's
  Quake II release under GNU General Public License, version 2 or later
  (`GPL-2.0-or-later`). All original copyright and license headers are
  preserved.
- **q2proto** (`q2proto/` submodule): Copyright (C) Frank Richter and
  contributors, pinned at `17cdce41baa1032dee9e79cfe2f110a90f7b13e8`, licensed
  under `GPL-2.0-or-later`.
- **fnTech3 tooling & launcher adaptation**: `scripts/fntech2_meta.py`,
  `scripts/generate_docs.py`, `docs/templates/install-readme.html.in`, the
  unified game manager / profile prober (`inc/common/game_manager.h`,
  `src/common/game_profile.cpp`), and the native SDL3 + Dear ImGui launcher
  (`src/launcher/`) are adapted from
  [themuffinator/fnTech3](https://github.com/themuffinator/fnTech3)
  (`0e007edab1cab21a785e3505b11188ab3641eef3`), licensed under
  `GPL-2.0-or-later`.
- **KMQuake2 / Blendo Games reference contracts**: `inc/shared/kmq2_game.h`,
  `src/server/kmq2_proxy/`, `inc/common/kmq2_script.h`,
  `src/common/kmq2_script.c`, and Blendo client/HUD/renderer extensions are
  implemented cleanly in fnTech2 using the GPL-2.0-or-later
  [KMQuake2](https://www.markshan.com/knightmare/),
  [Blendo Games Gravity Bone](https://github.com/blendogames/gravitybone), and
  [Blendo Games Thirty Flights of Loving](https://github.com/blendogames/thirtyflightsofloving)
  source releases as ABI and behavior references. No retail Blendo game data,
  archives, or native DLLs are redistributed.
- **Digital Paint: Paintball 2 & SKM1 reference contracts**: `inc/format/skm.h`,
  `src/common/skm.c`, and Paintball 2 client/HUD/protocol extensions are
  implemented cleanly in fnTech2 under `GPL-2.0-or-later` using the GPL-2.0-or-later
  [Digital Paint: Paintball 2](https://github.com/rorgoroth/DigitalPaintball2)
  source release (including Victor Luchits' GPL-2.0-or-later QFusion SKM1 format)
  as format and behavior references. No Paintball 2 game data, maps, models,
  textures, or game modules are redistributed.
- **Kingpin: Life of Crime reference contracts**: `inc/format/mdx.h`,
  `src/common/mdx.c`, `inc/shared/kingpin_game.h`, `inc/common/kingpin_proto.h`,
  `src/common/kingpin_proto.c`, `src/server/kingpin_proxy/`, and
  `src/client/kingpin_client.{h,c}` are implemented cleanly in fnTech2 under
  `GPL-2.0-or-later` using the GPL-2.0-or-later
  [KMKingpin](https://github.com/hypov8/KMKingpin) source port, Xatrix
  Entertainment's published Kingpin v1.21 mod SDK, and lawful black-box
  observation of the official 1999 Kingpin Demo as format, ABI, and wire
  references. No retail or demo Kingpin game data, archives, or native DLLs are
  redistributed.
- **Quake 1 & Hexen II clean-room runtimes**: `inc/q1/` and `src/q1/` (QuakeC
  v6 / FTE v7 / CSQC VMs, HexenC v6 VM, WAD2, BSP29/2PSB/BSP2/BSPX, MDL/RAPO/
  SPR, NetQuake `15`/`666`/`999`, Raven `18`/`19`) are authored cleanly under
  `GPL-2.0-or-later` using id Software's GPL-2.0-or-later Quake source release,
  Raven Software's GPL-2.0-or-later Hexen II source release, and FTEQW
  reference observations. No retail Quake or Hexen II game data, `QuakeEX.kpf`,
  or `progs.dat` binaries are redistributed.
- **SiN clean-room interoperability subsystem**: `inc/format/sin.h`,
  `src/common/sin_assets.c`, `src/common/sin_model.c`, `inc/shared/sin_game.h`,
  and `src/server/sin_proxy/` are authored cleanly under `GPL-2.0-or-later`
  from published format specifications, Ritual Entertainment's published SiN
  mod SDK conventions, and lawful black-box observation of user-supplied SiN
  installations. No retail SiN data, `.sin` archives, or DLLs are redistributed.
- **Heretic II clean-room interoperability subsystem**: `inc/format/heretic2.h`,
  `src/common/heretic2_assets.c`, `inc/shared/heretic2_game.h`,
  `src/common/h2_quake2_shim.c`, `src/common/h2_shim_host.c`,
  `src/server/heretic2_proxy/`, `inc/common/heretic2_proto.h`,
  `src/common/heretic2_proto.c`, and `src/client/heretic2_client.c` are
  authored cleanly under `GPL-2.0-or-later` from published Quake II / Heretic II
  format specifications, official mod SDK conventions, and lawful black-box
  interoperability observation of user-supplied retail installations. No retail
  Heretic II game data, archives, or DLLs (`gamex86.dll`, `Player.dll`,
  `H2Common.dll`) are redistributed.
- **Daikatana format references (clean-room implementation)**:
  `inc/format/daikatana.h`, `src/common/daikatana_assets.c`,
  `inc/format/dkm.h`, `src/common/dkm.c`, `src/daikatana/`, and
  `src/client/daikatana_hud.c` are implemented cleanly in fnTech2 under
  `GPL-2.0-or-later` using public format specifications from
  [yquake2/pakextract](https://github.com/yquake2/pakextract) (BSD-2-Clause),
  [yquake2/ref_vk](https://github.com/yquake2/ref_vk) (GPL-2.0-or-later), and
  [TrenchBroom](https://github.com/TrenchBroom/TrenchBroom) (format documentation
  only) alongside black-box observation of official free Daikatana Demo assets.
  No proprietary Daikatana game data, retail DLLs, or unlicensed source code are
  used or redistributed.
- **Anachronox clean-room interoperability subsystem**: `inc/format/anachronox.h`,
  `inc/format/anox_model.h`, `src/common/anox_assets.c`,
  `src/common/anox_model.c`, `src/anachronox/`, and `src/client/anox_hud.c` are
  authored cleanly under `GPL-2.0-or-later` from published format
  specifications and lawful black-box observation of user-supplied retail and
  official demo installations. No Anachronox `.dat` archives or retail DLLs are
  redistributed.
- **Soldier of Fortune clean-room interoperability subsystem**:
  `inc/format/sof.h`, `src/common/sof_assets.c`, `src/common/sof_ghoul.c`,
  `src/sof/`, and `src/client/sof_hud.c` are authored cleanly under
  `GPL-2.0-or-later` from published id Tech 2 format specifications and lawful
  black-box observation of user-supplied retail and official demo
  installations. No Soldier of Fortune game data, `.pak` archives, or retail
  DLLs are redistributed.
- **UFO: Alien Invasion 2.5 runtime adaptation**: `src/ufoai/` and
  `inc/ufoai/ufoai_bridge.h` adapt UFO:AI's `GPL-2.0-or-later` 2.5 engine
  sources from [ufoaiorg/ufoai](https://github.com/ufoaiorg/ufoai) (`ufoai_2.5`
  branch, pinned at `59e97870caaab03960e4ea7d16b2de3c18898c94`). All original
  copyright and `GPL-2.0-or-later` license headers are preserved. Legacy
  `SDL 1.2`, direct OpenGL, `SDL_mixer`, `SDL_ttf`, `mxml`, and `libintl`
  dependencies are omitted in favor of fnTech2's shared OpenGL/Vulkan renderer,
  OpenAL Soft/FFmpeg audio, FreeType 2, SDL3/native input, self-contained XML
  DOM (`src/ufoai/common/xml.cpp`), and GNU `.mo` catalog reader
  (`src/ufoai/client/cl_i18n.cpp`). No UFO:AI `base/0*.pk3` archives, maps,
  models, sounds, music, or retail `base/game.dll` modules are redistributed.
- **WORR renderer & client UX adaptation**: `src/rend_vk/` (Vulkan backend and
  GLSL shaders), shared `inc/renderer/` + `src/renderer/` front-end helpers,
  OpenGL parity updates in `src/refresh/`, and weapon/inventory wheel,
  multi-mode weapon bar, and contextual DOF design in `src/client/wheel.c` and
  `src/client/view.c` are adapted from
  [DarkMatter-Productions/WORR](https://github.com/DarkMatter-Productions/WORR)
  (`cae4f51b8c6a6cda5a18419ac54645c0a767adb9`), licensed under
  `GPL-2.0-or-later`. Vendored `stb_image*` headers from WORR were not
  incorporated; image decoding/encoding uses fnTech2's existing
  `libpng`/`libjpeg-turbo`/TGA/DDS codecs (`src/renderer/image_codec.c`).

## In-tree permissive components inherited from q2repro

- **jsmn** (`inc/common/jsmn.h`): MIT License, Serge Zaitsev.
- **strnatcmp** (`src/common/natsort.c`, `inc/common/natsort.h`): zlib License,
  Martin Pool.

## Compile-time SDK headers (dynamically loaded at runtime)

- **Vulkan-Headers** ([KhronosGroup/Vulkan-Headers](https://github.com/KhronosGroup/Vulkan-Headers),
  Apache-2.0 / MIT): detected from the system or `VULKAN_SDK` at configure time
  when `-Dvulkan` is enabled. fnTech2 compiles with `VK_NO_PROTOTYPES` and loads
  the platform Vulkan loader (`vulkan-1.dll`, `libvulkan.so.1`, or
  `libvulkan.1.dylib`) dynamically at runtime via `src/rend_vk/qvk.c`, with
  automatic fallback to OpenGL when Vulkan is unavailable.

## Licensing and clean-room compliance

fnTech2 is developed under `GPL-2.0-or-later` and aims to remain as legally and
license compliant as is reasonably and practically possible. The project does
not incorporate proprietary, leaked, private, or reverse-engineered engine code
(including the KEX engine). Retail compatibility is implemented solely from
GPL-compatible open-source baselines, published SDKs/specifications, and
black-box interoperability observation of user-supplied retail installations.

## Bundled dependency fallbacks (`subprojects/*.wrap`)

Meson resolves system packages first and falls back to the pinned wrap recipes
in `subprojects/`:

- `zlib-ng.wrap` (zlib License)
- `sdl3.wrap` (zlib License; Meson build overlay in `subprojects/packagefiles/sdl3/` adapted from [Meson WrapDB](https://github.com/mesonbuild/wrapdb) under the MIT License — see `subprojects/packagefiles/sdl3/LICENSE.build`)
- `openal-soft.wrap` (LGPL-2.0-or-later; Meson build overlay in `subprojects/packagefiles/openal-soft/` adapted from [Meson WrapDB](https://github.com/mesonbuild/wrapdb) under the MIT License — see `subprojects/packagefiles/openal-soft/LICENSE.build`)
- `libpng.wrap` (libpng License)
- `libjpeg-turbo.wrap` (IJG / Modified BSD / zlib)
- `libcurl.wrap` (curl License)
- `ffmpeg.wrap` (LGPL-2.1-or-later / GPL-2.0-or-later configuration)
- `khr-headers.wrap` (Apache-2.0 / MIT Khronos registry headers)
- `imgui.wrap` (MIT License, Dear ImGui `v1.92.9b` from [ocornut/imgui](https://github.com/ocornut/imgui), used by `fntech2-launcher`)
- `rmlui.wrap` (MIT License, RmlUi `6.3` from [mikke89/RmlUi](https://github.com/mikke89/RmlUi), with clean-room Meson build definition in `subprojects/packagefiles/rmlui/meson.build`; used exclusively by the optional `fntech2` modern UI when `-Drmlui` is enabled and never linked into `fntech2.ded`; openQ4 is referenced solely for architectural/UX inspiration with zero copied code or assets)
- `freetype2.wrap` (FreeType License / GPL-2.0-or-later, FreeType `2.15.0` from [freetype.org](https://freetype.org/) via Meson WrapDB; used by the `fntech2` client for RmlUi and UFO: Alien Invasion (`ufoai`) TrueType font rendering and never linked into `fntech2.ded`)
- `recastnavigation.wrap` (zlib License, `Recast` and `Detour` libraries from [recastnavigation/recastnavigation](https://github.com/recastnavigation/recastnavigation))
- `fmt.wrap` / `jsoncpp.wrap` (used only when optional `build-rerelease-game`
  is explicitly enabled)

Each dependency's full license text is distributed with its upstream source
package.
