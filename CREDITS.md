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
- id Software's [Quake II source release](https://github.com/id-Software/Quake-2)
  (GPL-2.0-or-later) is the original id Tech 2 engine foundation.

These upstream engine sources use GPL-2.0-or-later headers and are compatible
with fnTech2's GPLv2 license. Original file headers and provenance comments
remain authoritative.

## Architectural references and inspiration

- [fnTech3](https://github.com/themuffinator/fnTech3) (GPL-2.0-or-later, pinned
  reference
  [`0e007edab1cab21a785e3505b11188ab3641eef3`](https://github.com/themuffinator/fnTech3/commit/0e007edab1cab21a785e3505b11188ab3641eef3))
  defines the unified profile-driven architecture, compatibility gate ledger,
  evidence discipline, version/documentation generation workflow, and release
  practices mirrored by fnTech2. `scripts/fntech2_meta.py`,
  `scripts/generate_docs.py`, and the `.install/README.html` template adapt
  fnTech3's GPL-2.0-or-later tooling.
- [WORR](https://github.com/DarkMatter-Productions/WORR) (GPL-2.0-or-later,
  pinned reference
  [`cae4f51b8c6a6cda5a18419ac54645c0a767adb9`](https://github.com/DarkMatter-Productions/WORR/commit/cae4f51b8c6a6cda5a18419ac54645c0a767adb9))
  serves as an architectural and modernization reference for advancing
  `q2repro` (modern rendering/Vulkan/RT concepts, rerelease ergonomics, and
  packaging). No implementation code is incorporated at bootstrap.
- [Q2REX](https://github.com/DarkMatter-Productions/Q2REX) (private repository,
  pinned reference `daffbeae1c8a1a8f85c8c39fc3fbf12836291f66`) serves as
  **reference insight and UX/feature inspiration only** (rerelease
  compatibility expectations, multiplayer/demo UX, and accessibility concepts).
  No source text or proprietary material from Q2REX is incorporated into
  fnTech2.

## Third-party libraries and components

fnTech2 consumes maintained open-source libraries via system packages or Meson
wraps under `subprojects/*.wrap`:

- [zlib-ng](https://github.com/zlib-ng/zlib-ng) / [zlib](https://zlib.net/) —
  DEFLATE compression/decompression for archives, protocols, and PNGs.
- [SDL3](https://github.com/libsdl-org/SDL) — cross-platform windowing, input,
  and audio output.
- [OpenAL Soft](https://openal-soft.org/) — spatial 3D audio and EFX reverb.
- [libpng](http://www.libpng.org/pub/png/libpng.html) and
  [libjpeg-turbo](https://libjpeg-turbo.org/) — PNG and JPEG texture and
  screenshot codecs.
- [libcurl](https://curl.se/libcurl/) — HTTP content downloads.
- [FFmpeg](https://ffmpeg.org/) (`libavcodec`, `libavformat`, `libavutil`,
  `libswresample`, `libswscale`) — cinematic (`idcin`, Ogg Theora) and music
  (Ogg Vorbis, PCM) decoding.
- [jsmn](https://github.com/zserge/jsmn) — minimal JSON tokenizer (`inc/common/jsmn.h`).
- Martin Pool's `strnatcmp` (`src/common/natsort.c`, `inc/common/natsort.h`) —
  natural archive sorting matching Quake II Rerelease.

See [`THIRD_PARTY_NOTICES.md`](THIRD_PARTY_NOTICES.md) for license details and
provenance summaries.

## Trademarks

Quake, Quake II, Quake II: The Reckoning, Quake II: Ground Zero, Quake II
Rerelease, id Tech, Steam, and GOG are trademarks of their respective owners.
fnTech2 is an independent, non-affiliated open-source engine project.
