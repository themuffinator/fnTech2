# Bots and runtime navigation

> **Development status:** This document describes the current source tree (`0.1.0` development) and its recorded evidence, not a finished compatibility release. See the [compatibility ledger](../COMPATIBILITY.md).

Part of the [fnTech2 development roadmap](../ROADMAP.md), which carries the summary and the open-task list. This document holds the full checkpoints, acceptance conditions, and evidence; update both together, as [maintaining the roadmap](maintaining.md) describes.

Sources: [`inc/server/bot_api.h`](../../../inc/server/bot_api.h), [`inc/server/bot.h`](../../../inc/server/bot.h), [`src/server/bot_bridge.c`](../../../src/server/bot_bridge.c), `src/bot/`, [`tests/bot_soak_test.py`](../../../tests/bot_soak_test.py), and [`docs/fntech2/ARCHITECTURE.md`](../ARCHITECTURE.md#bots-and-runtime-navigation).

## BOT completion checkpoints

**Estimate: 65%; 0 / 2 tasks closed.** The clean-room runtime Recast/Detour navmesh builder, 3D `VolumeNav`, portal synthesis, `.fnnav` disk cache, and bot brain landed in `ff4d0fb6` behind the narrow `extern "C"` server facade with three passing C++ unit test suites (`bot_core_tests`, `bot_nav_tests`, `bot_combat_tests`). Open: dated soak and p95 qualification records and broad gametype/profile verification.

| Task / state | Completed points and evidence | Remaining completion subpoints |
| --- | --- | --- |
| BOT-01 — Partial | Committed in `ff4d0fb6` with `bot_core_tests`, `bot_nav_tests`, `bot_combat_tests`, `tests/bot_soak_test.py`, and `bot_nav_backend legacy` `.nav` fallback. | Run and record a dated multi-bot headless soak & p95 frame-time qualification report across `q2re` and classic `q2` stock maps (including `.fnnav` cache cold/warm builds, `bot_profile` budget compliance, and malformed/missing map handling). |
| BOT-02 — Not started | Stateless `BotObjective` team-role allocation and trait-stack combat exist in `src/bot/`. | Qualify bot combat, navigation, and objective behavior across CTF, Horde, Co-op, mission packs (`xatrix`, `rogue`, `ctf`), and classic `q2` / `q2-demo` profiles, expose one-click bot count/skill/fill controls in the Start Server menu (`fntech2.menu`), and verify zero interference when bots are disabled. |

## BOT task evidence and acceptance

- [ ] **BOT-01 — P2, qualification: runtime Recast/Detour navigation and bot core soak qualification.**
  Qualify the clean-room runtime navmesh (`src/bot/nav_*.{hpp,cpp}`) and bot brain (`src/bot/bot_*.{hpp,cpp}`) landed in `ff4d0fb6` across both `fntech2.ded` and `fntech2` using `tests/bot_soak_test.py` against legitimate `q2re` (Win64) and classic `q2` (Win32) maps with isolated `.tmp/` home directories. Verify cold and warm `.fnnav` disk cache round-trips, `bot_nav_backend legacy` fallback, zero server crashes/leaks under sustained multi-bot matches, and declared p95 server-frame budgets via `bot_profile`, recording the evidence in a dated `docs/fntech2/` report with `.json` companion.
- [ ] **BOT-02 — P2, qualification and targeted implementation: bot combat, gametype breadth, and classic profile support.**
  Verify and tune bot traversal, hazard recovery, item timing, and team-role objectives across deathmatch, CTF, Freeze Tag, Horde, Co-op, and official mission packs (`xatrix`, `rogue`, `ctf`) on both `q2re` and classic `q2` (`game3_proxy` / `ClientCommand` path). Expose one-click bot count, skill tier, and auto-fill controls directly in the **Start Server** menu (`fntech2.menu`, coordinated with `UXLN-02`) so zero-authoring bots work out of the box without console commands. Confirm zero behavioral or ABI regression in bot-free matches and demos.
