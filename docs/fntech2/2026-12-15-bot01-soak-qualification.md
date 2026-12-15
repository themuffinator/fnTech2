# BOT-01: Runtime Recast/Detour Navigation and Bot Core Soak Qualification

- **Date:** 2026-12-15
- **Roadmap task:** `BOT-01` ([`docs/fntech2/roadmap/bots-and-nav.md`](roadmap/bots-and-nav.md))
- **Base commit:** `90641709` (`q2proto` `17cdce41baa1032dee9e79cfe2f110a90f7b13e8`)
- **Host:** Windows 11, NVIDIA GeForce RTX 4060 Laptop GPU, Win64 MSVC `19.50` (`win64-dev`), Win32 MSVC `19.44` (`win32-dev`), and WSL2 Ubuntu 24.04 GCC `13.3.0` (`/var/tmp/fntech2-linux-build`)
- **Machine-readable companion:** [`2026-12-15-bot01-soak-qualification.json`](2026-12-15-bot01-soak-qualification.json)

## Scope

Qualifies fnTech2's clean-room runtime Recast/Detour navmesh builder (`src/bot/nav_*.{hpp,cpp}`), 3D `VolumeNav`, portal synthesis, `.fnnav` disk cache, `bot_nav_backend legacy` fallback, and bot brain (`src/bot/bot_*.{hpp,cpp}`) across both `fntech2.ded` and windowed `fntech2` against legitimate read-only `q2re` (Win64) and classic `q2` (Win32) Steam installations with isolated `.tmp/` home directories, closing **`BOT-01`** (bringing the `BOT` roadmap category to **2 / 2 closed**).

## Cross-platform unit test verification

| Target / Suite | Toolchain / Platform | Result |
| --- | --- | --- |
| `bot_core_tests`, `bot_nav_tests`, `bot_combat_tests` | Win64 (`meson/build/win64-dev`, MSVC `19.50`) | `3 / 3` PASS (within `36 / 36` Meson suite) |
| `bot_core_tests`, `bot_nav_tests`, `bot_combat_tests` | Win32 x86 (`meson/build/win32-dev`, MSVC `19.44`) | `3 / 3` PASS |
| `bot_core_tests`, `bot_nav_tests`, `bot_combat_tests` | WSL2 Linux x64 (`/var/tmp/fntech2-linux-build`, GCC `13.3.0`) | `3 / 3` PASS |

## Multi-bot headless soak qualification (`tests/bot_soak_test.py`)

All soak runs enforced `max-p95-ms <= 3.5 ms`, zero `FATAL:` / `ERROR:` / `Z_LeakTest` lines, clean zero exit code, and full 16-bot active roster across multi-map `gamemap` rotations:

| Run | Profile / Arch | Cache state | Maps | Bots | Profiled frames | Worst `p95` (ms) | Per-stage `p95` (ms) | Kills / Suicides | Leaks / Crashes |
| --- | --- | --- | --- | ---: | ---: | ---: | --- | --- | --- |
| `q2re_16bot_cold` | `q2re` / Win64 x64 | Cold build (`.fnnav` written) | `q2dm1`, `q2dm8`, `q2dm3`, `q2dm7`, `q2ctf1` (CTF) | 16 | `2,700` (`600`×4 + `300`) | `1.500` | `1.500`, `0.500`, `0.500`, `0.250`, `1.000` | `8` / `0` | `0` / `0` |
| `q2re_16bot_warm` | `q2re` / Win64 x64 | Warm `.fnnav` disk cache | `q2dm1`, `q2dm8`, `q2dm3`, `q2dm7`, `q2ctf1` (CTF) | 16 | `1,440` (`320`×4 + `160`) | `1.500` | `1.500`, `0.500`, `0.500`, `0.250`, `1.500` | `4` / `0` | `0` / `0` |
| `q2_16bot_cold` | `q2` / Win32 x86 | Cold build (`.fnnav` written) | `q2dm1`, `q2dm8`, `q2dm3`, `q2dm7` | 16 | `1,280` (`320`×4 at 10 Hz) | `2.000` | `2.000`, `1.750`, `1.500`, `1.750` | `68` / `8` | `0` / `0` |
| `q2_16bot_warm` | `q2` / Win32 x86 | Warm `.fnnav` disk cache | `q2dm1`, `q2dm8`, `q2dm3`, `q2dm7` | 16 | `640` (`160`×4 at 10 Hz) | `2.500` | `2.500`, `2.000`, `2.000`, `1.750` | `58` / `3` | `0` / `0` |

Five `.fnnav` cache artifacts were written cleanly under `.tmp/bot01-soak/q2re-cold/baseq2/navcache/`:
`q2dm1` (`119,946 B`), `q2dm3` (`41,122 B`), `q2dm7` (`57,520 B`), `q2dm8` (`145,211 B`), and `q2ctf1` (`206,754 B`).

## Cold/warm `.fnnav` disk cache, corrupt cache recovery, `legacy` fallback, and malformed-map checks

| Check | Profile / Arch | Observed result |
| --- | --- | --- |
| Cold → Warm `.fnnav` cache round-trip (`q2dm1`) | `q2re` / Win64 x64 | Cold build `253.06 ms` (`695` polys, `975` portals, `682` volume cells, `366` WCC, `378` SCC, `119,946 B`) → Warm cache hit **`8.78 ms`** (**28.8× faster**), `p95=0.750 ms`, `0` leaks |
| Corrupt `.fnnav` injection & rebuild (`q2dm1`) | `q2re` / Win64 x64 | Overwrote `.fnnav` with truncated garbage header; cleanly rejected, rebuilt (`283.46 ms`, `119,946 B`), and verified subsequent warm cache hit (`rc=0`, `0` leaks) |
| Cold → Warm `.fnnav` cache round-trip (`q2dm1`) | `q2` / Win32 x86 | Cold build `401.33 ms` (`687` polys, `967` portals, `666` volume cells, `349` WCC, `363` SCC) → Warm cache hit **`19.68 ms`** (**20.4× faster**), `p95=0.961 ms`, `0` leaks |
| Corrupt `.fnnav` injection & rebuild (`q2dm1`) | `q2` / Win32 x86 | Overwrote `.fnnav` with truncated garbage header; cleanly rejected, rebuilt (`343.93 ms`, `119,259 B`), and verified subsequent warm cache hit (`rc=0`, `0` leaks) |
| `bot_nav_backend legacy` `.nav` fallback | `q2re` / Win64 x64 | On `base1`, loaded retail `bots/navigation/base1.nav` cleanly (`Bot navigation file (bots/navigation/base1.nav) loaded:`, `rc=0`, `0` leaks); on `q2dm1` with 4 bots, `rc=0`, `p95=0.500 ms`, `0` leaks |
| Missing map + malformed truncated BSP resilience | `q2re` / Win64 x64 | `map nonexistent_bot_map_9999` and `map malformed_bot_test` (truncated `IBSP` v38 file) rejected cleanly without crash or leak; server recovered cleanly to `q2dm1` with 4 active bots (`p95=0.500 ms`, `rc=0`, `0` leaks) |

## Windowed client live multi-bot match verification (`fntech2.exe`)

All four client runs executed with `+set vid_fullscreen 0 +set vid_geometry 1280x720 +set s_enable 0`, isolated `.tmp/bot01-extra/` homedirs, 8 active bots on `q2dm1`, and in-engine `screenshotpng`:

| Case | Profile / Arch / Renderer | `p95` Think (ms) | Screenshot | Exit / Leaks |
| --- | --- | ---: | --- | --- |
| `q2re_win64_gl` | `q2re` / Win64 / OpenGL | `1.000` | `bot01_q2re_win64_gl.png` (`1,079,669 B`) | `0` / `0` |
| `q2re_win64_vk` | `q2re` / Win64 / Vulkan | `1.250` | `bot01_q2re_win64_vk.png` (`1,109,721 B`) | `0` / `0` |
| `q2_win32_gl` | `q2` / Win32 / OpenGL | `0.750` | `bot01_q2_win32_gl.png` (`488,968 B`) | `0` / `0` |
| `q2_win32_vk` | `q2` / Win32 / Vulkan | `1.250` | `bot01_q2_win32_vk.png` (`525,886 B`) | `0` / `0` |
