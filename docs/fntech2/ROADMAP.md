# fnTech2 development roadmap

This is fnTech2's brief active development index: where each engineering track
stands and what is still open. Detailed checkpoints, acceptance conditions, and
evidence live under [`roadmap/`](roadmap/foundation.md).

- [Maintaining the roadmap](roadmap/maintaining.md): layout rules, stable task
  IDs, priority definitions, and how to add, update, and close items.
- [Baseline and dependencies](roadmap/baseline.md): behavior and invariants to
  preserve, delivery stages, and upstream/reference pins.
- [Compatibility ledger](COMPATIBILITY.md): authoritative per-profile gate
  matrix, evidence levels, and release sign-off for `q2`, `q2-demo`, `q2-test`,
  and `q2re`.

Status reconciled on 11 December 2026 at initial repository bootstrap.

## Progress overview

| Measure | Result |
| --- | --- |
| Roadmap tasks closed | **1 / 10** (9 open) |
| Categories | 1: 0 complete, 1 partial, 0 not started |
| Profile compatibility gates | Tracked separately in [COMPATIBILITY.md](COMPATIBILITY.md) (no profile has full sign-off) |

| Category | Estimate | Closed | Main remaining work |
| --- | ---: | ---: | --- |
| [Foundation, profiles, and initial games (PROF/COMPAT/MOD)](#foundation-profiles-and-initial-games) | 10% | 1 / 10 | Installation marker probing, strict per-profile protocol & module boundaries, Q2 retail/demo/test ABI & protocol coverage, Q2RE retail verification, modern renderer/Vulkan/RT architecture, launcher & UX |

## Foundation, profiles, and initial games

- **PROF-01** Repository bootstrap, rebrand, version SSOT, and immutable startup profile catalog (`q2`, `q2-demo`, `q2-test`, `q2re`). *P0, done.*
- **PROF-02** Filesystem marker probing and unambiguous `auto` profile detection (classic `pak0.pak`, demo/test signatures, `Q2Game.kpf`). *P0, not started.*
- **PROF-03** Strict per-profile module ABI & architecture boundary checks (`gamex86.dll` vs `game_x64.dll`, `game3_proxy` isolation). *P0, not started.*
- **PROF-04** Profile-scoped `q2proto` protocol admission and handshake separation. *P0, not started.*
- **Q2DT-01** Quake II Test (`q2-test`) retail contract audit and adapter foundation (pre-retail `gamex86.dll`, BSP/MD2/WAL/sound/configstring differences). *P1, not started.*
- **Q2DT-02** Quake II official demo/shareware (`q2-demo`, `3.05`–`3.20`) protocol, archive, and module coverage. *P1, not started.*
- **Q2CL-01** Classic Quake II retail (`q2`) + mission packs (`xatrix`, `rogue`, `ctf`) end-to-end compatibility and bidirectional `3.20` interop. *P1, not started.*
- **Q2RE-01** Quake II Rerelease (`q2re`) retail `game_x64.dll`, campaign/save, demo, and bidirectional KEX interop verification. *P1, not started.*
- **REND-01** Modular renderer boundary and modern rendering/Vulkan/path-tracing track (informed by fnTech3 and WORR). *P2, not started.*
- **UXLN-01** Standalone game discovery launcher, demo browser/overlay, and accessibility UX (informed by fnTech3 and modern id Tech UX best practices). *P2, not started.*

Checkpoints, acceptance criteria, and evidence:
[roadmap/foundation.md](roadmap/foundation.md).
