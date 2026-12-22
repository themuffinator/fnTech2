# Build Guide

fnTech2 builds one unified id Tech 2 engine distribution using **Meson** and
**Ninja**. A standard engine-only build produces:

- the shared client executable: `fntech2` (`fntech2.exe` on Windows);
- the dedicated server executable: `fntech2.ded` (`fntech2.ded.exe` on
  Windows);
- the native SDL3 + Dear ImGui launcher: `fntech2-launcher`
  (`fntech2-launcher.exe` on Windows, controlled by `-Dlauncher`); and
- the Meson C/C++ unit test binaries (run via `meson test`).

Every build includes all twenty-two registered game profiles (`q1`, `q1re`,
`qw`, `hexen2`, `hw`, `q2`, `q2-demo`, `q2-test`, `q2re`, `kmq2`, `gravitybone`, `tfol`, `aqtion`,
`dday`, `paintball2`, `kingpin`, `sin`, `heretic2`, `daikatana`, `anachronox`,
`ufoai`, `sof`). A successful build proves that the
engine compiles and links; it does not establish any game's compatibility.
Check each profile's runtime and interoperability gates in
[`docs/fntech2/COMPATIBILITY.md`](docs/fntech2/COMPATIBILITY.md).

## Cloning the repository

fnTech2 uses the [`q2proto`](https://github.com/res2k/q2proto) git submodule for
wire and demo protocol codecs. Clone with submodules included:

```sh
git clone --recurse-submodules https://github.com/themuffinator/fnTech2.git
cd fnTech2
```

If you already cloned without `--recurse-submodules`, initialize the required
protocol submodule before running `meson setup`:

```sh
git submodule update --init q2proto
```

> [!NOTE]
> The optional `subprojects/rerelease-game` submodule is only needed if you
> explicitly pass `-Dbuild-rerelease-game=true`. Standard engine-only builds
> only require `q2proto`.

## Architecture and native module boundaries

fnTech2 separates architecture-neutral games from platform-specific native game
libraries so every system gets honest, predictable behavior:

- **Architecture-neutral across every OS and CPU (`x64`, `x86`, `ARM64` on
  Windows, Linux, Steam Deck, and macOS)** — Quake (`q1`), Quake Rerelease
  (`q1re`), and QuakeWorld (`qw`, 64-bit-safe QuakeC v6/v7 + CSQC + `qwprogs.dat` VM), Hexen II (`hexen2`) and HexenWorld (`hw`, 64-bit-safe
  HexenC v6 / `hwprogs.dat` VM), Daikatana (`daikatana`, clean-room GPL runtime), Anachronox
  (`anachronox`, clean-room RPG runtime), and Soldier of Fortune (`sof`,
  clean-room `GetSoFGameAPI`) run identically without native DLL architecture
  constraints.
- **Windows x64 (`win64-dev`)** — runs all architecture-neutral profiles above
  plus 64-bit retail Quake II Rerelease (`game_x64.dll`), 64-bit Thirty Flights
  of Loving (when `kmq2gamex64.dll` is present), 64-bit AQtion / D-Day (`gamex86_64.dll`), and
  64-bit source-port mods.
- **Windows x86 (`win32-dev`)** — runs all architecture-neutral profiles above
  plus every 32-bit Windows retail module: original retail Quake II
  (`3.05`–`3.20`), mission packs (`xatrix`, `rogue`, `ctf`), commercial
  expansions (*Zaero*, *Juggernaut*), official Q2 demos, pre-release `q2test`
  (`gamex86.dll`), Gravity Bone (`kmq2gamex86.dll`), 32-bit Thirty Flights of
  Loving (`kmq2gamex86.dll`), 32-bit AQtion / D-Day, Digital Paint: Paintball 2
  Build 48 (`pball/gamex86.dll`), Kingpin: Life of Crime (`main/gamex86.dll`),
  retail SiN / SiN Gold (`gamex86.dll`, `GetGameApi` API v13/v14), Heretic II
  (`base/gamex86.dll`, `base/Player.dll`, `H2Common.dll` via fnTech2's
  clean-room `quake2.dll` bridge), and official UFO: Alien Invasion 2.5
  (`base/game.dll`).
  The [tested Thirty Flights of Loving Steam installation](docs/fntech2/2026-12-18-tfol-menus-and-reloads.md)
  supplied only `kmq2gamex86.dll` and uses this build.
  The [Gravity Bone reload check](docs/fntech2/2026-12-17-gravitybone-save-relocation.md)
  uses the Windows x86 client. Both build architectures run the synthetic
  `kmq2_abi_tests` records without a game installation.
  The [Blendo rendering checks](docs/fntech2/2026-12-18-blendo-lighting.md) use the same
  x86 modules. After changing `src/renderer/blendo_bloom.glsl`, regenerate
  Vulkan shaders and rebuild the client for the OpenGL embed.
- **Linux (`x86_64` / `aarch64` / `i686`)** — runs all architecture-neutral
  profiles above out of the box plus native client, dedicated server, and
  launcher targets for matching Linux game libraries (including 64-bit
  `kmq2gamex64.so`, `gamex86_64.so`, `gameaarch64.so`, and distro `game.so`).
- **macOS (`arm64` Apple Silicon / `x86_64`)** — runs all architecture-neutral
  profiles above out of the box plus native SDL3 client, dedicated server,
  launcher, OpenGL, and MoltenVK Vulkan support for matching Mach-O (`.dylib` /
  Universal) game libraries.

Because retail classic Q2 and several commercial licensee modules are 32-bit
Windows DLLs while retail Q2RE modules are 64-bit Windows DLLs, fnTech2
documents each architecture boundary plainly and ships a unified Windows
x64+x86 package whose launcher dispatches the matching build automatically.

## POSIX companion native game libraries (Linux, Steam Deck & macOS)

Core fnTech2 builds and releases remain strictly **engine-only**
(`-Dbuild-game=false -Dbuild-rerelease-game=false`). On Linux, Steam Deck, and
macOS, supply a matching native `.so` / `.dylib` game library alongside your
legitimate retail assets:

- **Auto-discovered library roots**: `GameDll_Load()` checks `homedir`,
  `+set sys_gamelibpath <dirs>`, `FNTECH2_GAMELIB_DIR` (`:`-separated on POSIX,
  `;`-separated on Windows), `libdir`, the executable directory (plus
  `<exe_dir>/modules/` and macOS `.app` `../Frameworks`, `../PlugIns`,
  `../Resources`, `../Resources/modules`), `basedir`, user module directories
  (`$XDG_DATA_HOME/fntech2/modules`, `~/.local/share/fntech2/modules`,
  `~/Library/Application Support/fnTech2/modules`,
  `%LOCALAPPDATA%\fnTech2\modules`, `$XDG_DATA_DIRS/fntech2`), Flatpak
  `/app/lib/fntech2`, `/usr/local/lib/fntech2`, `/usr/lib/fntech2`,
  `/opt/homebrew/lib/fntech2`, and — for classic `q2`
  (`FNTECH2_MODULE_ABI_CLASSIC_V3`) only — distribution Yamagi Quake II
  directories (`/app/lib/yamagi-quake2`, `/usr/lib/<multiarch>/yamagi-quake2`,
  `/usr/lib/yamagi-quake2`, `/usr/lib64/yamagi-quake2`,
  `/opt/homebrew/lib/yamagi-quake2`).
- **Readable `0644` permissions & suffixless fallback**: fnTech2 checks `R_OK`
  (not `X_OK`) on POSIX and supports both arch-tagged names (`gamex86_64.so`,
  `gameaarch64.so`, `game_x86_64.so`, `game_arm64.dylib`) and Yamagi/macOS
  suffixless `game.so`/`game.dylib` with ELF/Mach-O architecture validation
  before `dlopen`.
- **Building optional companion libraries locally**:
  - One-command helper (stages into `~/.local/share/fntech2/modules/baseq2/`):
    `python3 scripts/build_companion_games.py --all` (or `--classic` / `--rerelease`)
  - Classic Q2 (`q2`): `meson configure <builddir> -Dbuild-game=true && meson compile -C <builddir>`
  - Quake II Rerelease (`q2re`): `git submodule update --init subprojects/rerelease-game`, then `meson configure <builddir> -Dbuild-rerelease-game=true && meson compile -C <builddir>`

See [`docs/PLATFORMS.md`](docs/PLATFORMS.md) for the full Tier 1 / Tier 2
platform support matrix, Steam Deck / Gamescope notes, and Linux ARM64
cross-compilation instructions (`.ci/aarch64-linux-gnu.txt`).

## Quick start on macOS (Apple Silicon)

Install Xcode Command Line Tools and Homebrew dependencies (`ninja`,
`pkg-config`, `openal-soft`, `libpng`, `jpeg-turbo`, `curl`, `molten-vk`,
`vulkan-headers`, `spirv-tools`, `meson>=1.10`):

```sh
PKG_CONFIG_PATH="/opt/homebrew/opt/openal-soft/lib/pkgconfig:/opt/homebrew/opt/curl/lib/pkgconfig:/opt/homebrew/lib/pkgconfig" \
  meson setup meson/build/macos-arm64 --buildtype=debugoptimized \
  --force-fallback-for=ffmpeg,sdl3,recastnavigation,imgui \
  -Dlauncher=enabled -Dsdl3=enabled -Dwayland=disabled -Dx11=disabled
meson compile -C meson/build/macos-arm64
meson test -C meson/build/macos-arm64
```

Package a `.app` bundle with `./packaging/macos/build-app-bundle.sh`.

## Release packaging & engine-only audit

Use [`scripts/package_release.py`](scripts/package_release.py) to bundle and
audit release archives (including the unified Windows x64 + x86 package and
`SHA256SUMS.txt`):

```sh
python scripts/package_release.py unified-windows \
  --win64-dir meson/build/win64-dev \
  --win32-dir meson/build/win32-dev \
  --output dist/fntech2-0.1.0-windows-unified.zip \
  --checksums dist/SHA256SUMS.txt
```

## Quick start on Windows (Visual Studio)

Install Visual Studio 2022 (`17.x`) or Visual Studio 2026 (`18.x`) with the
**Desktop development with C++** workload, Python 3, Meson (`>= 1.10.0`), and
Ninja. Optionally install NASM if building SIMD-accelerated `libjpeg-turbo`.

From a matching **x64 Native Tools Command Prompt** (or **x86 Native Tools
Command Prompt** for `win32-dev`) at the repository root:

```bat
meson setup meson/build/win64-dev --buildtype=debugoptimized --wrap-mode=forcefallback
meson compile -C meson/build/win64-dev
meson test -C meson/build/win64-dev
```

> [!IMPORTANT]
> **Keep one MSVC toolset per build directory.** Visual Studio 2022 (`17.14`,
> MSVC `19.44`) and Visual Studio 2026 (`18.x`, MSVC `19.50`) cannot be mixed in
> the same Meson build directory: linking objects compiled with a newer MSVC STL
> (for example `libfntech2_bot.a` emitting `__std_unique_4` under MSVC `19.50`)
> against an older Visual Studio `msvcprt.lib` fails with `LNK2019`. fnTech2
> enforces a compile-time and link-time `_MSC_VER` guard (`msvc_toolset_guard.h`)
> to reject mismatched shells immediately. Always compile with the same Visual
> Studio prompt that configured the directory, run `meson setup --wipe <builddir>`
> when switching Visual Studio versions, or use `.vscode/build-release.ps1`
> (which defaults to the latest stable Visual Studio for fresh directories,
> automatically matches an existing directory's configured toolset in `-Toolset auto`
> mode, and performs a clean `--wipe` when switching `-Toolset`).

Run the Python source and documentation contract suite:

```bat
python -m pytest
```

If `subprojects/` dependencies are not yet downloaded locally, Meson fetches
them through the wrap files under `subprojects/*.wrap` during `meson setup`.
For a minimal dedicated-server or offline build when optional client
dependencies are unavailable, you can disable individual features (for example
`-Davcodec=disabled -Dlibcurl=disabled`).

## Quick start on Linux

Install Meson (`>= 1.10.0`), Ninja, a C11 compiler (`gcc` or `clang`), Python
3, and development libraries:

```sh
sudo apt-get install meson ninja-build gcc libc6-dev libsdl3-dev \
  libopenal-dev libpipewire-0.3-dev libpulse-dev libasound2-dev \
  libpng-dev libjpeg-dev zlib1g-dev libfreetype-dev \
  mesa-common-dev libcurl4-gnutls-dev libx11-dev libxi-dev libwayland-dev \
  wayland-protocols libdecor-0-dev libavcodec-dev libavformat-dev \
  libavutil-dev libswresample-dev libswscale-dev
```

Configure, compile, and test:

```sh
meson setup meson/build/linux-dev
meson compile -C meson/build/linux-dev
meson test -C meson/build/linux-dev
python3 -m pytest
```

## Key Meson options

All inherited Q2PRO/q2repro options live in [`meson_options.txt`](meson_options.txt).
The fnTech2-specific options are:

| Option | Default | Effect |
| --- | --- | --- |
| `-Dbuild-client=true\|false` | `true` | Build the `fntech2` client executable. |
| `-Dbuild-server=true\|false` | `true` | Build the `fntech2.ded` dedicated server executable. |
| `-Dlauncher=auto\|enabled\|disabled` | `auto` | Build the native SDL3 + Dear ImGui `fntech2-launcher` executable (uses `subprojects/imgui.wrap` fallback). |
| `-Drmlui=auto\|enabled\|disabled` | `auto` | Build the modern client UI with RmlUi `6.3` and FreeType 2 (`USE_RMLUI`, `ui_backend modern`). The menu and console draw their shared cursor without external artwork. The build uses `subprojects/rmlui.wrap` and `subprojects/freetype2.wrap` as fallbacks. `fntech2.ded` never links these UI libraries. Disabling RmlUi keeps Gravity Bone's Classic Career menu available. Both menus read game artwork at runtime. |
| `-Dbuild-game=true\|false` | `false` | Opt-in build of the bundled classic reference `game<cpu>` shared library (`src/game/`). Off by default so builds stay engine-only. |
| `-Dbuild-rerelease-game=true\|false` | `false` | Opt-in build of the `subprojects/rerelease-game` submodule (requires `git submodule update --init subprojects/rerelease-game`). Off by default so builds stay engine-only. |
| `-Dunit-tests=true\|false` | `true` | Build and register Meson C/C++ unit tests (`aspect_tests`, `input_policy_tests`, `game_profile_tests`, `launcher_core_tests`, `kmq2_abi_tests`, `sin_compat_tests`, `q2_classic_compat_tests`, `zaero_juggernaut_compat_tests`, `skm_tests`, `kingpin_compat_tests`, `daikatana_compat_tests`, `q1_compat_tests`, `q1_lightgrid_ref_tests`, `heretic2_compat_tests`, `anachronox_compat_tests`, `ufoai_compat_tests`, `sof_compat_tests`, `hexen2_compat_tests`, `sdl3_tests`, `renderer_tests`, `enhanced_effects_tests`, `jobs_tests`, `perf_loading_tests`, `bot_core_tests`, `bot_nav_tests`, `bot_combat_tests`, `online_provider_tests`, `presets_tests`, `audio_hotplug_tests`, `gamepad_motion_tests`, `core_features_tests`, `rmlui_core_tests`) plus `rmlui_bench` when `-Drmlui` is enabled. |
| `-Dbase-game=baseq2` | `baseq2` | Default base game directory name. |
| `-Dsdl3=auto\|enabled\|disabled` | `auto` | SDL3 video, input, launcher, and audio backend. |
| `-Dopenal=auto\|enabled\|disabled` | `auto` | OpenAL spatial sound backend (with reverb support). |
| `-Davcodec=auto\|enabled\|disabled` | `auto` | FFmpeg decoding for `.cin`, `.roq` (Blendo cinematics), `.smk` (Heretic II Smacker cinematics), Ogg Theora cinematics, and Ogg Vorbis / MP3 music. |
| `-Dlibcurl=auto\|enabled\|disabled` | `auto` | Fast HTTP content downloads via libcurl. |
| `-Dmd3=true\|false` | `true` | MD3 model loading support (OpenGL and Vulkan). |
| `-Dmd5=true\|false` | `true` | MD5 (Quake II Rerelease) model loading support (OpenGL and Vulkan). |
| `-Dvulkan=auto\|enabled\|disabled` | `auto` | Compile in the selectable Vulkan renderer (`r_renderer vulkan`). Uses header-only Vulkan SDK detection (`VULKAN_SDK` or system `vulkan/vulkan.h`) and dynamic runtime loading (`vulkan-1.dll` / `libvulkan.so.1` / `libvulkan.1.dylib`), so both Windows x64 (`win64-dev`) and Windows x86 (`win32-dev`) builds include Vulkan without statically linking `vulkan-1.lib`. |

## Regenerating Vulkan SPIR-V shaders

Pre-compiled SPIR-V bytecode headers (`src/rend_vk/vk_*_spv.h`) are checked into
the repository so normal builds only require Vulkan C headers and do not need
`glslangValidator` or `spirv-val` at build time. The shallow-water and subsurface
flow solvers run on the CPU in the shared client. They require no GPU compute
extensions. When editing GLSL
sources under `src/rend_vk/shaders/` or the shared `src/renderer/liquid_*.glsl`
includes, use the Vulkan SDK tools to regenerate and verify embedded SPIR-V.

```sh
python scripts/gen_vk_shaders.py --write
python scripts/gen_vk_shaders.py --check
```

## Generating landing documentation

`README.md` and `.install/README.html` are generated from
`version/fntech2_version.h` and `docs/templates/`. After updating templates or
the version header, regenerate and verify them with:

```sh
python scripts/generate_docs.py
python -m pytest tests/generate_docs_tests.py tests/docs_links_tests.py
```

For upstream `q2repro` / `Q2PRO` legacy build notes (including MinGW
cross-compilation and system-wide Linux installs), see [`BUILDING.md`](BUILDING.md).
