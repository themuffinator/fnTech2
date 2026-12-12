# fnTech2 Documentation

fnTech2 is a unified, engine-only source port for id Tech 2 games, built on
[Paril/q2repro](https://github.com/Paril/q2repro) and organized after
[fnTech3](https://github.com/themuffinator/fnTech3). One distribution — one
client (`fntech2`) and one dedicated server (`fntech2.ded`) — selects an
immutable game profile at startup and keeps it for the lifetime of the process.

The current profile scope covers all ten registered profiles: **Quake** (`q1`),
**Quake II** (`q2`, retail releases, official mission packs, and community mods),
**Quake II Demo** (`q2-demo`), **Quake II Test** (`q2-test`, October 1997
pre-release), **Quake II Rerelease** (`q2re`), **Gravity Bone** (`gravitybone`),
**Thirty Flights of Loving** (`tfol`), **AQtion** (`aqtion`), **D-Day:
Normandy** (`dday`), and **Digital Paint: Paintball 2** (`paintball2`). **No
unified 1.0 sign-off across all profiles is claimed yet.** Check the
[compatibility ledger](fntech2/COMPATIBILITY.md) for observed evidence and open
gates.

## Player guides

- [Launcher Guide](LAUNCHER.md) — discovering local game installations and
  launching profiles with the standalone SDL3 + Dear ImGui `fntech2-launcher`.
- [Migration Guide](MIGRATION.md) — switching cleanly from Steam Quake II
  Rerelease (KEX), Yamagi Quake II, or Q2PRO (configs, saves, demos, Steam
  Deck, and macOS).
- [Getting Started](GETTING_STARTED.md) — installing, choosing a profile,
  setting `basedir` and `homedir`, console basics, and dedicated servers.
- [Games Guide](GAMES.md) — `q1`, `q2`, `q2-demo`, `q2-test`, `q2re`,
  `gravitybone`, `tfol`, `aqtion`, `dday`, and `paintball2` requirements,
  native module architecture notes, and current compatibility status.

## Building, releasing, and maintaining

- [Build Guide](../BUILD.md) — toolchains, Meson options, Windows x64/x86 and
  Linux builds, and testing.
- [Architecture Overview](fntech2/ARCHITECTURE.md) — how immutable profiles,
  module boundaries, `q2proto`, filesystem, renderer, and audio fit together.
- [Compatibility Ledger](fntech2/COMPATIBILITY.md) — unified goal, evidence
  levels, per-profile gate matrices, and release sign-off rules.
- [Development Roadmap](fntech2/ROADMAP.md) — active development index, 1.0
  gate, and category checklists under [`docs/fntech2/roadmap/`](fntech2/roadmap/maintaining.md).
- [Releasing Guide](fntech2/RELEASING.md) — versioning, changelog rules, and
  ordinary draft releases.
- [Changelog](../CHANGELOG.md) — reviewed user-visible history.
- [Mission and Contributor Rules](../AGENTS.md) — architecture invariants,
  evidence standards, reference pins, and runtime-test safety.
- [Credits](../CREDITS.md) and [Third-Party Notices](../THIRD_PARTY_NOTICES.md).

## Dated evidence records

- [2026-12-12 Quake II Rerelease (`q2re`), classic `q2`, community mods & MVD/HTTP verification](fntech2/2026-12-12-q2re-and-q2-full-compatibility-verification.md)
  ([JSON](fntech2/2026-12-12-q2re-and-q2-full-compatibility-verification.json)) —
  `cgame` lifecycle, KFont scaling (`#23` partial), KEX `2023` demo seek (`#22`),
  MVD `.mvd2` wire-codec & spectator-angle fixes, stock retail `game_x64.dll`
  across all 5 `q2re` campaigns/wheel/`SSV2`/demos/`Q2REPRO` interop (`7 / 8`
  `q2re` gates `PASS`), classic `q2` 17-map sweep + bidirectional 1998
  `quake2.exe` saves, 8/8 classic mods + `BSPX`/`35.6 MB` `QBSP`, live GTV &
  `.mvd2` round-trips, and live Linux `libcurl 8.5.0` HTTP asset downloads.
- [2026-12-12 Quake II de facto ecosystem, multi-arch launcher, cross-platform & distribution](fntech2/2026-12-12-q2-defacto-ecosystem-and-distribution.md)
  ([JSON](fntech2/2026-12-12-q2-defacto-ecosystem-and-distribution.json)) —
  unified `win64`+`win32` launcher auto-dispatch & inline Mod/Map/Skill pickers
  (closing `UXLN-03`), safe `mod_switch` + Vulkan soft restart + in-game
  Mods/Maps browsers + HD pack (`Q2CL-02`), multi-master/filtered Server
  Browser + interactive `.dm2` scrubbing (`Q2MP-01`), WSL2 Linux x64 `0644`
  `game.so` discovery + Mach-O/MoltenVK/ARM64 (`PLAT-02`), and audited
  engine-only `package_release.py` + `packaging/` + `release.yml` +
  `MIGRATION.md` (`REL-02`).
- [2026-12-11 Game management system, native launcher & Blendo Games verification](fntech2/2026-12-11-game-management-and-blendo-verification.md)
  ([JSON](fntech2/2026-12-11-game-management-and-blendo-verification.json)) —
  unified game management, SDL3 + Dear ImGui `fntech2-launcher`, KMQuake2 ABI
  proxy, live Gravity Bone OpenGL/Vulkan verification, live 64-bit TFoL ABI
  probe, and `q2`/`q2re` non-regression.
- [2026-12-11 Renderer performance audit](fntech2/2026-12-11-renderer-performance-audit.md)
  ([JSON](fntech2/2026-12-11-renderer-performance-audit.json)) — static GPU
  utilization, CPU bottleneck, and Ironwail-style modernization audit across
  OpenGL, Vulkan, shaders, shared frontend, and presentation drivers.
- [2026-12-11 `q2re` dynamic lighting & shadowmapping](fntech2/2026-12-11-q2re-dlight-shadowmapping.md)
  ([JSON](fntech2/2026-12-11-q2re-dlight-shadowmapping.json)) — end-to-end BSP
  `pvs2`, server replication, flashlight/dlight hardening, and GL/VK
  shadowmapping verification.
- [2026-12-11 Vulkan renderer parity](fntech2/2026-12-11-vulkan-renderer-parity.md)
  ([JSON](fntech2/2026-12-11-vulkan-renderer-parity.json)) — modular
  `refexport_t` dispatch, dynamic `VK_NO_PROTOTYPES` Vulkan backend, and
  OpenGL/Vulkan visual parity across `q2re` and `q2`.
- [2026-12-11 Bootstrap baseline](fntech2/2026-12-11-bootstrap-baseline.md)
  ([JSON](fntech2/2026-12-11-bootstrap-baseline.json)) — pinned `q2repro` /
  `q2proto` / `WORR` / `fnTech3` baseline, initial profile scaffold,
  and build/test verification.

## Inherited upstream documentation

Upstream `Q2PRO` / `q2repro` manuals remain under `doc/` (`doc/client.asciidoc`,
`doc/server.asciidoc`) and [`BUILDING.md`](../BUILDING.md) for historical
reference. They describe upstream lineage, not fnTech2's compatibility claims.
