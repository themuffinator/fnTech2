# Platform Support Tiers & Native Module Matrix

fnTech2 is engineered to run across desktop, handheld, and ARM64 systems while
keeping every distribution **strictly engine-only** (never redistributing retail
game data or proprietary runtimes). This document defines the platform support
tiers, graphics/audio backends, native vs. companion game-module boundaries, and
Steam Deck / macOS / ARM64 guidance.

## Support tiers

| Tier | Platform | CPU / ABI | Graphics Backends | Window / Input Backends | Native Game Modules | Status |
| --- | --- | --- | --- | --- | --- | --- |
| **Tier 1 (1.0)** | **Windows x64** | `x86_64` (`win64`) | OpenGL 3.2+ / ES 3.0, Vulkan 1.0+ | Win32, SDL3 | Retail `q2re` (`game_x64.dll`), 64-bit `tfol`/`aqtion`/`dday`/`kmq2`, plus all 8 architecture-neutral profiles | Active 1.0 platform (`msvc` x64, `mingw` x86_64) |
| **Tier 1 (1.0)** | **Windows x86** | `i686` (`win32`, `/LARGEADDRESSAWARE`) | OpenGL 3.2+ / ES 3.0, Vulkan 1.0+ | Win32, SDL3 | All 32-bit Windows retail modules (`q2`, `xatrix`, `rogue`, `ctf`, `q2-demo`, `q2-test`, `gravitybone`, `paintball2`, `kingpin`, `sin`, `heretic2`, `ufoai`), plus all 8 architecture-neutral profiles | Active 1.0 platform (`msvc` x86, `mingw` i686) |
| **Tier 1 (1.0)** | **Linux x64** | `x86_64` | OpenGL 3.2+ / ES 3.0, Vulkan 1.0+ | SDL3, native Wayland, native X11 | Native 64-bit `.so` companion libraries (`q2` via `build-game` or `yamagi-quake2`, `q2re` via `subprojects/rerelease-game`), plus all 8 architecture-neutral profiles | Active 1.0 platform (GCC + Clang `-Dwerror=true`) |
| **Tier 2** | **Steam Deck (SteamOS)** | `x86_64` | OpenGL, Mesa RADV Vulkan | Wayland / Gamescope, SDL3 gamepad + gyro | Same as Linux x64; auto-detects Gamescope, internal Steam library, and `/run/media/mmcblk0p1` / `/run/media/deck/*` microSD libraries | Supported in source; physical Steam Deck hardware verification tracked in `PLAT-02` |
| **Tier 2** | **Linux ARM64** | `aarch64` | OpenGL / ES 3.0, Vulkan 1.0+ | SDL3, Wayland, X11 | Native `aarch64` `.so` companion libraries (`gameaarch64.so`, `game_arm64.so`, `game.so`) + all 8 architecture-neutral profiles | CI + `aarch64-linux-gnu` cross-compile & `qemu-aarch64` verified; physical ARM64 hardware verification tracked in `PLAT-02` |
| **Tier 2** | **macOS Apple Silicon** | `arm64` | OpenGL (Core), Vulkan via MoltenVK (`VK_KHR_portability_enumeration` / `VK_KHR_portability_subset`) | SDL3 (Cocoa) | Native `arm64`/Universal `.dylib` companion libraries (`game_arm64.dylib`, `game.dylib`) + all 8 architecture-neutral profiles | CI + `.app` bundle layout verified; physical Apple Silicon hardware verification tracked in `PLAT-02` |

> [!NOTE]
> **Architecture-neutral profiles** (`q1`, `q1re`, `qw`, `hexen2`, `hw`,
> `daikatana`, `anachronox`, `sof`) execute via fnTech2's 64-bit-safe bytecode
> VMs or clean-room built-in runtimes and play identically across every Tier 1
> and Tier 2 platform without platform-specific native game DLLs.

## Native POSIX companion game libraries (Linux, Steam Deck & macOS)

Retail classic Quake II (`q2`) and Quake II Rerelease (`q2re`) ship Windows
`.dll` game modules that cannot be loaded natively by a Linux or macOS binary.
To play `q2` or `q2re` natively on POSIX systems while keeping core fnTech2
packages strictly engine-only:

1. **Build opt-in GPL companion libraries locally** using the helper script:
   ```sh
   # Initialize the optional rerelease-game submodule if building q2re
   git submodule update --init subprojects/rerelease-game

   # Build both classic q2 (gamex86_64.so / gameaarch64.so) and q2re (game_x86_64.so / game_arm64.so)
   python3 scripts/build_companion_games.py --all
   ```
   By default this stages readable (`0644`) native libraries under:
   - **Linux / Steam Deck:** `$XDG_DATA_HOME/fntech2/modules/baseq2/` (or `~/.local/share/fntech2/modules/baseq2/`)
   - **macOS:** `~/Library/Application Support/fnTech2/modules/baseq2/`
   - **Windows:** `%LOCALAPPDATA%\fnTech2\modules\baseq2\`
2. **Or install a distro classic module** (for classic `q2` only): packages such
   as Debian/Ubuntu/Arch `yamagi-quake2` place ABI-v3 `game.so` libraries under
   `/usr/lib/<multiarch>/yamagi-quake2/` or `/usr/lib/yamagi-quake2/`. fnTech2
   restricts `yamagi-quake2` discovery strictly to classic `q2`
   (`FNTECH2_MODULE_ABI_CLASSIC_V3`) so cross-profile ABI collisions never occur.

### Auto-discovered module search roots

Both the engine (`GameDll_Load()`) and `fntech2-launcher` (Companion GPL
Manager) search in deterministic priority order:

1. Active `homedir` (`+set homedir <path>`)
2. Explicit `+set sys_gamelibpath <dir1:dir2>` (`;` separated on Windows)
3. Environment variable `FNTECH2_GAMELIB_DIR` (`:` separated on POSIX, `;` on Windows)
4. Configured `libdir` and executable directory (`<exe_dir>`, `<exe_dir>/modules/`, plus macOS `.app` `../Frameworks`, `../PlugIns`, `../Resources/modules`)
5. Game `basedir`
6. User XDG / OS data directories (`$XDG_DATA_HOME/fntech2/modules`, `~/.local/share/fntech2/modules`, `~/Library/Application Support/fnTech2/modules`, `%LOCALAPPDATA%\fnTech2\modules`, `$XDG_DATA_DIRS/fntech2`)
7. Flatpak and system library roots (`/app/lib/fntech2`, `/opt/homebrew/lib/fntech2`, `/usr/local/lib/fntech2`, `/usr/lib/<multiarch>/fntech2`, `/usr/lib/fntech2`, `/usr/lib64/fntech2`, plus classic-only `yamagi-quake2` roots)

## Linux display & renderer selection

Linux builds ship all three video drivers (`sdl`, `wayland`, `x11`) and both
renderers (`opengl`, `vulkan`) in the same executable:

- Switch renderer with `+set r_renderer opengl` or `+set r_renderer vulkan`.
- Switch window driver with `+set vid_driver sdl`, `+set vid_driver wayland`,
  or `+set vid_driver x11`.
- Dynamic Vulkan loading (`libvulkan.so.1` / `libvulkan.1.dylib` / `vulkan-1.dll`)
  never hard-links the loader, so systems without Vulkan drivers fall back
  cleanly to OpenGL.
- Software/headless testing supports Mesa `llvmpipe` (OpenGL), Mesa `lavapipe`
  (Vulkan), `SDL_VIDEODRIVER=dummy`, and `+set com_headless 2`.

## Steam Deck (SteamOS / Gamescope) notes

- fnTech2 detects Steam Deck / SteamOS Gaming Mode automatically via
  `SteamDeck=1`, `STEAM_GAMEPADUI=1`, `GAMESCOPE_WAYLAND_DISPLAY`,
  `GAMESCOPE_XWAYLAND_DISPLAY`, and Linux DMI `product_name`/`board_name`
  (`Jupiter` / `Galileo` / `Steam Deck`).
- In SteamOS Gaming Mode, desktop file-manager shell commands (`open*Folder`)
  fail closed safely instead of spawning a desktop window behind Gamescope.
- The launcher automatically scans internal Steam libraries
  (`~/.local/share/Steam`), Flatpak Steam, Heroic, Lutris, and SteamOS microSD
  mounts (`/run/media/mmcblk0p1`, `/run/media/deck/*`).
- Gamepad controls, radial weapon wheel, gyro/Flick Stick, and the built-in
  RmlUi on-screen keyboard (`ui_onScreenKeyboard`) operate natively through
  SDL3 without requiring external input wrappers.

## macOS (Apple Silicon) & Linux ARM64 notes

- **macOS (`arm64`)**: Build with Homebrew dependencies (`openal-soft`,
  `libpng`, `jpeg-turbo`, `curl`, `molten-vk`, `vulkan-headers`, `spirv-tools`)
  as documented in [BUILD.md](../BUILD.md), and package with
  `./packaging/macos/build-app-bundle.sh`. fnTech2 probes Mach-O 32-bit,
  64-bit, and Universal Fat binaries cleanly and enables
  `VK_KHR_portability_enumeration` + `VK_KHR_portability_subset` automatically
  for MoltenVK.
- **Linux ARM64 (`aarch64`)**: Native builds use the standard Linux Meson
  configuration; cross-compilation from x86_64 Linux uses
  [`.ci/aarch64-linux-gnu.txt`](../.ci/aarch64-linux-gnu.txt) with
  `aarch64-linux-gnu-gcc` / `g++` and optional `qemu-aarch64` test execution.
