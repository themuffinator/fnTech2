# Maintaining the roadmap

> **Development status:** This document describes the current source tree (`0.1.0` development) and its recorded evidence, not a finished compatibility release. See the [compatibility ledger](../COMPATIBILITY.md).

Rules for keeping the [fnTech2 development roadmap](../ROADMAP.md) accurate, tidy, and contract-verified.

## Layout

- [`ROADMAP.md`](../ROADMAP.md) is the brief index: the progress overview, the category table, the delivery stages, the 1.0 gate summary, and per category a short status, one line per open task, and the closed task IDs. Keep it brief; put no detailed checkpoints, dates, or per-task evidence there beyond its overview figures.
- Each category document in this directory holds that category's completion checkpoints table, the task checkboxes with their exact source entry points and acceptance conditions, and dated evidence links. Record progress there.
- When a task opens, closes, is added, or is renamed, update its category document and its index line together, along with the index's counts. `tests/roadmap_contract_tests.py` (run by `python -m pytest`) fails whenever they disagree or a roadmap link or heading anchor breaks.
- [The road to 1.0](version-1.md) places every open task either in the 1.0 gate or after 1.0. A new task goes after 1.0 unless the project owner places it in the gate; when a gate task closes, update the gate count there and in `ROADMAP.md`. The same contract test fails if an open task is unplaced, duplicated, or has a stale count.
- Keep category headings in `ROADMAP.md` stable because architecture docs, evidence records, and traceability tables link to them.

## Planning authority

The roadmap is the single active development plan for fnTech2. It coordinates outstanding implementation, integration, compatibility, performance, and release work across all nineteen profiles, renderers, platforms, and subsystems while preserving the thirteen architecture invariants in [`AGENTS.md`](../../../AGENTS.md).

- Keep [`COMPATIBILITY.md`](../COMPATIBILITY.md) authoritative for per-profile compatibility gates. Closing a roadmap task does not automatically close a compatibility gate; update the ledger explicitly with the matching evidence level (`Source`, `Unit`, `Build`, `Fixture`, `Live`, `Interop`).
- Keep completed user-visible release history in [`CHANGELOG.md`](../../../CHANGELOG.md), not here. Planned work belongs in the roadmap, not the changelog.
- Put deep investigations, static audits, benchmark reports, and runtime verification logs in dated records (`docs/fntech2/YYYY-MM-DD-<slug>.md` with a sibling `.json` companion) and link them from the owning task. Add newly discovered gaps to the roadmap with a stable ID and acceptance condition instead of creating competing plans.

## How to use this roadmap

- **Stable task IDs**: Once assigned (for example `PROF-01`, `Q2RE-01`, `REND-01`, `PERF-01`), never reuse or renumber a task ID. Split an item into a new ID if implementation is complete while broader hardware or platform qualification stays open.
- **Priorities**:
  - **P0**: Safety, truthful scope, profile isolation, sync/crash fixes, and baseline measurement required by other work.
  - **P1**: Core compatibility, default-on correctness, and primary performance gaps in the initial four profiles (`q2`, `q2-demo`, `q2-test`, `q2re`).
  - **P2**: Modernization (Ironwail-style GPU-driven rendering, supersampling, bots breadth, launcher, accessibility, tools).
  - **P3**: Optional or exploratory work, not a release promise.
- **Task kinds**:
  - **Implementation**: production code is missing or incomplete.
  - **Integration**: code exists in one subsystem/backend and must be connected across shared boundaries.
  - **Qualification**: scoped implementation exists and needs recorded runtime, visual, hardware, or interop evidence.
  - **Measured optimization**: requires a `PERF-01` before/after profile on a declared workload, pixel-parity verification across OpenGL and Vulkan, and an explicit rollback cvar or hardware fallback before promotion.
  - **Decision**: product, licensing, compatibility, or support-tier policy must be settled before code lands.
- **Truthful closure**: A roadmap item closes (`[x]`) only when its acceptance criteria are verified on committed code and recorded in a dated evidence document in `docs/fntech2/` with its `.json` companion. Source inspection, unit tests, and clean builds earn only their demonstrated scope and never substitute for runtime, GPU-timing, or retail-peer evidence.
- **GitHub traceability**: Link GitHub issues and PRs in [traceability.md](traceability.md) to their owning roadmap tasks. A partial commit does not close an issue whose remaining symptoms are unproven.

## Completion estimates

Completion estimates in the dashboard and category checkpoints are engineering judgments of progress toward each category's stated scope, including implementation, integration, and qualification. They are **not measured fractions of effort, support certifications, or release-readiness percentages**. Allow roughly **±10 percentage points** for partial categories.

- `0%` means no committed implementation or baseline acceptance is credited beyond the planned scope (static audits establish problem scope, not implementation progress).
- `100%` means the category's bounded tasks are closed, not that maintenance ends.
- Do not average category percentages into a project total: categories vary widely in size, overlap through dependencies, and include optional work.
- The `Closed` column is exact and verified mechanically by `tests/roadmap_contract_tests.py`; the `Estimate` column is deliberately approximate.
- The `OPT` deferred decisions have no accepted implementation denominator and are excluded from totals.

## Reading and maintaining completion checkpoints

Every category document carries a checkpoint table keyed by its task IDs:

- **Closed**: the task's full selected acceptance scope is verified and recorded.
- **Partial**: useful committed implementation or bounded evidence exists, while remaining acceptance items stay open.
- **Not started**: planned with entry points and acceptance criteria, with no committed implementation credited yet.
- **Decision pending / paused**: awaiting an explicit policy or scope decision before implementation.

Update a task's checkpoint row, category estimate, `ROADMAP.md` index entry/counts, `version-1.md` gate count (if applicable), and linked evidence record together in the same commit. Never close a task merely to align it with an estimated percentage.
