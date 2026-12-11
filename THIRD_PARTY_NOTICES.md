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
- **fnTech3 tooling adaptation**: `scripts/fntech2_meta.py`,
  `scripts/generate_docs.py`, and `docs/templates/install-readme.html.in` are
  adapted from [themuffinator/fnTech3](https://github.com/themuffinator/fnTech3)
  (`0e007edab1cab21a785e3505b11188ab3641eef3`), licensed under
  `GPL-2.0-or-later`.

## In-tree permissive components inherited from q2repro

- **jsmn** (`inc/common/jsmn.h`): MIT License, Serge Zaitsev.
- **strnatcmp** (`src/common/natsort.c`, `inc/common/natsort.h`): zlib License,
  Martin Pool.

## Reference-only projects (no incorporated code)

- **WORR** ([DarkMatter-Productions/WORR](https://github.com/DarkMatter-Productions/WORR),
  `GPL-2.0-or-later`): architectural reference and inspiration only at
  bootstrap.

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
- `openal-soft.wrap` (LGPL-2.0-or-later)
- `libpng.wrap` (libpng License)
- `libjpeg-turbo.wrap` (IJG / Modified BSD / zlib)
- `libcurl.wrap` (curl License)
- `ffmpeg.wrap` (LGPL-2.1-or-later / GPL-2.0-or-later configuration)
- `khr-headers.wrap` (Apache-2.0 / MIT Khronos registry headers)
- `fmt.wrap` / `jsoncpp.wrap` (used only when optional `build-rerelease-game`
  is explicitly enabled)

Each dependency's full license text is distributed with its upstream source
package.
