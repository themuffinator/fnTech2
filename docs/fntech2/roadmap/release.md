# Platforms, packaging, and release qualification

> **Development status:** This document describes the current source tree (`0.1.0` development) and its recorded evidence, not a finished compatibility release. See the [compatibility ledger](../COMPATIBILITY.md).

Part of the [fnTech2 development roadmap](../ROADMAP.md), which carries the summary and the open-task list. This document holds the full checkpoints, acceptance conditions, and evidence; update both together, as [maintaining the roadmap](maintaining.md) describes.

Sources: [`BUILD.md`](../../../BUILD.md), [`docs/fntech2/RELEASING.md`](../RELEASING.md), [`docs/fntech2/COMPATIBILITY.md`](../COMPATIBILITY.md), [`.github/workflows/build.yml`](../../../.github/workflows/build.yml), and [`version/fntech2_version.h`](../../../version/fntech2_version.h).

## PLAT and REL completion checkpoints

**Estimate: 35% (PLAT) / 15% (REL); 0 / 1 PLAT and 0 / 1 REL tasks closed.** Clean local builds and C/Python automated test suites pass on Windows x64 (`win64-dev`) and Windows x86 (`win32-dev`), and CI builds Linux and Windows. Open: full Linux x64 OpenGL/Vulkan runtime sign-off, engine-only release artifact checks, and formal release qualification against `COMPATIBILITY.md`.

| Task / state | Completed points and evidence | Remaining completion subpoints |
| --- | --- | --- |
| PLAT-01 — Partial | Windows x64 (`win64-dev`) and Windows x86 (`win32-dev`) Meson builds, dynamic Vulkan loading, `8/8` C tests, and `pytest` verified locally; `.github/workflows/build.yml` covers Linux & Windows builds. | Qualify Linux x64 builds (`fntech2` + `fntech2.ded`) with live OpenGL and Vulkan (X11/Wayland/SDL3) runtime smoke/screenshot probes, verify `meson test` + `pytest` green in CI on all supported platforms, and document platform support tiers accurately. |
| REL-01 — Not started | Version SSOT (`version/fntech2_version.h`), `scripts/generate_docs.py`, `RELEASING.md`, and engine-only default Meson options (`build-game=false`, `build-rerelease-game=false`) exist. | Verify exact engine-only release archives contain zero retail assets/DLLs/proprietary runtimes, confirm every applicable `COMPATIBILITY.md` gate for the release's declared milestone, freeze `CHANGELOG.md`, and publish ordinary draft -> ordinary GitHub releases (never prereleases). |

## PLAT and REL task evidence and acceptance

- [ ] **PLAT-01 — P1, qualification: Windows x64, Windows x86, and Linux x64 CI and runtime qualification.**
  Keep Windows x64 (for `q2re` and 64-bit play), Windows x86 (for native 32-bit retail `gamex86.dll` compatibility on `q2`, `q2-demo`, and `q2-test`), and Linux x64 building cleanly with `-Dwerror=true` where supported, passing full `meson test` and `python -m pytest` suites in CI, and verified with recorded live runtime probes (client + `fntech2.ded`, OpenGL + Vulkan, isolated `homedir`) on each platform.
- [ ] **REL-01 — P1, qualification: engine-only release packaging, compatibility-gate sign-off, and ordinary release verification.**
  Verify final engine-only release packages on every 1.0 platform before tagging: automated audit confirming zero retail game files, `Q2Game.kpf`, retail game modules, or proprietary runtimes; synchronized `version/fntech2_version.h`, `CHANGELOG.md`, `README.md`, and `.install/README.html`; recorded compatibility-ledger and performance-budget verification matching the release's declared scope; and publication as an ordinary GitHub release (created as an ordinary draft for review, never marked as a prerelease).
