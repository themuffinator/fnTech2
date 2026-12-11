# 2026-12-11 — Profile isolation (`PROF-02`–`PROF-04`), core stability (`CORE-01`), and frame pacing (`CORE-02`)

Machine-readable companion:
[`2026-12-11-profile-isolation-and-core-pacing.json`](2026-12-11-profile-isolation-and-core-pacing.json).

## Summary

Closed the remaining `PROF` foundation tasks (`PROF-02`, `PROF-03`, `PROF-04`)
and completed the Windows implementation and verification of `CORE-01` (client
stability & cvar hygiene) and `CORE-02` (sub-millisecond hybrid frame pacing,
microsecond `r_maxfps`, adaptive vsync, and X11/Wayland swap-interval fixes).

## Observed facts and changes

1. **Installation marker probing (`PROF-02`, closed)**:
   - Verified `Com_ProbeGameProfileMarkers` (`src/common/game_profile.cpp`,
     landed in `a0b6112b`) live against read-only local retail installations:
     - `C:\Program Files (x86)\Steam\steamapps\common\Quake 2\rerelease` -> `q2re` (`Q2Game.kpf` 534 files + `baseq2/pak0.pak` 14663 files).
     - `E:\Games\q2Clean` and `C:\Program Files (x86)\Steam\steamapps\common\Quake 2` -> `q2` (`baseq2/pak0.pak` 3307 files).
     - `E:\Games\Q2TEST` -> `q2-test` (`baseq2/pak0.pak` 1000 files: `maps/demo1.bsp`..`demo3.bsp`).
   - Extended `tests/game_profile_tests.cpp` with corrupted `.pak` and corrupted
     `Q2Game.kpf` fixtures alongside valid, ambiguous/mixed, and corrupted
     `.pk3` tests.
2. **Strict native-module ABI & PE/ELF architecture boundary (`PROF-03`, closed)**:
   - Added bounded PE (`MZ` -> `PE\0\0` COFF `Machine`) and ELF (`\x7fELF`
     `e_machine`) binary-header architecture probing (`Com_ProbeBinaryArchitecture`,
     `Com_BinaryArchName`, `Com_BinaryArchMatchesHost`) in
     `inc/common/game_manager.h` and `src/common/game_profile.cpp`.
   - Updated `src/common/gamedll.c` to inspect binary architecture pre-load,
     report exact detected architecture and cross-profile module mismatches,
     restrict mod-dir loading by `profile->supports_mods`, and check root
     installation directories for `q2-test` (`E:\Games\Q2TEST\gamex86.dll`).
   - Updated `src/client/cgame.c` (`CG_Load`) to forbid cross-profile fallback
     between rerelease `GetCGameAPI` and built-in `GetClassicCGameAPI`.
   - Verified live mismatch probes:
     - Win64 `fntech2.ded.exe` on Steam classic `q2`: reported `gamex86.dll` as `x86 (32-bit)` incompatible with `x86_64 (Win64)`.
     - Win32 `fntech2.ded.exe` on Steam `q2re`: reported `game_x64.dll` as `x86_64 (64-bit)` incompatible with `x86 (Win32)`.
3. **Profile-scoped `q2proto` protocol admission (`PROF-04`, closed)**:
   - Removed classic profiles (`q2`, `q2-demo`, `q2-test`) from `protocol 1038`
     (`Q2REPRO`) in `Com_ProtocolFamilyForVersion`; added classic point-release
     protocols `27`–`33` and Q2PRO extended demo protocols `3434`–`3436`.
   - Replaced hardcoded server `q2repro_accepted_protocols` and
     `Q2P_PROTOCOL_MULTICAST_FLOAT` in `src/server/{main.c,init.c,game.c,send.c}`
     with `SV_GetAcceptedProtocols`, `SV_GetMulticastProtocol`, and
     `SV_GetAdvertisedProtocol`, and scoped `NETCHAN_NEW` and `esFlags`/`psFlags`
     strictly to negotiated protocol (`34`/`35`/`36` vs. `1038`).
   - Enforced active-profile protocol admission across client loopback connect,
     remote challenge filtering (`src/client/main.c`), `CL_ParseServerData`
     (`src/client/parse.c`), and `CL_GetDemoInfo` (`src/client/demo.c`).
   - Verified live windowed runs: classic `q2` negotiated `protocol 36` over
     loopback; `q2re` negotiated `protocol 1038`.
4. **Core stability & cvar hygiene (`CORE-01`, Windows complete)**:
   - Fixed `#20` in `src/client/entities.c`: broke player lerp on `PM_FREEZE`
     transitions in `check_player_lerp`, gated origin prediction on
     `ps->pmove.pm_type < PM_DEAD`, and added `lerp_screen_blend()` to fix
     fade-in snapping from `alpha == 0` and fade-out RGB darkening.
   - Added missing `return;` on NULL `poi` in `SCR_AddPOI` (`src/client/screen.c`).
   - Removed `CVAR_USERINFO`/`CVAR_SERVERINFO` from local `r_resolutionscale*`
     and `r_crt_*` cvars and resolved `CVAR_ARCHIVE | CVAR_NOARCHIVE`
     contradictions across `src/refresh/`, `src/rend_vk/`, and `src/renderer/`.
     Verified clean `userinfo` output on both `q2` and `q2re`.
5. **High-refresh frame pacing & adaptive vsync (`CORE-02`, Windows complete)**:
   - Added `Sys_Microseconds()` and `Sys_SleepMicroseconds()` (reusable
     `CREATE_WAITABLE_TIMER_HIGH_RESOLUTION` hybrid sleep + short spin tail on
     Windows; `CLOCK_MONOTONIC` + `nanosleep` hybrid on Unix).
   - Replaced the `while (msec < 1)` busy-spin in `Qcommon_Frame`
     (`src/common/common.c`) with hybrid sub-millisecond waits polling
     `CL_ProcessEvents()` every `<= 2 ms`.
   - Switched `r_maxfps` (`src/client/main.c`) to exact microsecond intervals
     (eliminating integer `1000 / fps` rounding on 144/165/240/360 Hz displays).
   - Lifted `r_vsync`/`gl_swapinterval` clamp from `0..1` to `-1..1` on OpenGL
     and Vulkan (`VK_PRESENT_MODE_FIFO_RELAXED_KHR`), fixed the X11
     `QGLX_EXT_swap_control_tear` bitmask bug (`src/unix/video/x11.c`), and
     wired `.swap_interval` on Wayland (`src/unix/video/wayland.c`).

## Verification

- **Builds**: `meson/build/win64-dev` (x86_64) and `meson/build/win32-dev`
  (x86, `-Dwerror=true`) built cleanly.
- **Automated tests**: `10/10` Meson tests passing on Win64, `10/10` Meson tests
  passing on Win32, `49/49` pytest tests passing (including new
  `tests/core_pacing_isolation_source_tests.py`).
- **Live runtime probes** (isolated `.tmp/slice1_verify/`, windowed `1280x720`,
  `+set vid_fullscreen 0`, read-only Steam retail installs):
  - `win64-dev` vs. Steam classic `gamex86.dll`: rejected pre-load with PE `x86 (32-bit)` diagnostic.
  - `win32-dev` vs. Steam `q2re` `game_x64.dll`: rejected pre-load with PE `x86_64 (64-bit)` diagnostic.
  - `win32-dev` classic `q2` (`base1`, OpenGL, `r_maxfps 144`, `r_vsync -1`): auto-detected `q2`, connected on `protocol 36`, zero rounding warnings, clean `userinfo`, `ExitCode=0`.
  - `win64-dev` `q2re` (`base1`, Vulkan, `r_maxfps 144`, `r_vsync -1`): auto-detected `q2re`, connected on `protocol 1038`, clean `userinfo`, `ExitCode=0`.

## Limits

- Linux x64 runtime verification of SDL3 (`CORE-01`) and X11/Wayland swap-interval
  paths (`CORE-02`) remains open on this Windows host; `CORE-01` and `CORE-02`
  stay `PARTIAL` until verified on Linux x64.
