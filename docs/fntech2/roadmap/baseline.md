# Baseline and dependencies

## Pinned upstream and reference baseline

| Source | Role | License / policy | Pinned commit |
| --- | --- | --- | --- |
| [Paril/q2repro](https://github.com/Paril/q2repro) (`rerelease-game`) | Direct engine baseline | GPL-2.0-or-later | `d9b759715e798cdba37200998607152480231850` |
| [res2k/q2proto](https://github.com/res2k/q2proto) | Wire/demo protocol submodule | GPL-2.0-or-later | `17cdce41baa1032dee9e79cfe2f110a90f7b13e8` |
| [themuffinator/fnTech3](https://github.com/themuffinator/fnTech3) | Architecture, docs & tooling model | GPL-2.0-or-later | `0e007edab1cab21a785e3505b11188ab3641eef3` |
| [DarkMatter-Productions/WORR](https://github.com/DarkMatter-Productions/WORR) | Modernization & rendering inspiration | GPL-2.0-or-later | `cae4f51b8c6a6cda5a18419ac54645c0a767adb9` |
| [DarkMatter-Productions/Q2REX](https://github.com/DarkMatter-Productions/Q2REX) | UX & rerelease feature inspiration | Private — reference observation only; no code copied | `daffbeae1c8a1a8f85c8c39fc3fbf12836291f66` |

## Invariants to preserve

All twelve invariants in [`AGENTS.md`](../../../AGENTS.md) apply across every
roadmap track, especially:

- Immutable startup profile selection before filesystem, network, or module
  initialization.
- Engine-only packaging (never redistribute retail data, modules, or
  proprietary runtimes).
- Honest separation of 32-bit x86 (`gamex86.dll` for classic `q2`, `q2-demo`,
  `q2-test`) and 64-bit x64 (`game_x64.dll` for `q2re`) native module
  boundaries.
- Isolated `homedir` handling so runtime probes never mutate retail
  installations or the user's `Saved Games` directory.

## Delivery sequence and dependencies

1. **Stage 1 — Profile & boundary hardening**: `PROF-01` -> `PROF-02` ->
   `PROF-03` + `PROF-04`.
2. **Stage 2 — Initial game compatibility**: `Q2RE-01` (x64) and `Q2CL-01` /
   `Q2DT-01` / `Q2DT-02` (x86) run in parallel once `PROF-02..04` establish
   strict profile boundaries.
3. **Stage 3 — Modernization & expansion**: `REND-01` and `UXLN-01` build on
   the stabilized profile engine, preparing fnTech2 for additional id Tech 2
   titles in future milestones.
