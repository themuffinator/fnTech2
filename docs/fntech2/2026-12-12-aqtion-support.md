# 2026-12-12 — AQtion (Action Quake 2 Standalone) Support & Generalized Non-`baseq2` Base Game Architecture

## Scope

Added full immutable startup profile, engine, filesystem, launcher, and ABI
support for **AQtion** (`aqtion`, aliases `aq2`, `action`, `actionquake2`,
Steam App `1978800`), the standalone GPL-2.0-or-later release of *Action Quake
2* built on `actionquake/q2pro` and `actionquake/aq2-tng`.

In parallel, generalized all remaining hardcoded `BASEGAME` / `"baseq2"`
engine paths through `FS_BaseGame()` and `FS_ServerGameDir()` so non-`baseq2`
id Tech 2 titles (starting with `aqtion`'s `action/` base directory) work as
first-class standalone profiles without requiring a `baseq2/` directory.

- **Base commit**: `7e91e1249f412b70900736022381b0bc41b66a88` (`q2proto`
  submodule clean at `17cdce41baa1032dee9e79cfe2f110a90f7b13e8`).
- **Host / toolchain**: Windows 11, Visual Studio 18 Insiders (MSVC
  `19.50.35724`, Meson + Ninja), Intel Iris Xe (OpenGL) / NVIDIA RTX 4060,
  OpenAL Soft WASAPI.
- **Stable build executables**:
  - Windows x64 (`win64-dev`): `meson/build/win64-dev/fntech2.exe`,
    `meson/build/win64-dev/fntech2.ded.exe`,
    `meson/build/win64-dev/fntech2-launcher.exe`
  - Windows x86 (`win32-dev`, `-Dwerror=true`):
    `meson/build/win32-dev/fntech2.exe`, `meson/build/win32-dev/fntech2.ded.exe`,
    `meson/build/win32-dev/fntech2-launcher.exe`
- **Permitted GPL compatibility inputs**:
  - `E:\_SOURCE\_CODE\aq2-tng` (GPL-2.0-or-later Action Quake 2: The Next
    Generation `v2.81` source and `action/` assets including `aq2rtx.pkz`,
    `config/action.ini`, `models/`, `pics/`, `players/`, `sound/`, `tng/`).
  - Compiled real 64-bit `gamex86_64.dll` (`473,600 B`) and 32-bit
    `gamex86.dll` (`407,552 B`) directly from `aq2-tng` into a disposable
    standalone `.tmp/rt-aqtion-fixture/action/` fixture (no `baseq2/` folder).

## Implemented architecture and compatibility fixes

1. **Profile catalog, deterministic `action/` probing & ABI policies
   (`inc/common/game_profile.h`, `src/common/game_profile.cpp`,
   `src/common/game_profile_engine.c`)**:
   - Registered `FNTECH2_TITLE_AQTION` and `FNTECH2_PROFILE_AQTION` (`key =
     "aqtion"`, `base_game = "action"`, `config_file = "fntech2_aqtion.cfg"`,
     `server_config_file = "fntech2_aqtion_server.cfg"`, Steam App `1978800`,
     `steam_install_dir = "AQtion"`, `module_abi = FNTECH2_MODULE_ABI_AQTION`,
     `archive_flags = PAK | PKZ`, `preferred_protocol = 36`, protocols
     `26`–`37` / `3434`–`3436`, strict isolation from `q2re` `1038`/`2022`/`2023`,
     `q2-test` `25`, and `tfol` `57`).
   - Added `ClassifyAqtionDir()` probing loose AQtion/AQ2-TNG markers
     (`action.ini`, `config/action.ini`, `aqtion.cfg`, `action.cfg`,
     `prules.ini`, `aq2rtx.pkz`, `players/actionmale/`, `models/weapons/v_mp5/`
     or `v_mk23/`) and `.pak`/`.pkz` archive markers strictly when `baseq2/`
     does not yield a recognized installation — preserving unambiguous `q2`
     detection when classic Quake II has an `action/` mod subfolder.
   - Advertised cross-platform native module support (`gamex86_64.dll`,
     `gamex64.dll`, `gamex86.dll`, `gamex86_64.so`, `gamei386.so`,
     `gamex86_64.dylib`, `gamearm64.dylib`).
2. **Generalized non-`baseq2` filesystem, module discovery, `mapdb`, and client/server defaults**:
   - Added `FS_BaseGame()` and `FS_ServerGameDir()` in
     `inc/common/files.h` / `src/common/files.c` and removed remaining hardcoded
     `BASEGAME` / `"baseq2"` assumptions across `files.c`, `http.c`,
     `ui/servers.c`, `refresh/images.c`, `server/main.c`, `server/bot_bridge.c`,
     and `client/parse.c` (preventing redundant `FS_Restart` when joining a
     standalone AQtion server advertising `gamedir = action`).
   - Extended `src/common/gamedll.c` to search AQtion multi-platform subfolders
     (`action/win64/`, `action/win32/`, `action/linux/`, `action/macos/`) after
     `action/` directly, with full architecture mismatch diagnostics.
   - Added `MapDB_PopulateAqtionFallback()` in `src/common/mapdb.c` scanning
     installed `maps/*.bsp` dynamically for the map browser.
   - Defaulted `sv_fps` to stock `10 Hz` for `aqtion` in `src/server/main.c`
     (while honoring explicit `+set sv_fps` via `GMF_VARIABLE_FPS`), added
     optional crosshair and missing-`colormap.pcx` fallback protection in
     `screen.c` and `images.c`, and enabled classic saves in `save.c`.
   - Added a `longjmp`-safe scoped `basedir` working-directory guard in
     `src/server/game3_proxy/game3_proxy.c` (`Init`, `SpawnEntities`,
     `ClientCommand`, `ServerCommand`, plus unwind in `wrap_error`) so
     `aq2-tng`'s stdio `fopen("action/action.ini", "r")` succeeds even when
     fnTech2 is launched from an external engine directory.
3. **Launcher & unit tests (`src/launcher/launcher_catalog.cpp`,
   `src/launcher/launcher_icons.cpp`, `tests/game_profile_tests.cpp`,
   `tests/launcher_core_tests.cpp`)**:
   - Added tactical crosshair scope emblem for `aqtion`, `action/<platform>/`
     native module detection, and `"Action Quake 2 (action)"` mod display name.
   - Expanded `game_profile_tests` (`7` profiles, `5` titles, standalone `.pak`
     and loose `action/` probing, classic Q2+`action/` non-collision, corrupt
     `action/pak0.pak` rejection, module/archive/protocol rules) and
     `launcher_core_tests`.

## Verification evidence

- **Automated tests**:
  - `win32-dev` (`-Dwerror=true`): `12 / 12` Meson C/C++ suites PASS.
  - `win64-dev`: `12 / 12` Meson C/C++ suites PASS.
  - `pytest tests/`: all Python contract, doc-link, doc-generation, and source
    tests PASS.
- **Live runtime & protocol probes** (all against standalone `.tmp/rt-aqtion-fixture/`
  with zero `baseq2/` folder, isolated `.tmp/` home directories, `+set vid_fullscreen 0 +set in_enable 0 +set in_nograb 1`, and engine `screenshotpng` captures):

| Probe | Build / Arch | Native Module | Outcome (observed) |
| --- | --- | --- | --- |
| Win64 dedicated (`com_gameProfile auto`, `teamplay 1`, `q2dm1`) | `win64-dev` (x64) | `action/gamex86_64.dll` (64-bit `aq2-tng`) | **PASS** (`RC=0`) — auto-detected `aqtion`, read `action/action.ini`, advertised `actionversion TNG 2.81`, `gamedir action`, `protocol 36`. |
| Win64 `action/win64/` platform subfolder load | `win64-dev` (x64) | `action/win64/gamex86_64.dll` | **PASS** (`RC=0`) — loaded from `action/win64/gamex86_64.dll` and spawned `q2dm1`. |
| Win32 dedicated (`com_gameProfile auto`, `q2dm1`) | `win32-dev` (x86) | `action/gamex86.dll` (32-bit `aq2-tng`) | **PASS** (`RC=0`) — auto-detected `aqtion`, loaded `gamex86.dll`, spawned `q2dm1`. |
| Win64 OpenGL client (`base1` DM + `aq2rtx.pkz` MD3 weapon + HUD) | `win64-dev` (x64) | `action/gamex86_64.dll` | **PASS** (`RC=0`) — rendered `base1`, MD3 viewmodel, AQ2 HUD, `MK23 Pistol set for semi-automatic action` (`aqtion_x64_gl_base1_dm.png`), OpenAL Soft active. |
| Win32 OpenGL client (`q2dm1` `teamplay 1` + Team Selection Menu) | `win32-dev` (x86) | `action/gamex86.dll` | **PASS** (`RC=0`) — rendered clean AQ2-TNG v2.81 Team Selection Menu (`Casa Nostra`, `S.W.A.T.`, `aqtion_gl_teammenu_clean.png`) and joined team cleanly. |
| Live Win64 dedicated (`UDP 27996`) ↔ Win64 client (Protocol `36`) | `win64-dev` (x64) | `action/gamex86_64.dll` | **PASS** (`RC=0`) — connected over Q2PRO Protocol `36` with zero redundant `FS_Restart`, exchanged live chat `AQtionX64: AQtion_proto36_x64_ok` (`aqtion_x64_mp_dm.png`), toggled MK23 fire mode, disconnected cleanly. |
| Non-regression (`q2` Win32 + `q2re` Win64 dedicated) | `win32-dev` / `win64-dev` | retail `gamex86.dll` / `game_x64.dll` | **PASS** (`RC=0`) — `auto` selected `q2` (`baseq2`) and `q2re` (`baseq2`) cleanly. |

## Honest limitations and open items

- **Official Steam AQtion (`Steam App 1978800`) asset pack & live public server
  interop**: Steam AQtion was not installed locally on this host; runtime
  evidence uses real GPL `aq2-tng` `gamex86_64.dll`/`gamex86.dll` and `action/`
  assets paired with `q2Clean` BSP maps. Live verification against a
  user-supplied Steam AQtion installation (including custom `ghud` extensions
  and public AQtion servers) remains open.
- **Vulkan live rendering verification**: In-progress working-tree `PERF-07`
  Vulkan shader/cluster changes present concurrently in the workspace caused
  Vulkan frames to time out across both `q2re` and `aqtion`; AQtion Vulkan
  visual verification remains open once that unrelated renderer work completes.
