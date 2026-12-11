# Maintaining the fnTech2 roadmap

The roadmap is split into a brief top-level index ([`../ROADMAP.md`](../ROADMAP.md))
and focused category documents under `docs/fntech2/roadmap/`.

## Rules

1. **Stable task IDs**: Once assigned (for example `PROF-01`, `Q2DT-01`,
   `Q2RE-01`), never reuse or renumber a task ID.
2. **Priorities**:
   - **P0**: Safety, truthful scope, profile isolation, and baseline
     measurement.
   - **P1**: Core compatibility for the initial four profiles (`q2`,
     `q2-demo`, `q2-test`, `q2re`).
   - **P2**: Modernization (modular renderer / Vulkan / RT, launcher,
     accessibility, future id Tech 2 titles).
   - **P3**: Optional or exploratory improvements.
3. **Truthful closure**: A roadmap item closes only when its acceptance
   criteria are verified on committed code and recorded in a dated evidence
   document in `docs/fntech2/` with its `.json` companion.
4. **Keep the compatibility ledger authoritative**: Closing a roadmap task does
   not automatically close a compatibility gate in
   [`../COMPATIBILITY.md`](../COMPATIBILITY.md). Update the ledger explicitly
   with the matching evidence level.
