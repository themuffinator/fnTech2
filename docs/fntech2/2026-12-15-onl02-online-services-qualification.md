# ONL-02: Live `q1re` and `q2re` Optional Online Services Cross-Platform Qualification

- **Date:** 2026-12-15
- **Roadmap task:** `ONL-02` ([`docs/fntech2/roadmap/online-services.md`](roadmap/online-services.md))
- **Base commit:** `90641709` (`q2proto` `17cdce41baa1032dee9e79cfe2f110a90f7b13e8`)
- **Host:** Windows 11 + WSL2 Ubuntu 24.04 (`MSVC 19.50` x64, `MSVC 19.44` x86, `GCC 13.3.0` Linux x64)
- **Machine-readable companion:** [`2026-12-15-onl02-online-services-qualification.json`](2026-12-15-onl02-online-services-qualification.json)

## Scope

Completes cross-platform qualification of fnTech2's clean-room optional online-services boundary (`inc/common/online_provider_api.h`, `src/common/online.c`, `src/q1/q1_online.c`) across Windows x64, Windows x86, and WSL2 Linux x64, aligned with `Q1-06` (`q1re` `QuakeEX.kpf` / `dopa` / `mg1` / `$qc_*` / `Q1_Online_NotifyAchievement`) and `Q2RE-01` (`q2re` `Q2Game.kpf` / stock retail `game_x64.dll`), plus hardened engine-only release packaging audits and user-documentation silence verification. Closes **`ONL-02`** (bringing the `ONL` roadmap category to **2 / 2 closed**) and closes the `Optional online services` compatibility gates for both **`q1re`** and **`q2re`** in [`COMPATIBILITY.md`](COMPATIBILITY.md).

## Hardening changes landed during qualification

- Extended `FORBIDDEN_PATTERNS` in [`scripts/package_release.py`](../../scripts/package_release.py) to explicitly reject `PartyXboxLive*`, `libsteam_api*`, and optional external bridge libraries (`fntech2_platform*`, `fntech2_online*`, `libfntech2_platform*`, `libfntech2_online*`) in addition to `PlayFab*`, `PartyWin*`, and `steam_api*`.
- Added `test_release_packager_rejects_proprietary_and_optional_bridge_libs` in [`tests/online_provider_source_tests.py`](../../tests/online_provider_source_tests.py) verifying mechanical rejection of all 9 proprietary/bridge filenames.
- Guarded `discord_ipc_try_connect()` under `#ifndef FNTECH2_ONLINE_TEST_ONLY` in [`src/common/online.c`](../../src/common/online.c) to eliminate a GCC `-Wunused-function` warning on Linux unit test builds.

## Cross-platform automated unit & compliance verification

| Suite | Platform / Toolchain | Result |
| --- | --- | --- |
| `online_provider_tests` (dynamic fake platform/online/bad provider `.dll`/`.so` load, `q2re` & `q1re` achievements/presence/match-details/relay/chat, invalid-ABI rejection, quiet absence) | Win64 (`win64-dev`, MSVC `19.50`) | PASS |
| `online_provider_tests` | Win32 x86 (`win32-dev`, MSVC `19.44`) | PASS |
| `online_provider_tests` | WSL2 Linux x64 (`/var/tmp/fntech2-linux-build`, GCC `13.3.0`) | PASS (`0` warnings in `src/common/online.c`) |
| `tests/online_provider_source_tests.py` (zero proprietary SDK files in repo, strict user-facing doc silence, clean-room C ABI header, startup init order, release-packager rejection of proprietary/bridge libs) | Python 3.11 / pytest `9.0.2` | `5 / 5` PASS |

## Live cross-platform runtime probes (`q1re`, `q2re`, and classic non-regression)

All `20 / 20` probes ran against read-only Steam installations (`Quake/rerelease`, `Quake`, `Quake 2/rerelease`, `Quake 2`) with isolated `.tmp/onl02-verify/` or `/var/tmp/fntech2-onl02-linux/` home directories and `+set vid_fullscreen 0` (non-root `uid=65534` on Linux). Every probe asserted zero online-provider console noise, zero synthesized authentication/lobby/ownership state, and zero `Z_LeakTest` leaks:

| Probe | Platform / Arch | Profile / Mod / Map | Renderer / Mode | Observed result |
| --- | --- | --- | --- | --- |
| `win64_q1re_id1_e1m1` | Windows x64 | `q1re` / `id1` / `e1m1` | `fntech2.ded` | `rc=0`, `QuakeEX.kpf` mounted, `0` online noise, `0` leaks |
| `win64_q1re_dopa_e5m1` | Windows x64 | `q1re` / `dopa` / `e5m1` | `fntech2.ded` | `rc=0`, `QuakeEX.kpf` mounted, `0` online noise, `0` leaks |
| `win64_q1re_mg1_start` | Windows x64 | `q1re` / `mg1` / `start` | `fntech2.ded` | `rc=0`, `QuakeEX.kpf` mounted, `0` online noise, `0` leaks |
| `win32_q1re_id1_e1m1` | Windows x86 | `q1re` / `id1` / `e1m1` | `fntech2.ded` | `rc=0`, `QuakeEX.kpf` mounted, `0` online noise, `0` leaks |
| `win32_q1re_dopa_e5m1` | Windows x86 | `q1re` / `dopa` / `e5m1` | `fntech2.ded` | `rc=0`, `QuakeEX.kpf` mounted, `0` online noise, `0` leaks |
| `win32_q1re_mg1_start` | Windows x86 | `q1re` / `mg1` / `start` | `fntech2.ded` | `rc=0`, `QuakeEX.kpf` mounted, `0` online noise, `0` leaks |
| `win64_q1re_client_opengl_id1` | Windows x64 | `auto` → `q1re` / `id1` / `e1m1` | OpenGL (`1280×720`) | `rc=0`, `0` noise, `onl02_q1re_opengl_id1.png` (`722,060 B`) |
| `win64_q1re_client_vulkan_dopa` | Windows x64 | `auto` → `q1re` / `dopa` / `e5m1` | Vulkan (`1280×720`) | `rc=0`, `0` noise, `onl02_q1re_vulkan_dopa.png` (`923,029 B`) |
| `win64_q2re_client_opengl` | Windows x64 | `auto` → `q2re` / `baseq2` / `base1` | OpenGL (`1280×720`) | `rc=0`, `0` noise, `onl02_q2re_opengl.png` (`1,254,606 B`) |
| `win64_q2re_client_vulkan` | Windows x64 | `auto` → `q2re` / `baseq2` / `base1` | Vulkan (`1280×720`) | `rc=0`, `0` noise, `onl02_q2re_vulkan.png` (`1,287,071 B`) |
| `win32_q2re_honest_boundary` | Windows x86 | `q2re` / `baseq2` / `base1` | `fntech2.ded` | Honest 64-bit `game_x64.dll` arch mismatch diagnostic, `0` online noise |
| `win64_classic_q1` | Windows x64 | `q1` / `id1` / `e1m1` | `fntech2.ded` | `rc=0`, `0` noise, classic profile non-regression |
| `win32_classic_q1` | Windows x86 | `q1` / `id1` / `e1m1` | `fntech2.ded` | `rc=0`, `0` noise, classic profile non-regression |
| `win32_classic_q2` | Windows x86 | `q2` / `baseq2` / `base1` | `fntech2.ded` | `rc=0`, `0` noise, classic profile non-regression |
| `linux64_q1re_id1_e1m1` | WSL2 Linux x64 | `q1re` / `id1` / `e1m1` | `fntech2.ded` | `rc=0`, `QuakeEX.kpf` mounted, `0` online noise, `0` leaks |
| `linux64_q1re_dopa_e5m1` | WSL2 Linux x64 | `q1re` / `dopa` / `e5m1` | `fntech2.ded` | `rc=0`, `QuakeEX.kpf` mounted, `0` online noise, `0` leaks |
| `linux64_q1re_mg1_start` | WSL2 Linux x64 | `q1re` / `mg1` / `start` | `fntech2.ded` | `rc=0`, `QuakeEX.kpf` mounted, `0` online noise, `0` leaks |
| `linux64_classic_q1` | WSL2 Linux x64 | `q1` / `id1` / `e1m1` | `fntech2.ded` | `rc=0`, `0` noise, classic profile non-regression |
| `linux64_q2re_quiet_kpf` | WSL2 Linux x64 | `q2re` / `Q2Game.kpf` | `fntech2.ded` | `rc=0`, `Q2Game.kpf` mounted, `0` online noise, `0` leaks |
| `linux64_classic_q2` | WSL2 Linux x64 | `q2` / native `gamex86_64.so` / `base1` | `fntech2.ded` | `rc=0`, `0` noise, classic profile non-regression |

## Engine-only release package audit (`scripts/package_release.py`)

| Archive | SHA-256 | Audit outcome |
| --- | --- | --- |
| `fntech2-0.1.0-windows-unified.zip` (`win64` + `win32` + `fntech2-launcher`) | `445b95cc9ac5bbbfcea3af64ea878df95ac752dd420337c0b4bec3a432d8ca07` | `AUDIT PASSED (1 target(s), engine-only verified)` — zero retail assets, game modules, or proprietary/bridge libraries |
| `fntech2-0.1.0-linux-x86_64.tar.gz` (staged engine-only Linux x64 binaries) | `04dd46a5fa5359a54f34a11202f98433f0e21a9b7e0b4fc7a6cbc1941b6c709f` | `AUDIT PASSED (1 target(s), engine-only verified)` (also confirmed negative rejection of dev-build `baseq2/gamex86_64.so`) |
