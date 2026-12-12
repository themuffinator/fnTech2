# 2026-12-12 — Quake II De Facto Ecosystem, Multi-Arch Launcher, Cross-Platform & Turnkey Distribution (`UXLN-03`, `Q2CL-02`, `Q2MP-01`, `PLAT-02`, `REL-02`)

## Scope

Implemented and verified the five Quake II ecosystem, multiplayer, launcher,
cross-platform, and distribution roadmap gates on branch `feat/q2-defacto-gates`
(branched from `main` commit `d2145af87ae470124562a2bb601aff1e24b3d0f2`):

1. **`UXLN-03` (Closed)** — Unified multi-architecture `fntech2-launcher`
   dispatch (`win64` + `win32`), inline per-install Mod / Map / Skill pickers
   on launcher cards, and 10-profile discovery & documentation sync.
2. **`Q2CL-02` (Partial)** — Safe in-game mod/map switching (`mod_switch`),
   profile-scoped mod/map discovery (`FS_ValidateModDirectory`, `FS_ListMods`),
   in-game **Mods & Expansions** and **Map Browser** menus, Vulkan soft-restart
   media teardown, and OpenGL/Vulkan classic mod & HD asset pack qualification.
3. **`Q2MP-01` (Partial)** — Modernized multi-master/filtered Server Browser
   (favorites, recent servers, LAN/direct connect, live filters, badges),
   honest `r1ch.net` anticheat guidance (`cl_anticheat_allow_unverified`),
   interactive `.dm2`/MVD playback controls (`demo_pause`, `demo_step`,
   `demo_speed`, `demo_rewind`, `demo_ff`, `CL_DemoSeekPercent`), interactive
   `scr_demobar` HUD scrubber, and upgraded Demo Browser with live search.
4. **`PLAT-02` (Partial)** — Native POSIX 64-bit game-module auto-discovery
   (`R_OK` `0644` check, `sys_gamelibpath`, `FNTECH2_GAMELIB_DIR`, XDG / macOS
   bundle / multiarch / `yamagi-quake2` roots, ARM64 + suffixless
   `game.so`/`game.dylib`), Mach-O 32/64/Universal Fat probing, Steam Deck
   detection & Steam roots, macOS Apple Silicon + MoltenVK Vulkan 1.0 fixes,
   and Linux ARM64 / macOS ARM64 CI targets.
5. **`REL-02` (Partial)** — Audited engine-only release bundler
   (`scripts/package_release.py` producing Unified Windows x64+x86 ZIP, single
   platform archives, `SHA256SUMS.txt`, and strict zero-retail-asset auditing),
   packaging recipes (`packaging/`: Flatpak, AppImage, Arch AUR, Winget, Scoop,
   macOS `.app`, Homebrew cask), `.github/workflows/release.yml` (ordinary
   draft releases, never prereleases), and `docs/MIGRATION.md`.

## Implemented architecture and changes

### 1. Unified multi-arch launcher & per-install pickers (`UXLN-03`)
- `src/launcher/launcher_launch.{hpp,cpp}`: scans sibling `win64/`, `win32/`,
  `x64/`, `x86/`, and colocated executables, probes exact PE/ELF/Mach-O target
  architecture via `Com_ProbeBinaryArchitecture`, and automatically selects the
  matching `fntech2` / `fntech2.ded` binary for each installation and selected
  mod (`x64` for `q2re`, `x86` for retail classic `q2`/`q2-demo`/`q2-test`,
  architecture-independent `QuakeC` for `q1`).
- `src/launcher/launcher_catalog.{hpp,cpp}`, `launcher_settings.{hpp,cpp}`,
  `launcher_discovery.cpp`, `launcher_app.{hpp,cpp}`: adds per-install mod,
  map (loose BSP + `.pak` + `.pkz`, mod maps sorted ahead of base maps), and
  skill persistence plus inline card pickers, fixed expanded-card scroll target
  height (`RowHeightFor(inst, !Playable(inst))`), and 10-profile discovery &
  documentation alignment (`docs/LAUNCHER.md`).

### 2. Community mods, safe in-game switching & HD asset packs (`Q2CL-02`)
- `inc/common/files.h`, `src/common/files.c`, `src/common/mapdb.c`: adds
  `FS_ValidateModDirectory` (rejecting foreign profile directories such as
  `rerelease` or `id1` under classic `q2`), `FS_ListMods` / `FS_FreeMods` with
  module architecture probing (`.flags = 0` extension filtering in
  `fs_inspect_mod_root`), and `Loc_ReloadFile` inside `FS_Restart`.
- `src/client/main.c`: adds `CL_ModSwitch_f` (`mod_switch <mod> [map]`),
  copying command arguments locally before `FS_Restart` / config execution,
  stopping Ogg playback (`OGG_Stop`), unloading `cgame` (`CG_Unload`), and
  re-queuing optional map loads cleanly via `Cbuf_InsertText`.
- `src/rend_vk/vk_local.h`, `src/rend_vk/vk_main.c`: implements Vulkan soft
  restart (`media_shutdown` -> `VK_R_Shutdown(false)` / `VK_R_Init(false)` +
  `ShadowFrontend_Reset`) so live `mod_switch` tears down and reloads mod
  textures/models/world state cleanly under native Vulkan without leaking GPU
  handles or recreating the OS window.
- `src/client/ui/mods.c`, `src/client/ui/ui.{h,c}`, `src/client/ui/q2pro.menu`,
  `meson.build`: adds in-game **Mods & Expansions** (`M_Menu_Mods`) and **Map
  Browser** (`M_Menu_Maps`) menus with architecture/data badges and live
  substring/mod filtering.

### 3. Multiplayer browser, honest anticheat & demo scrubbing (`Q2MP-01`)
- `src/client/ui/servers.c`, `src/client/main.c`, `src/client/ui/q2pro.menu`:
  upgrades the Server Browser with configurable multi-master `ui_masters`,
  `masters://`, `recent://` (`CL_RecordRecentServer`), favorites, direct-connect
  (`ui_connect_addr`), live filters (search, non-empty, hide passworded,
  hide full, profile/mod), status badges (`*` favorite, `[PW]`), and local
  buffers avoiding `Info_ValueForKey` rotating-buffer clobbering.
- `src/client/main.c`: surfaces clear, honest guidance and an opt-in
  `cl_anticheat_allow_unverified` gate when encountering servers expecting
  legacy `r1ch.net` anticheat, without spoofing or bypassing server checks.
- `src/client/demo.c`, `src/client/screen.c`, `src/client/keys.c`,
  `src/client/ui/demos.c`, `inc/client/client.h`: adds `demo_pause`,
  `demo_step`, `demo_speed`, `demo_rewind`, `demo_ff`, `CL_DemoSeekPercent`
  (frame-0 snap, paused seek snap, `timescale` cleanup on exit), interactive
  clickable/draggable `scr_demobar` (`SCR_DemoBar_MouseMove` /
  `SCR_DemoBar_KeyEvent`), and Demo Browser `/` live search, `F5` refresh, and
  non-overlapping 3-zone status bar.

### 4. POSIX 64-bit game modules, Steam Deck, macOS & ARM64 (`PLAT-02`)
- `inc/system/system.h`, `src/unix/system.c`, `src/windows/system.c`: adds
  `Sys_GetExecutableDir`, `Sys_IsSteamDeck`, and hardened
  `Steam_GetInstallationPath` (covering `~/.local/share/Steam`, `~/.steam/steam`,
  Flatpak Steam, and `~/Library/Application Support/Steam`).
- `inc/common/common.h`, `src/common/common.c`, `src/common/gamedll.c`:
  switches POSIX shared-library existence checks from `X_OK` to `R_OK` (so
  distro-packaged `0644` `.so`/`.dylib` modules load cleanly), adds
  `sys_gamelibpath` and `FNTECH2_GAMELIB_DIR`, expands `CollectGameLibRoots`
  (executable dir, `LIBDIR`, XDG data dirs, macOS `.app/Contents/PlugIns`,
  multiarch `/usr/lib/<triplet>/fntech2`, `/usr/lib/yamagi-quake2`), and tries
  arch-suffixed + suffixless `game.so`/`game.dylib` names.
- `src/common/game_profile.cpp`, `tests/game_profile_tests.cpp`: adds Mach-O
  32-bit, 64-bit, and Universal Fat binary architecture probing (rejecting Java
  `.class` `0xCAFEBABE` collisions) plus ARM64 and suffixless POSIX module names.
- `src/rend_vk/qvk.c`, `src/rend_vk/vk_main.c`: adds macOS bundle and Homebrew
  MoltenVK loader search paths, enables `VK_KHR_get_physical_device_properties2`,
  `VK_KHR_multiview`, and `VK_KHR_maintenance2` cleanly, and expands extension
  arrays.
- `meson.build`, `src/unix/video/meson.build`, `.github/workflows/build.yml`,
  `BUILD.md`: auto-gates X11/Wayland on `darwin`, probes Homebrew Vulkan headers,
  adds `-fsigned-char`/`-fno-common` to C++, adds `linux-arm64`, `macos-arm64`,
  and Linux `launcher=enabled` CI coverage, and fixes pre-existing GCC 13
  `-Dwerror=true` warnings & `-lm` unit-test link dependencies uncovered on WSL2.

### 5. Audited engine-only packaging & migration (`REL-02`)
- `scripts/package_release.py`: builds unified Windows x64+x86 bundles
  (`win64/`, `win32/`, top-level `fntech2-launcher.exe`, `README.html`,
  `LICENSE`, `THIRD_PARTY_NOTICES.md`, flattening Meson `bin/fmt.dll`), single
  platform archives, `SHA256SUMS.txt`, PE architecture verification, and strict
  engine-only auditing rejecting any retail `.pak`/`.kpf`/`.bsp`/`.wad`, retail
  `gamex86.dll`/`game_x64.dll`, or proprietary runtime DLLs.
- `packaging/`: adds Flatpak manifest + desktop + metainfo
  (`io.github.themuffinator.fnTech2`), AppImage builder, Arch `PKGBUILD.in`,
  Winget manifest template, Scoop manifest template, macOS `.app` bundle
  builder, and Homebrew cask template.
- `.github/workflows/release.yml`: multi-platform release workflow producing
  audited artifacts and `SHA256SUMS.txt` into an **ordinary draft release**
  (`draft: true`, `prerelease: false`).
- `docs/MIGRATION.md`, `docs/GETTING_STARTED.md`, `docs/README.md`,
  `docs/fntech2/RELEASING.md`, `version/fntech2_version.h`,
  `docs/templates/README.md.in`, `docs/templates/install-readme.html.in`,
  regenerated `README.md` and `.install/README.html`.

## Verification evidence

### Builds and automated suites
- **Windows x64 (`meson/build/win64-dev`, MSVC `19.44.35222`, `-Dwerror=true`)**:
  clean build of `fntech2.exe`, `fntech2.ded.exe`, `fntech2-launcher.exe`, and
  all unit test targets; `meson test` **`14 / 14` OK (`0` fail)**.
- **Windows x86 (`meson/build/win32-dev`, MSVC `19.44.35222`, `-Dwerror=true`)**:
  clean build of `fntech2.exe`, `fntech2.ded.exe`, and all unit test targets;
  `meson test` **`14 / 14` OK (`0` fail)**.
- **Linux x64 (WSL2 Ubuntu 24.04, GCC `13.3.0`, `-Dwerror=true`, `-Dbuild-game=true`)**:
  clean build of `fntech2`, `fntech2.ded`, `baseq2/gamex86_64.so`, and all 12
  unit test targets; `meson test` **`12 / 12` OK (`0` fail)**.
- **Python test suite (`python -m pytest`)**: **`75 / 75` passing** (including
  new `tests/q2_defacto_gates_tests.py`, `docs_links_tests.py`,
  `generate_docs_tests.py`, and `roadmap_contract_tests.py`).

### Live runtime and packaging probes
- **Unified Windows x64+x86 Release & Launcher (`REL-02` + `UXLN-03`)**:
  - Packaged `fntech2-0.1.0-windows-unified.zip`
    (`sha256=f9a9a6052429c2e81ddca69b98baff8640e214bae3f0eb8458ee32a853d1d29b`),
    passed `package_release.py audit` (zero retail assets/DLLs).
  - Extracted bundle live-booted both `win64\fntech2.exe` (`q2re`, Steam
    `rerelease/`, `base1`, exit `0`) and `win32\fntech2.exe` (`q2`, Steam
    classic + `xatrix`, `xswamp`, exit `0`).
  - Live `fntech2-launcher.exe` verification screenshots (`unified_launcher_q2.png`,
    `unified_launcher_q2re.png`) confirmed `"13 games ready to play"`,
    `"fnTech2 0.1.0 · x64 + x86 auto-dispatch"`, and inline `Mod / Map / Skill`
    selectors for both classic `q2` and `q2re`.
- **Community Mods, Safe Switching & HD Pack (`Q2CL-02`)**:
  - Headless `fntech2.ded.exe` confirmed `FS_ValidateModDirectory` rejects
    foreign profile directories (`rerelease`, `id1`) under `q2`.
  - In-game **Mods & Expansions** (`q2cl02_mods_browser.png`) listed 23 mods
    under `E:\Games\Quake2` with accurate `x86 (32-bit)` / `data` badges;
    **Map Browser** (`q2cl02_maps_browser.png`) listed 773 maps with live
    search and mod-only toggle.
  - Native **Vulkan** live `mod_switch` (`baseq2/base1` -> `xatrix/xswamp` ->
    `oblivion/barrack1`) completed with zero crashes or GPU leaks
    (`q2cl02_vk_modswitch_xatrix.png`, `q2cl02_vk_modswitch_oblivion.png`).
  - Native **Vulkan** HD asset pack (`E:\Games\Quake2XP` with retail
    `gamex86.dll` via `libdir`) rendered cleanly and exited `0`
    (`q2cl02_vk_hdpack.png`).
- **Multiplayer Browser & Interactive Demo Controls (`Q2MP-01`)**:
  - Dual local `fntech2.ded.exe` servers (`net_port 27920` `"fnTech2 Arena"` on
    `q2dm1`, `net_port 27921` `"fnTech2 Private Duel"` with password on `q2dm8`)
    rendered cleanly in the upgraded Server Browser (`q2mp01_server_browser.png`)
    showing favorite `*` and `[PW]` badges, live rules pane, and filter bar.
  - Live Protocol `36` client↔ded `.dm2` recording (`verify_mp.dm2`, 8,159 B)
    verified in Demo Browser (`q2mp01_demo_browser.png`, 3-zone status bar) and
    interactive playback (`demo_speed 2`, `demo_ff 1`, `demo_rewind 0.5`,
    `seek 50%`, `demo_pause`, `demo_step 5`) with Vulkan HUD capture
    (`q2mp01_scr_demobar_paused.png`) displaying `<<  >  >|  >>  2x`,
    `0:02.7 / ~0:03 (72%)`, `[PAUSED]`.
- **Linux x64 `0644` `game.so` Auto-Discovery & Tarball Audit (`PLAT-02` + `REL-02`)**:
  - WSL2 Probe A (`FNTECH2_GAMELIB_DIR` pointing to `-rw-r--r--` `0644`
    suffixless `baseq2/game.so` against read-only Steam `pak0`–`pak2`): loaded
    library and spawned `base1` (`exit=0`).
  - WSL2 Probe B (`+set sys_gamelibpath` against `0644` `baseq2/game.so`):
    loaded library and spawned `q2dm1` (`exit=0`).
  - Linux engine-only archive `fntech2-0.1.0-linux-x86_64.tar.gz`
    (`sha256=65a9f24f4e60a864cb386ad2e2a4252cd19f93f464d9e76ddb58db5ff29baace`)
    passed `package_release.py audit`.

## Roadmap status and honest open items

- **`UXLN-03` — Closed**: all acceptance criteria met and live-verified on
  Windows (`win64` + `win32` unified bundle + `launcher_core_tests`).
- **`Q2CL-02` — Partial**: core switching, UI browsers, Vulkan soft restart,
  `xatrix`/`oblivion` switching, and HD pack verified; external Map-Center
  `QBSP`/`BSPX` community jams and additional classic mods (*Zaero*, *Chaos DM*,
  *LMCTF*, *Weapons Factory*, *Rocket Arena 2*, *Freeze Tag*) remain to be
  verified with those fixtures.
- **`Q2MP-01` — Partial**: upgraded Server Browser, honest anticheat UX,
  interactive `.dm2` scrubbing, and Demo Browser live-verified locally; live
  public internet Protocol `34`/`35`/`36` servers, MVD/GTV relay, `libcurl`
  HTTP asset download, and `#22` KEX/Q2REPRO demo seek remain open.
- **`PLAT-02` — Partial**: Linux x64 `-Dwerror=true` build, 12/12 unit tests,
  and live `0644` `game.so` probes verified in WSL2, plus Mach-O/ARM64/MoltenVK
  code & CI coverage; physical Steam Deck (Gamescope/RADV/gamepad), macOS Apple
  Silicon (MoltenVK/OpenGL), and Linux ARM64 hardware runs remain outside this
  host.
- **`REL-02` — Partial**: `package_release.py`, packaging recipes,
  `release.yml`, `docs/MIGRATION.md`, audited Windows unified ZIP (live-booted),
  and audited Linux x64 tarball verified; target-host Flatpak/AppImage/macOS
  `.app` fresh-install smoke tests, first tagged CI ordinary draft release run,
  and external package-repository submissions remain open.
