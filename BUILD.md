# Build Guide

fnTech2 builds one unified id Tech 2 engine distribution using **Meson** and
**Ninja**. A standard engine-only build produces:

- the shared client executable: `fntech2` (`fntech2.exe` on Windows);
- the dedicated server executable: `fntech2.ded` (`fntech2.ded.exe` on
  Windows);
- the native SDL3 + Dear ImGui launcher: `fntech2-launcher`
  (`fntech2-launcher.exe` on Windows, controlled by `-Dlauncher`); and
- the Meson C/C++ unit test binaries (run via `meson test`).

Every build includes all ten registered game profiles (`q1`, `q2`, `q2-demo`,
`q2-test`, `q2re`, `gravitybone`, `tfol`, `aqtion`, `dday`, `paintball2`). A
successful build
proves that the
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

Native Quake II game libraries must match the engine's CPU architecture:

- **Windows x64 (`win64-dev`)** — matches retail Quake 1 (`progs.dat` QuakeC
  VM), retail Quake II Rerelease (`game_x64.dll`), 64-bit Thirty Flights of
  Loving (`kmq2gamex64.dll`), 64-bit AQtion / D-Day, and 64-bit source-port
  mods.
- **Windows x86 (`win32-dev`)** — matches retail Quake 1 (`progs.dat` QuakeC
  VM), original retail Quake II (`3.05`–`3.20`), mission packs (`xatrix`,
  `rogue`, `ctf`), official Q2 demos, pre-release `q2test` (`gamex86.dll`),
  Gravity Bone (`kmq2gamex86.dll`), 32-bit Thirty Flights of Loving
  (`kmq2gamex86.dll`), 32-bit AQtion / D-Day, and Digital Paint: Paintball 2
  Build 48 (`pball/gamex86.dll`).
- **Linux (`x86_64` / `i686`)** — dedicated server, launcher, and native client
  targets for matching Linux game libraries (including 64-bit `kmq2gamex64.so`).

Because retail classic Q2 modules are 32-bit and retail Q2RE modules are
64-bit, fnTech2 explicitly documents which build architecture loads which
retail modules rather than hiding the boundary.

## Quick start on Windows (Visual Studio 2022)

Install Visual Studio 2022 with the **Desktop development with C++** workload,
Python 3, Meson (`>= 1.10.0`), and Ninja. Optionally install NASM if building
SIMD-accelerated `libjpeg-turbo`.

From an **x64 Native Tools Command Prompt for VS 2022** (or **x86 Native Tools
Command Prompt** for `win32-dev`) at the repository root:

```bat
meson setup meson/build/win64-dev --buildtype=debugoptimized --wrap-mode=forcefallback
meson compile -C meson/build/win64-dev
meson test -C meson/build/win64-dev
```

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
  libopenal-dev libpng-dev libjpeg-dev zlib1g-dev mesa-common-dev \
  libcurl4-gnutls-dev libx11-dev libxi-dev libwayland-dev \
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
| `-Drmlui=auto\|enabled\|disabled` | `auto` | Compile in the optional RmlUi `6.3` + FreeType 2 modern client UI (`ui_backend modern`, `USE_RMLUI`, client-only, never linked into `fntech2.ded`; uses `subprojects/rmlui.wrap` and `subprojects/freetype2.wrap` fallbacks). |
| `-Dbuild-game=true\|false` | `false` | Opt-in build of the bundled classic reference `game<cpu>` shared library (`src/game/`). Off by default so builds stay engine-only. |
| `-Dbuild-rerelease-game=true\|false` | `false` | Opt-in build of the `subprojects/rerelease-game` submodule (requires `git submodule update --init subprojects/rerelease-game`). Off by default so builds stay engine-only. |
| `-Dunit-tests=true\|false` | `true` | Build and register Meson C/C++ unit tests (`game_profile_tests`, `q1_compat_tests`, `q2_classic_compat_tests`, `kmq2_abi_tests`, `skm_tests`, `input_policy_tests`, `presets_tests`, `rmlui_core_tests`, `aspect_tests`, `sdl3_tests`, `renderer_tests`, `launcher_core_tests`, `bot_*_tests`, etc.) plus the standalone `rmlui_bench` microbenchmark when `-Drmlui` is enabled. |
| `-Dbase-game=baseq2` | `baseq2` | Default base game directory name. |
| `-Dsdl3=auto\|enabled\|disabled` | `auto` | SDL3 video, input, launcher, and audio backend. |
| `-Dopenal=auto\|enabled\|disabled` | `auto` | OpenAL spatial sound backend (with reverb support). |
| `-Davcodec=auto\|enabled\|disabled` | `auto` | FFmpeg decoding for `.cin`, `.roq` (Blendo cinematics), Ogg Theora cinematics, and Ogg Vorbis music. |
| `-Dlibcurl=auto\|enabled\|disabled` | `auto` | Fast HTTP content downloads via libcurl. |
| `-Dmd3=true\|false` | `true` | MD3 model loading support (OpenGL and Vulkan). |
| `-Dmd5=true\|false` | `true` | MD5 (Quake II Rerelease) model loading support (OpenGL and Vulkan). |
| `-Dvulkan=auto\|enabled\|disabled` | `auto` | Compile in the selectable Vulkan renderer (`r_renderer vulkan`). Uses header-only Vulkan SDK detection (`VULKAN_SDK` or system `vulkan/vulkan.h`) and dynamic runtime loading (`vulkan-1.dll` / `libvulkan.so.1` / `libvulkan.1.dylib`), so both Windows x64 (`win64-dev`) and Windows x86 (`win32-dev`) builds include Vulkan without statically linking `vulkan-1.lib`. |

## Regenerating Vulkan SPIR-V shaders

Pre-compiled SPIR-V bytecode headers (`src/rend_vk/vk_*_spv.h`) are checked into
the repository so normal builds only require Vulkan C headers and do not need
`glslangValidator` or `spirv-val` at build time. When editing GLSL sources under
`src/rend_vk/shaders/`, regenerate and verify the embedded SPIR-V headers with
the Vulkan SDK shader tools installed:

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
