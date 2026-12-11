# fnTech2 Documentation

fnTech2 is a unified, engine-only source port for id Tech 2 games, built on
[Paril/q2repro](https://github.com/Paril/q2repro) and organized after
[fnTech3](https://github.com/themuffinator/fnTech3). One distribution — one
client (`fntech2`) and one dedicated server (`fntech2.ded`) — selects an
immutable game profile at startup and keeps it for the lifetime of the process.

The initial scope covers **Quake II** (`q2`, including retail releases and
official mission packs), **Quake II Demo** (`q2-demo`, all official shareware
and demo versions), **Quake II Test** (`q2-test`, October 1997 pre-release),
and **Quake II Rerelease** (`q2re`). **No profile has full compatibility
sign-off yet.** Check the [compatibility ledger](fntech2/COMPATIBILITY.md) for
observed evidence and open gates.

## Player guides

- [Getting Started](GETTING_STARTED.md) — installing, choosing a profile,
  setting `basedir` and `homedir`, console basics, and dedicated servers.
- [Games Guide](GAMES.md) — `q2`, `q2-demo`, `q2-test`, and `q2re`
  requirements, native module architecture notes, and current compatibility
  status.

## Building, releasing, and maintaining

- [Build Guide](../BUILD.md) — toolchains, Meson options, Windows x64/x86 and
  Linux builds, and testing.
- [Architecture Overview](fntech2/ARCHITECTURE.md) — how immutable profiles,
  module boundaries, `q2proto`, filesystem, renderer, and audio fit together.
- [Compatibility Ledger](fntech2/COMPATIBILITY.md) — unified goal, evidence
  levels, per-profile gate matrices, and release sign-off rules.
- [Development Roadmap](fntech2/ROADMAP.md) — active engineering tracks and
  checkpoints under [`docs/fntech2/roadmap/`](fntech2/roadmap/foundation.md).
- [Releasing Guide](fntech2/RELEASING.md) — versioning, changelog rules, and
  ordinary draft releases.
- [Changelog](../CHANGELOG.md) — reviewed user-visible history.
- [Mission and Contributor Rules](../AGENTS.md) — architecture invariants,
  evidence standards, reference pins, and runtime-test safety.
- [Credits](../CREDITS.md) and [Third-Party Notices](../THIRD_PARTY_NOTICES.md).

## Dated evidence records

- [2026-12-11 Bootstrap baseline](fntech2/2026-12-11-bootstrap-baseline.md)
  ([JSON](fntech2/2026-12-11-bootstrap-baseline.json)) — pinned `q2repro` /
  `q2proto` / `WORR` / `Q2REX` / `fnTech3` baseline, initial profile scaffold,
  and build/test verification.

## Inherited upstream documentation

Upstream `Q2PRO` / `q2repro` manuals remain under `doc/` (`doc/client.asciidoc`,
`doc/server.asciidoc`) and [`BUILDING.md`](../BUILDING.md) for historical
reference. They describe upstream lineage, not fnTech2's compatibility claims.
