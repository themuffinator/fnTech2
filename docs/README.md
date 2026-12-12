# fnTech2 Documentation

fnTech2 is a unified, engine-only source port for id Tech 2 games, built on
[Paril/q2repro](https://github.com/Paril/q2repro) and organized after
[fnTech3](https://github.com/themuffinator/fnTech3). One distribution — one
client (`fntech2`) and one dedicated server (`fntech2.ded`) — selects an
immutable game profile at startup and keeps it for the lifetime of the process.

The current profile scope covers **Quake II** (`q2`, including retail releases
and official mission packs), **Quake II Demo** (`q2-demo`, all official
shareware and demo versions), **Quake II Test** (`q2-test`, October 1997
pre-release), **Quake II Rerelease** (`q2re`), **Gravity Bone** (`gravitybone`),
and **Thirty Flights of Loving** (`tfol`). **No profile has full compatibility
sign-off yet.** Check the [compatibility ledger](fntech2/COMPATIBILITY.md) for
observed evidence and open gates.

## Player guides

- [Launcher Guide](LAUNCHER.md) — discovering local game installations and
  launching profiles with the standalone SDL3 + Dear ImGui `fntech2-launcher`.
- [Getting Started](GETTING_STARTED.md) — installing, choosing a profile,
  setting `basedir` and `homedir`, console basics, and dedicated servers.
- [Games Guide](GAMES.md) — `q2`, `q2-demo`, `q2-test`, `q2re`, `gravitybone`,
  and `tfol` requirements, native module architecture notes, and current
  compatibility status.

## Building, releasing, and maintaining

- [Build Guide](../BUILD.md) — toolchains, Meson options, Windows x64/x86 and
  Linux builds, and testing.
- [Architecture Overview](fntech2/ARCHITECTURE.md) — how immutable profiles,
  module boundaries, `q2proto`, filesystem, renderer, and audio fit together.
- [Vanilla-to-Modern Presets & RmlUi Modern UI Plan](fntech2/RMLUI_MODERN_UI.md) —
  planned experience preset ladder (`Vanilla / Purist` through `Ultra`),
  transactional settings engine, and openQ4-inspired RmlUi 6.3 modern UI
  architecture and optimization budgets (`UXLN-04`–`UXLN-07`).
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
