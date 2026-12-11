# Foundation, profiles, and initial games

Detailed tasks for fnTech2's initial milestone: turning the `q2repro` baseline
into a profile-driven id Tech 2 engine supporting Quake II (retail, mission
packs, all official demos, and `q2test`) and Quake II Rerelease.

## PROF-01 — Bootstrap, rebrand, version SSOT, and profile catalog (P0)

- [x] Clone `Paril/q2repro` (`d9b75971`) with `q2proto` (`17cdce41`), configure
  `origin` (`themuffinator/fnTech2`) and read-only `upstream` remote.
- [x] Establish `version/fntech2_version.h`, `scripts/fntech2_meta.py`,
  `scripts/generate_docs.py`, generated `README.md` and `.install/README.html`.
- [x] Add `AGENTS.md`, `BUILD.md`, `CHANGELOG.md`, `CREDITS.md`,
  `THIRD_PARTY_NOTICES.md`, `docs/`, compatibility ledger, and roadmap.
- [x] Add immutable `com_gameProfile` catalog (`q2`, `q2-demo`, `q2-test`,
  `q2re`), `gameList`, `homedir` isolation fix, and automated C/Python tests.
- Evidence: [2026-12-11 bootstrap baseline](../2026-12-11-bootstrap-baseline.md).

## PROF-02 — Installation marker probing & `auto` profile detection (P0)

- [ ] Measure deterministic pak/KPF markers (entry sizes and CRCs) across
  legitimate retail Q2 (`3.05`–`3.20`), official Q2 demos (`3.05`–`3.20`),
  `q2test`, and `q2re` (`Q2Game.kpf`).
- [ ] Implement `Com_ProbeGameProfileMarkers` so `+set com_gameProfile auto`
  resolves unambiguous installations and rejects mixed/contradictory folders
  with an actionable error.
- [ ] Add unit tests over synthetic `.pak`/`.kpf` fixtures covering valid,
  ambiguous, and corrupted archives.

## PROF-03 — Profile-scoped module ABI & architecture boundary checks (P0)

- [ ] Scope `GameDll_Load`, `game3_proxy`, and `cgame` loading strictly to the
  active profile's allowed ABI (`q2` / `q2-demo` / `q2-test` vs `q2re`).
- [ ] Emit clear diagnostics when host CPU architecture mismatches a retail
  installation's DLL (e.g. `gamex86.dll` on x64 or `game_x64.dll` on x86).
- [ ] Ensure `q2re` never silently falls back to classic `game` DLLs and `q2`
  never silently loads `game_x64.dll`.

## PROF-04 — Profile-scoped `q2proto` admission & handshake separation (P0)

- [ ] Bind client and server accepted `q2proto` protocol sets directly to the
  active profile (`q2`: `34`/`35`/`36`/legacy demos; `q2re`: `1038`/`2022`/`2023`;
  `q2-demo` and `q2-test`: their measured protocols).
- [ ] Prevent cross-profile demo playback and network admission; add unit tests.

## Q2DT-01 — Quake II Test (`q2-test`) retail contract audit & support (P1)

- [ ] Measure `E:\Games\Q2TEST` (`q2test.exe`, `gamex86.dll`, `baseq2/pak0.pak`):
  `GetGameAPI` version/table layout, entity/player state sizes, BSP/MD2/WAL/PCX
  format details, and sound/configstring layout.
- [ ] Implement isolated `q2-test` boundary adapter without altering `q2` or
  `q2re` contracts.
- [ ] Verify Windows x86 `q2-test` gameplay, saves, demos, and screenshots.

## Q2DT-02 — Quake II Demo (`q2-demo`, all versions) support (P1)

- [ ] Catalog official Quake II demo/shareware versions (`3.05`, `3.12`, `3.14`,
  `3.19`, `3.20`), protocols (`26`–`34`), `pak0.pak` markers, and `gamex86.dll`
  ABIs.
- [ ] Extend protocol and demo playback coverage across every demo version and
  verify malformed-input handling.

## Q2CL-01 — Classic Quake II (`q2`) & mission pack compatibility (P1)

- [ ] Verify Windows x86 retail `gamex86.dll` across `baseq2`, `xatrix`,
  `rogue`, and `ctf`.
- [ ] Verify retail `3.20` savegame round-trip, demo playback/recording, and
  bidirectional client/server network play against retail `quake2.exe`.

## Q2RE-01 — Quake II Rerelease (`q2re`) compatibility verification (P1)

- [ ] Verify Windows x64 retail `game_x64.dll` (`GetGameAPI` + `GetCGameAPI`),
  `Q2Game.kpf`, `mapdb.json`, `.nav`, MD5 models, KFont, and weapon wheel.
- [ ] Verify campaign play, saves, KEX demos (`2022`), and bidirectional
  multiplayer interoperability with retail `quake2ex_steam.exe`.

## REND-01 — Modular renderer boundary, Vulkan & path tracing (P2)

- [x] Introduce a clean pluggable in-process `refexport_t` renderer ABI
  (`opengl` + dynamic `VK_NO_PROTOTYPES` `vulkan`, adapted from WORR `cae4f51b`
  GPL-2.0-or-later) with live `r_renderer` switching, Video Setup selector,
  bidirectional `gl_*`/`vk_*` cvar synchronization, and automatic OpenGL
  fallback on Windows x64, Windows x86, and Linux.
- [x] Bring OpenGL and Vulkan renderers to non-regressive parity (MD2/MD3/MD5,
  logical `.wal`/`.pcx` override dimensions, classic planar `gl_shadows` +
  dynamic shadow maps, bloom/HDR/color correction/DOF/CRT, `common/aspect.h`
  UI/FOV scaling, PNG/JPG/TGA/`quakeXXX` screenshots) with automated C/Python
  tests and windowed screenshot parity probes across `q2re` and classic `q2`.
  Evidence: [2026-12-11 Vulkan renderer parity](../2026-12-11-vulkan-renderer-parity.md).
- [ ] Evaluate optional Vulkan hardware path-tracing backend as a separate
  future milestone.

## UXLN-01 — Launcher, demo browser & quality-of-life UX (P2)

- [ ] Add an optional SDL3 + Dear ImGui game discovery launcher mirroring
  `fnTech3-launcher` (Steam, GOG, Microsoft Store, and local folders validated
  through `Com_ProbeGameProfileMarkers`).
- [ ] Design independently authored quality-of-life improvements inspired by
  `fnTech3` and modern id Tech UX best practices (demo playback controls,
  chat/accessibility wrapping, widescreen/HUD polish, entity editor).
