# 2026-12-11 — fnTech2 bootstrap baseline

Machine-readable companion:
[`2026-12-11-bootstrap-baseline.json`](2026-12-11-bootstrap-baseline.json).

## Summary

Bootstrapped **fnTech2** (`0.1.0`) at `E:\Repositories\fnTech2` with upstream
GitHub remote `https://github.com/themuffinator/fnTech2`, modeled on
[fnTech3](https://github.com/themuffinator/fnTech3) and built on pinned
[Paril/q2repro](https://github.com/Paril/q2repro) +
[res2k/q2proto](https://github.com/res2k/q2proto), with
[WORR](https://github.com/DarkMatter-Productions/WORR) and
[Q2REX](https://github.com/DarkMatter-Productions/Q2REX) pinned as reference
inspiration.

## Observed baseline facts

- **Upstream engine commit**: `Paril/q2repro` (`rerelease-game` branch) at
  `d9b759715e798cdba37200998607152480231850`.
- **Protocol submodule commit**: `res2k/q2proto` at
  `17cdce41baa1032dee9e79cfe2f110a90f7b13e8`.
- **Reference pins**:
  - `themuffinator/fnTech3`: `0e007edab1cab21a785e3505b11188ab3641eef3` (GPL-2.0-or-later)
  - `DarkMatter-Productions/WORR`: `cae4f51b8c6a6cda5a18419ac54645c0a767adb9` (GPL-2.0-or-later, reference only)
  - `DarkMatter-Productions/Q2REX`: `daffbeae1c8a1a8f85c8c39fc3fbf12836291f66` (private, reference observation only; no code copied)
- **Wrap redirect fix discovered during build**: Upstream `subprojects/fmt.wrap`
  and `subprojects/jsoncpp.wrap` used `[wrap-redirect]` into the uninitialized
  `subprojects/rerelease-game` submodule, causing Meson 1.10.2 to fail before
  evaluating build options. Replacing them with standalone wrap definitions
  restored clean engine-only `meson setup` while keeping opt-in
  `-Dbuild-rerelease-game=true` viable.
- **Home-directory isolation fix**: Upstream `FS_FindBaseDir()` unconditionally
  overwrote `homedir` with Windows `Saved Games\NightDive Studios\Quake II` in
  rerelease mode even when `+set homedir` was passed on the command line.
  Guarding with `!sys_homedir->string[0]` preserves explicit test/player home
  isolation.

## Verification

- **Toolchain**: Visual Studio 2022 Community (MSVC `19.44.35222`, x64),
  Meson `1.10.2`, Ninja `1.13.0`, Python `3.11.3`.
- **Build (`meson/build/win64-dev`)**: `fntech2.exe`, `fntech2.ded.exe`, and
  `game_profile_tests.exe` compiled and linked cleanly (`0` errors) with full
  bundled wraps (`zlib-ng 2.2.4`, `libpng 1.6.50`, `libcurl 8.15.0`,
  `sdl3 3.4.14`, `libjpeg-turbo 3.1.0`, `openal-soft 1.23.1`, `ffmpeg 8.1.2`,
  `khr-headers`).
- **Meson tests (`meson test -C meson/build/win64-dev`)**:
  - `libpng:pngtest`: `OK`
  - `fnTech2:game_profile_tests`: `OK` (4 profiles, aliases, legacy
    `com_rerelease` bridge, invalid-profile rejection, immutability)
- **Headless runtime probes (`fntech2.ded.exe`, isolated `.tmp/smoke-bootstrap`)**:
  - `+set com_gameProfile q2re +set com_rerelease -1 ... +com_gameProfile q2 +com_rerelease 0 +gameList +version +quit`:
    activated `q2re`, enforced read-only lock on both `com_gameProfile` and
    `com_rerelease`, printed all 4 profiles, reported
    `"fntech2.ded 0.1.0 Dec 11 2026 Win64 x86_64"`, exit code `0`.
  - `+set com_gameProfile q2test ... +quit`: resolved alias to canonical
    `q2-test`, exit code `0`.
  - `+set com_gameProfile invalid_game ... +set sys_exitonerror 1`: rejected
    with `FATAL: Unknown com_gameProfile 'invalid_game'`, exit code `1`.
- **Python suite (`python -m pytest`)**: verified version metadata consistency,
  generated `README.md` / `.install/README.html` freshness, markdown link
  integrity, and profile-ordering source contracts.

## Scope & limits

This bootstrap closes roadmap task `PROF-01` and establishes `Unit` + `Build`
evidence for startup profile identity only. **No profile compatibility gate in
[`COMPATIBILITY.md`](COMPATIBILITY.md) closes from this record.** Retail module
loading (32-bit x86 `gamex86.dll` for `q2`/`q2-demo`/`q2-test` and 64-bit x64
`game_x64.dll` for `q2re`), installation marker probing, demos, savegames,
rendering, audio, and peer interoperability remain open.
