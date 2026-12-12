# AGENTS.md

## Mission

fnTech2 is a unified modern source port for id Tech 2 games: one engine
distribution whose shared client and dedicated-server binaries select the
installed game profile at startup. It is the id Tech 2 counterpart to
[fnTech3](https://github.com/themuffinator/fnTech3), built on
[q2repro](https://github.com/Paril/q2repro) (which descends from
[Q2PRO](https://github.com/skullernet/q2pro) and id Software's GPL Quake II
release) and informed by architectural, UX, and compatibility insights from
[WORR](https://github.com/DarkMatter-Productions/WORR).

The initial game scope is:

- **Quake II** (`q2` / `quake2`) — original retail Quake II (`3.05` through
  `3.20` / `3.21`) and its official mission packs and mods (`xatrix` — *The
  Reckoning*, `rogue` — *Ground Zero*, `ctf` — *Threewave CTF*).
- **Quake II Demo** (`q2-demo` / `q2demo`) — all official Quake II shareware
  and demo releases (`3.05` through `3.20`, including early demo protocol `26`
  through retail protocol `34`, demo `pak0.pak`, and demo game modules).
- **Quake II Test** (`q2-test` / `q2test`) — the October 1997 pre-release
  Quake II technology test (`q2test.exe`, `baseq2/pak0.pak`, pre-retail
  `gamex86.dll`, and pre-retail asset/wire contracts).
- **Quake II Rerelease** (`q2re` / `quake2re`) — the 2023 Nightdive / id
  Software remaster (`rerelease/`, `Q2Game.kpf`, `game_x64.dll` server/client
  game APIs, `mapdb.json`, `.nav`, MD5 models, KFont, weapon wheel, and
  KEX/Q2REPRO protocols).

All registered profiles are accessible in every build, including release builds.
Never gate a game behind a development flag or compatibility warning. Keep each
profile's actual module ABI, architecture, installation, and host-platform
checks: availability does not establish complete compatibility or make a
32-bit Windows module loadable in a 64-bit process (or vice versa). Describe
incomplete support honestly in the launcher, player guides, and compatibility
ledger.

Never mark a GitHub release as a prerelease. Create ordinary draft releases for
review, then publish them as ordinary releases. Compatibility evidence and known
limitations are recorded independently of the GitHub release status.

The initial unified goal is not complete until `q2`, `q2-demo`, `q2-test`, and
`q2re` pass their applicable module ABI, network, demo, filesystem, asset,
renderer, audio/input, gameplay, savegame, and live-interoperability gates in
[`docs/fntech2/COMPATIBILITY.md`](docs/fntech2/COMPATIBILITY.md).

Do not describe fnTech2 as fully compatible while any required gate remains
open. Source inspection, unit tests, and a successful build are valuable
evidence, but they are not substitutes for runtime or bidirectional interop
evidence.

## Architecture invariants

1. Select exactly one game profile before filesystem startup, protocol setup,
   config selection, module loading, Steam/GOG/Xbox discovery, or other
   compatibility-sensitive work.
2. Profile selection is immutable for the process lifetime. Accept an explicit
   profile override (`+set com_gameProfile <key>`) or unambiguous installation
   evidence; reject unknown, missing, contradictory, or mixed-game evidence
   with an actionable error.
3. A profile owns a coherent contract set: executable identity, search paths,
   archive ordering (`.pak`, `.pkz`, `.kpf`), config names, module APIs and
   layouts, protocols (`q2proto` families), demos, savegames, asset formats,
   renderer contracts, and optional online services. Never mix contracts from
   different profiles through independent cvars. Legacy `com_rerelease` is
   bridged into startup profile selection and locked read-only once activated.
4. Keep engine-internal types separate from external contracts. Freeze exact
   classic Q2 (API v3, `game3_proxy` / `game3_convert`), Q2 demo/test, and Q2RE
   (`GetGameAPI` / `GetCGameAPI`) wire and module POD layouts and marshal at
   the boundary; do not expose one profile's expanded structures to another
   profile's native modules or packets.
5. Preserve exact import/export table layouts, structure sizes and offsets,
   scalar/coordinate encodings, configstring index ranges, delta-field order,
   and protocol negotiation for the selected profile.
6. Retail and official release evidence is authoritative for each profile:
   original retail Quake II (`3.05`–`3.20`), official Q2 demos, pre-release
   `q2test`, and retail Quake II Rerelease (`quake2ex_steam.exe` / KEX
   behavior). Keep retail observations distinct from source-port comparison
   evidence (`q2repro`, `Q2PRO`, `WORR`).
7. Preserve working renderer, audio, platform, packaging, tooling, performance,
   and diagnostics unless profile evidence requires a narrowly scoped change.
8. fnTech2 is engine-only. Do not redistribute retail game data, maps, models,
   sounds, music, `Q2Game.kpf`, proprietary runtimes (such as PlayFab or Steam
   DLLs), or retail game modules. Optional bundled reference game builds
   (`build-game`, `build-rerelease-game`) are opt-in developer targets and are
   excluded from engine-only release packages. Compatibility is exercised with
   user-supplied legitimate installations.
9. Respect native-module architecture boundaries honestly. Original retail
   Quake II, mission packs, official demos, and `q2test` ship 32-bit Windows
   x86 modules (`gamex86.dll`), whereas retail Quake II Rerelease ships 64-bit
   Windows x64 modules (`game_x64.dll`). Every build and compatibility record
   must state its target architecture and native-module capability plainly; a
   64-bit build cannot load 32-bit `gamex86.dll` directly and a 32-bit build
   cannot load 64-bit `game_x64.dll` directly without an explicitly validated
   boundary.
10. Optional online services must fail honestly. Never synthesize Steam
    authentication, PlayFab lobbies, ownership, Workshop, statistics, or
    service success.
11. Support each game on fnTech2's own modern feature set, never on a copy of
    its retail engine. Retail evidence is authoritative for what a profile must
    honour: module ABIs, wire and demo formats, saves, file and asset formats,
    archive precedence, gameplay-visible behaviour and timing, and the data a
    module or asset hands the engine. It is not authoritative for how the engine
    presents that data. Modern rendering (OpenGL, future Vulkan and path
    tracing), spatial OpenAL audio/reverb, input, widescreen/HUD adaptation,
    console, and diagnostics adopt fnTech2's shared systems wherever they apply;
    retail-exact presentation may remain as an explicit, documented option,
    never as a default that disables engine features. Record any feature that
    cannot apply to a profile in that profile's evidence.
12. fnTech2 must replace each game's retail engine, client and dedicated server
    alike. Every game plays fully and performs well: its modules, levels, saves,
    demos, menus, input, and gameplay work as expected, and its servers and
    clients interoperate with retail peers in both directions where the game
    supports networking. Do not reproduce obsolete disc/copy-protection checks,
    dead online services, or incidental retail output (pixel-identical frames,
    rounding, debug or never-read cvars) unless a module, peer, file, or player
    depends on it; record accepted differences once with their rationale rather
    than keeping them as open gaps.
13. Cater seamlessly to all systems and never lock any user out. Keep every
    engine feature portable across operating systems (Windows, Linux, macOS),
    architectures (32-bit and 64-bit, x86/x64/ARM), GPU vendors and tiers
    (integrated to discrete, OpenGL and optional Vulkan), audio backends,
    memory footprints, display aspect ratios, and refresh rates. Grow buffers
    and pools dynamically on demand rather than demanding excessive fixed RAM,
    avoid mandatory bleeding-edge GPU or audio extensions, and ensure every
    optional enhancement (Vulkan, shadowmaps, EFX reverb, external codecs,
    overbright, fog, dithering, high-refresh interpolation) degrades cleanly
    without breaking gameplay or excluding lower-spec or older systems.

## Evidence and non-regression

- Record observed facts separately from inferences. Pin compatibility-sensitive
  constants to a source, fixture, packet transcript, module probe, or retail
  observation.
- Keep a record's machine-readable companion beside it in `docs/fntech2/`, named
  like the record with a `.json` extension, not in a subfolder.
- Validate malformed input, bounds, partial initialization, shutdown, path
  containment, and fallback behavior alongside the happy path.
- Compare every compatibility change against all affected profiles where the
  subsystem is shared. A correction for `q2re` must not silently alter `q2`,
  `q2-demo`, or `q2-test`, and vice versa.
- Use the evidence levels and gate ledger in
  [`docs/fntech2/COMPATIBILITY.md`](docs/fntech2/COMPATIBILITY.md). Update it
  when a gate gains evidence or a new blocker is found.
- Full-compatibility evidence requires profile-appropriate clean builds, the
  complete automated suite, legitimate module/asset probes, demo playback,
  save/load verification, and bidirectional client/server interoperability where
  applicable. Record executable identity, commit, platform, architecture,
  profile, command line, fixture/installation identity, and outcome without
  committing proprietary inputs or credentials.
- Changes must remain robust and portable across supported Windows and Linux
  build paths. Platform- and architecture-specific restrictions must be explicit
  rather than hidden behind the current development environment.

## Reference repositories and assets

- [Paril/q2repro](https://github.com/Paril/q2repro) (`rerelease-game` branch) —
  upstream engine baseline, pinned at
  `d9b759715e798cdba37200998607152480231850` (GPL-2.0-or-later). Configured as
  read-only `upstream` remote (`push` disabled).
- [res2k/q2proto](https://github.com/res2k/q2proto) — wire and demo protocol
  library submodule, pinned at `17cdce41baa1032dee9e79cfe2f110a90f7b13e8`
  (GPL-2.0-or-later). Keep upstream-clean unless a documented fnTech2 protocol
  extension or fix is required.
- `E:\Repositories\WORR`
  ([DarkMatter-Productions/WORR](https://github.com/DarkMatter-Productions/WORR))
  — GPL-2.0-or-later `q2repro`-derived engine reference and inspiration
  (pinned at `cae4f51b8c6a6cda5a18419ac54645c0a767adb9`). Useful for Vulkan /
  path-tracing renderer architecture, C++ modernization, packaging, and
  rerelease UX ideas. Any incorporated code must be reviewed for scope and
  attributed in `CREDITS.md` and `THIRD_PARTY_NOTICES.md`.
- `E:\Repositories\fnTech3`
  ([themuffinator/fnTech3](https://github.com/themuffinator/fnTech3)) — sister
  id Tech 3 unified engine, pinned at
  `0e007edab1cab21a785e3505b11188ab3641eef3` (GPL-2.0-or-later). Reference for
  unified profile architecture, compatibility ledger discipline, documentation
  generation, release workflow, launcher, and renderer/audio patterns.
- Local legitimate installations (read-only — never write to them):
  - `C:\Program Files (x86)\Steam\steamapps\common\Quake 2` (retail Quake II
    classic + `rerelease/` Quake II Rerelease installation).
  - `E:\Games\q2Clean` and `E:\Games\Quake2` (classic Quake II installations
    and mission packs).
  - `E:\Games\Q2TEST` (October 1997 pre-release `q2test` installation).
  - `E:\_SOURCE\_CODE\` and `E:\_SOURCE\_ASSETS\` (reference sources and
    extracted reference assets; never commit anything from these paths).

## Licensing, compliance, and external code

fnTech2 is strictly `GPL-2.0-or-later` and must stay as legally and license
compliant as is reasonably and practically possible:

- **No reverse-engineered or proprietary engine content**: Never use,
  reference, link, credit, or incorporate code, data structures, or
  implementation details from private or unlicensed repositories, leaked or
  proprietary source code, or reverse-engineered/decompiled proprietary engines
  (including the KEX engine).
- **Permitted compatibility sources**: Build exclusively on GPL-compatible
  public open-source baselines (`q2repro`, `Q2PRO`, `q2proto`, `WORR`,
  `fnTech3`), published game/mod SDKs and public documentation, and lawful
  black-box interoperability observation of user-supplied retail installations
  (observable wire traffic, archive/file formats, exported module interfaces,
  and runtime behavior).
- Before incorporating external code, verify that its license is compatible
  with the repository's `GPL-2.0-or-later` license. Preserve original license
  headers and provenance comments.
- Credit incorporated or adapted work in `CREDITS.md` and, where appropriate,
  `THIRD_PARTY_NOTICES.md`, with an embedded link to the original source.
- Treat reference observations differently from incorporated implementation
  text. Document which kind of use occurred.

## Repository workflow

- Prefer small compatibility slices: profile/identity, filesystem/archives,
  module ABI, live wire codec, demos, savegames, assets, renderers,
  audio/input, then optional services.
- Treat module ABI, networking, demos, savegames, filesystem/archive ordering,
  Steam/GOG/Xbox discovery, and asset parsing as compatibility-sensitive by
  default.
- Keep `.install/` deterministic (only `.install/.gitignore` and generated
  `.install/README.html` are tracked), use `.tmp/` for disposable investigation
  and test-home output, and keep agentic work files under `.agents/temp/`. Never
  stage retail or proprietary files in the repository.
- Meson `subprojects/*.wrap` files own bundled dependency fallbacks. Do not
  vendor private in-tree copies of third-party libraries.
- Rebrand project-owned names and outputs (`fnTech2`, `fntech2`, `fntech2.ded`,
  `fntech2config.cfg`, `fntech2.menu`) while preserving compatibility-bound
  filenames, API symbols, protocol tokens, and legacy aliases where required.
- Update `version/fntech2_version.h` first for fnTech2 version changes.
  `version.py` reads `version/fntech2_version.h` so Meson, Windows resources,
  C code, and generated docs stay aligned from one source of truth.
- `README.md` and `.install/README.html` are generated. Edit
  `docs/templates/README.md.in`, `docs/templates/install-readme.html.in`, and
  `version/fntech2_version.h`, then run `python scripts/generate_docs.py`.
  Editing either output directly is overwritten by the next run and fails
  `tests/generate_docs_tests.py`.
- Keep player documentation in step with the ledger. When a profile's status,
  build option, or feature scope changes, update [`docs/GAMES.md`](docs/GAMES.md),
  [`BUILD.md`](BUILD.md), [`docs/fntech2/ARCHITECTURE.md`](docs/fntech2/ARCHITECTURE.md),
  and the README templates.

## Stable test executable paths

- Reuse executable paths across runtime tests so Windows Firewall permissions
  remain useful. Rebuild in place; do not create a new executable name or launch
  directory for each task, timestamp, game profile, or run.
- Use stable Meson preset build directories:
  - `meson/build/win64-dev/fntech2.exe` and `meson/build/win64-dev/fntech2.ded.exe`
    for Windows x64 builds (`q2re` and 64-bit development).
  - `meson/build/win32-dev/fntech2.exe` and `meson/build/win32-dev/fntech2.ded.exe`
    for Windows x86 builds (classic `q2`, `q2-demo`, `q2-test` 32-bit retail
    `gamex86.dll` compatibility).
- Isolate each test's writable configuration, saves, logs, and captures under
  `.tmp/<task>/` using `+set homedir <path>` and `+set basedir <path>`; never
  write into retail game installations or the user's `Saved Games` directory.

## Runtime-test safety

- Never launch a game fullscreen unless the user has explicitly allowed
  fullscreen for that specific test. Force windowed mode with
  `+set vid_fullscreen 0`.
- Never control, inject, capture, or hijack mouse or keyboard input without
  explicit, narrowly scoped permission for that action.
- Never use operating-system screen capture to validate id Tech rendering. Use
  the engine's registered `screenshot` command and validate the image written
  from the render target.
- Prefer the cheapest probe that establishes the needed fact (for example
  `fntech2.ded` headless probes or C/Python unit tests).

## Task completion

At the end of each task, report unrelated issues discovered during the work,
even when they are outside the requested scope.
