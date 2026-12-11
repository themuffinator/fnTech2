# fnTech2 Changelog

Reviewed, user-visible changes to fnTech2. Add changes under **Unreleased** as
they land; freeze them into a dated release entry before tagging. Released
entries are retained.

fnTech2 starts at **0.1.0**. Upstream `q2repro` and `Q2PRO` revisions and
release notes are historical upstream lineage, not fnTech2 release history. See
the [release guide](docs/fntech2/RELEASING.md) for versioning and publication
rules.

## [Unreleased]

### Highlights

- Bootstrap **fnTech2** (`0.1.0`) from pinned
  [Paril/q2repro](https://github.com/Paril/q2repro) (`d9b75971`) with
  [res2k/q2proto](https://github.com/res2k/q2proto) (`17cdce41`), structured as
  the id Tech 2 counterpart to [fnTech3](https://github.com/themuffinator/fnTech3)
  ([record](docs/fntech2/2026-12-11-bootstrap-baseline.md)).
- Introduce the immutable startup game profile catalog and selection boundary
  (`com_gameProfile`, `gameList`) covering Quake II (`q2`), Quake II Demo
  (`q2-demo`), Quake II Test (`q2-test`), and Quake II Rerelease (`q2re`),
  activated before filesystem initialization and locked read-only for the
  process lifetime.
- Preserve explicit `+set homedir` isolation on Windows so rerelease auto-home
  discovery never overwrites an explicitly configured writable home directory.
- Rebrand engine executables and metadata (`fntech2`, `fntech2.ded`,
  `fntech2config.cfg`, `fntech2.menu`, `version/fntech2_version.h`), gate
  bundled game libraries behind opt-in Meson options (`build-game`,
  `build-rerelease-game`) for engine-only default builds, and add generated
  documentation, compatibility ledger, roadmap, and automated C/Python unit
  tests.
