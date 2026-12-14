# AGENTS.md

## Mission

fnTech2 is a unified, modern, everything-to-everyone source port for the
**id Tech 2 lineage**: one engine distribution whose shared client (`fntech2`),
dedicated server (`fntech2.ded`), and desktop launcher (`fntech2-launcher`)
select the installed game profile at startup and appeal equally to every player
cohort — from 1996–1998 software/retro-hardware purists and low-power/32-bit
systems to competitive multiplayer/speedrun players, modern desktop/handheld
remaster enthusiasts, modders, and server operators — without forcing anyone
to compromise between retail authenticity and modern capabilities.

It is the id Tech 2 counterpart to
[fnTech3](https://github.com/themuffinator/fnTech3), built on
[q2repro](https://github.com/Paril/q2repro) (which descends from
[Q2PRO](https://github.com/skullernet/q2pro) and id Software's GPL Quake II
release), informed by [WORR](https://github.com/DarkMatter-Productions/WORR),
and currently spans twenty-two registered profiles across nineteen id Tech 2
titles (with room to grow cleanly over time):

- **Quake & Hexen II family (id Tech 2 / Quake engine lineage)**:
  - **Quake** (`q1` / `quake` / `quake1` / `id1`) — original retail Quake
    (`1.06`–`1.09`), official mission packs (*Scourge of Armagon* `hipnotic`,
    *Dissolution of Eternity* `rogue`), community mega-maps/mods (*Arcane
    Dimensions*, `BSP2`/`BSPX`/`LIT2`, FTE v7 QuakeC, `EXT_CSQC`,
    `effectinfo.txt`), and NetQuake Protocols `15`/`666`/`999`.
  - **Quake Rerelease** (`q1re` / `quake1re`) — 2021 Nightdive / id Software
    *Quake* remaster (`QuakeEX.kpf`, *Dimension of the Past* `dopa`,
    *Dimension of the Machine* `mg1`, localization, and toggleable MD5 models).
  - **QuakeWorld** (`qw` / `quakeworld` / `qworld` / `qwcl` / `qwsv`) — id
    Software's internet multiplayer Quake expansion (`qw/` layered over `id1/`,
    `qwprogs.dat` CRC `54730` QuakeC VM, Protocol `28` UDP `27500`, client-side
    `QW_PlayerMove` prediction, `.pcx` skins, QW scoreboard, `.qwd`/`.mvd`
    demos, and bidirectional Protocol `28` peer interoperability).
  - **Hexen II** (`hexen2` / `hx2`) — Raven Software's *Hexen II* (`data1`),
    *Portal of Praevus* (`portals`), Hexen II Demo, 8-hull BSP29, `RAPO` v50,
    HexenC VM (`progs.dat`/`progs2.dat`), hub persistence, and Protocols
    `18`/`19`.
  - **HexenWorld** (`hw` / `hexenworld` / `h2w` / `hwcl` / `hwsv`) — Raven
    Software's 1998 internet multiplayer expansion for *Hexen II* (`hw/` +
    optional `portals/` layered over `data1/`, `hwprogs.dat` 5 official CRCs
    HexenC VM with 121 builtins, Raven static Huffman Protocol `24`/`25`/`26`
    UDP `26950`, 8-byte `hw_netchan_t`, 6-hull `HW_PlayerMove`, Siege mode &
    6th *Dwarf* class, HW Rankings scoreboard, and 28-byte usercmd `.qwd`
    demos).
- **Quake II core & official releases**:
  - **Quake II** (`q2` / `quake2`) — original retail Quake II (`3.05` through
    `3.20`/`3.21`), official mission packs (`xatrix` — *The Reckoning*,
    `rogue` — *Ground Zero*, `ctf` — *Threewave CTF*), commercial expansions
    (*Zaero*, *Juggernaut: The New Story*), and classic community mods/maps.
  - **Quake II Demo** (`q2-demo` / `q2demo`) — all official Quake II shareware
    and demo releases (`3.05` through `3.20`, protocols `26`–`34`).
  - **Quake II Test** (`q2-test` / `q2test`) — the October 1997 pre-release
    Quake II technology test (`q2test.exe`, `baseq2/pak0.pak`, pre-retail
    `gamex86.dll`, Protocol `25` demos, and retail classic saves).
  - **Quake II Rerelease** (`q2re` / `quake2re`) — the 2023 Nightdive / id
    Software remaster (`rerelease/`, `Q2Game.kpf`, `game_x64.dll` server/client
    APIs, all five campaigns including *Call of the Machine* and *Quake II 64*,
    `mapdb.json`, `.nav`, MD5 models, KFont, weapon wheel, and KEX/Q2REPRO
    protocols).
  - **KMQuake2 / Lazarus** (`kmq2` / `kmquake2` / `lazarus`) — general KMQuake2
    `0.20`–`0.21` and *Lazarus* campaigns and mods (`kmq2gamex64`/`kmq2gamex86`
    via generalized `kmq2_proxy`, `.pk3` + `basegame`..`basegame3`, zlib
    `.savz`, `scripts/*.arena` + `levelshots/`, and generalized OpenGL/Vulkan
    world & model `.script` material shaders).
- **Commercial id Tech 2 licensees**:
  - **SiN / SiN Gold** (`sin` / `singold`) — Ritual Entertainment's 1998 *SiN*
    and *Wages of Sin* (`2015`), `.sin` (`SPAK`/`SRPK`), `RBSP` v1, `.swl`,
    `SDEF`/`SBM`/`SAM`, `.mus`, and `GetGameApi` v13/v14 (`sin_proxy`).
  - **Heretic II** (`heretic2` / `htic2`) — Raven Software's 1998 *Heretic II*
    (`Htic2-*.pak`, `.m8`/`.m32`/16-node `.fm`/`.smk`, clean-room `quake2.dll`
    shim + 77-import `heretic2_proxy`, third-person camera, Protocol `51`).
  - **Kingpin: Life of Crime** (`kingpin` / `kp`) — Xatrix Entertainment's 1999
    *Kingpin* (`main/`, `IDPX` v4 MDX multi-subobject actors, Retail & 1999
    Demo `kingpin_proxy`, Protocol `31`/`32`).
  - **John Romero's Daikatana** (`daikatana` / `dk`) — Ion Storm's 2000
    *Daikatana* (`data/`, 72-byte compressed PAK, `IBSP` v41, `DKMD` v1/v2,
    WAL v3, IMA ADPCM, architecture-neutral clean-room GPL runtime).
  - **Soldier of Fortune** (`sof`) — Raven Software's 2000 *Soldier of Fortune*
    (`base/`, `IBSP` v46, `.ghb` GHOUL models, `.adp` audio, `.m32`/`.ifl`,
    architecture-neutral clean-room `GetSoFGameAPI` runtime).
  - **Anachronox** (`anachronox` / `anox`) — Ion Storm's 2001 *Anachronox*
    (`anoxdata/`, 11 `ADAT` v9 `.dat` archives, `IBSP` v38, `MD2` v15/`MDA1`,
    `ATD1`, architecture-neutral clean-room RPG runtime).
- **Standalone indie, KMQuake2 & community titles**:
  - **Gravity Bone** (`gravitybone` / `gb`) and **Thirty Flights of Loving**
    (`tfol`) — Blendo Games' KMQuake2 single-player titles (`kmq2_proxy`,
    `.pk3`, `.roq`, `.script` materials).
  - **AQtion** (`aqtion` / `aq2`), **D-Day: Normandy** (`dday`), and **Digital
    Paint: Paintball 2** (`paintball2` / `pb2`) — standalone multiplayer id
    Tech 2 FPS titles (`action/`, `dday/`, `pball/` with `SKM1`+`SKP` and
    `hr4/`).
  - **UFO: Alien Invasion** (`ufoai` / `ufo`) — standalone GPL 2.5 turn-based
    tactical strategy & global defense campaign (`base/0*.pk3`, BSP v78 RMA,
    `R_Mesh3D` OpenGL/Vulkan bridge, API v10 `base/game.dll`, TCP Protocol
    `18`).

All twenty-two registered profiles are accessible in every build, including
release builds. Never gate a game behind a development flag or compatibility
warning. Keep each profile's actual module ABI, architecture, installation, and
host-platform checks: availability does not establish complete compatibility or
make a 32-bit Windows module loadable in a 64-bit process (or vice versa).
Describe incomplete support honestly in the launcher, player guides, and
compatibility ledger.

Never mark a GitHub release as a prerelease. Create ordinary draft releases for
review, then publish them as ordinary releases. Compatibility evidence and known
limitations are recorded independently of the GitHub release status.

The `1.0` core milestone is not complete until `q2`, `q2-demo`, `q2-test`, and
`q2re` pass their applicable gates across Windows (x64 + x86) and Linux x64,
and the broader unified id Tech 2 goal is not complete until every registered
profile passes its applicable module ABI, network, demo, filesystem, asset,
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
3. A profile owns a coherent contract set: executable identity, base directory,
   search paths, archive ordering (`.pak`, `.pkz`, `.pk3`, `.kpf`, `.sin`,
   `DKPAK`, `ADAT` `.dat`), config names, module APIs and layouts, protocols
   (`q2proto` and profile-specific wire/demo codecs), demos, savegames, asset
   formats, renderer contracts, and optional online services. Never mix
   contracts from different profiles through independent cvars. Legacy
   `com_rerelease` is bridged into startup profile selection and locked
   read-only once activated.
4. Keep engine-internal types separate from external contracts. Freeze exact
   wire and module POD layouts for every native boundary — classic Q2 /
   AQtion / D-Day / Paintball 2 (`game3_proxy` / `game3_convert`), Q2Test
   (`q2test_proxy`), Q2RE (`GetGameAPI` / `GetCGameAPI`), KMQuake2 / Blendo
   (`kmq2_proxy`), Kingpin (`kingpin_proxy`), SiN (`sin_proxy`), Heretic II
   (`heretic2_proxy` + `quake2.dll` shim), UFO:AI (`GAME_API_VERSION = 10`),
   and bytecode/built-in runtimes (`q1`/`q1re`/`qw` QuakeC, `hexen2`/`hw` HexenC,
   `daikatana`, `anachronox`, `sof`) — and marshal at the boundary; do not
   expose one profile's expanded structures to another profile's native modules
   or packets.
5. Preserve exact import/export table layouts, structure sizes and offsets,
   scalar/coordinate encodings, configstring index ranges, delta-field order,
   and protocol negotiation for the selected profile.
6. Retail and official release evidence is authoritative for each profile's
   contracts across every supported title (original retail Quake & Quake II
   releases, mission packs, official demos, pre-release `q2test`, retail
   licensees, official standalone builds, and 2021/2023 Nightdive rereleases).
   Keep retail observations distinct from source-port comparison evidence
   (`q2repro`, `Q2PRO`, `WORR`, `Yamagi`, `KMQuake2`, `QuakeSpasm`, `Ironwail`,
   `FTEQW`, `fnTech3`, `openQ4`).
7. Preserve working renderer, audio, platform, packaging, tooling, performance,
   and diagnostics unless profile evidence requires a narrowly scoped change.
8. fnTech2 is engine-only. Do not redistribute retail game data, maps, models,
   sounds, music, `Q2Game.kpf`, `QuakeEX.kpf`, proprietary runtimes (such as
   PlayFab or Steam DLLs), or retail game modules. Optional bundled reference
   game builds (`build-game`, `build-rerelease-game`) are opt-in developer
   targets and are excluded from engine-only release packages. Compatibility is
   exercised with user-supplied legitimate installations.
9. Respect native-module architecture boundaries honestly. Bytecode-VM titles
   (`q1`, `q1re`, `qw`, `hexen2`, `hw`) and clean-room built-in runtimes (`daikatana`,
   `anachronox`, `sof`) run identically on 64-bit and 32-bit hosts across
   Windows, Linux, and macOS. Native-DLL titles require host-matching module
   architectures: retail classic `q2`, mission packs, official demos, `q2-test`,
   `gravitybone`, `paintball2`, `kingpin`, `sin`, `heretic2`, and official
   Windows `ufoai` ship 32-bit Windows x86 modules (`gamex86.dll`,
   `kmq2gamex86.dll`, `game.dll`), retail `q2re` ships 64-bit Windows x64
   `game_x64.dll`, and dual-arch titles (`tfol`, `aqtion`, `dday`) support
   both architectures when matching modules are supplied. Every build and
   compatibility record must state its target architecture and native-module
   capability plainly; a 64-bit build cannot load 32-bit DLLs directly and a
   32-bit build cannot load 64-bit DLLs directly without an explicitly
   validated boundary.
10. Optional online services must fail honestly. Never synthesize Steam
    authentication, PlayFab lobbies, ownership, Workshop, statistics, or
    service success.
11. Support each game on fnTech2's own modern feature set, never on a copy of
    its retail engine — while keeping authentic retro and purist experiences
    explicitly selectable. Retail evidence is authoritative for what a profile
    must honour: module ABIs, wire and demo formats, saves, file and asset
    formats, archive precedence, gameplay-visible behaviour and timing, and the
    data a module or asset hands the engine. It is not authoritative for how the
    engine presents that data. Dual OpenGL and Vulkan rendering (plus future
    linear HDR, PBR, realtime lighting, volumetrics, and optional path
    tracing), spatial OpenAL Soft audio (EFX reverb, HRTF, live hotplug),
    reworked mouse/gamepad/gyro/Flick Stick/haptics input, widescreen/HUD
    adaptation, classic and opt-in RmlUi modern UI, experience presets
    (`Vanilla / Purist`, era-authentic `Software (1997)` / `3dfx Voodoo2` /
    `PSX` / `N64` / `Retro CRT` modes, `Low Power`, `Competitive`, `Balanced`,
    `Quality`, `Ultra`), console, and diagnostics adopt fnTech2's shared
    systems wherever they apply. Retail-exact presentation remains an explicit,
    first-class, zero-regression option, never a forced default that disables
    engine features. Record any feature that cannot apply to a profile in that
    profile's evidence.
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
    engine feature portable across operating systems (Windows, Linux, Steam
    Deck, macOS), architectures (32-bit and 64-bit, x86/x64/ARM), GPU vendors
    and tiers (integrated to discrete, OpenGL and dynamic Vulkan via
    `r_hw_caps_t` / `r_renderTier`), audio backends, memory footprints (with
    Win32 `/LARGEADDRESSAWARE` and graceful OOM fallback), display aspect
    ratios, and refresh rates. Grow buffers and pools dynamically on demand
    rather than demanding excessive fixed RAM, avoid mandatory bleeding-edge
    GPU or audio extensions, and ensure every optional enhancement (Vulkan,
    shadowmaps, clustered lights, bindless MDI, EFX reverb, RmlUi modern UI,
    retro shaders, external codecs, high-refresh interpolation) degrades
    cleanly without breaking gameplay or excluding lower-spec or older systems.

## Evidence and non-regression

- Record observed facts separately from inferences. Pin compatibility-sensitive
  constants to a source, fixture, packet transcript, module probe, or retail
  observation.
- Keep a record's machine-readable companion beside it in `docs/fntech2/`, named
  like the record with a `.json` extension, not in a subfolder.
- Validate malformed input, bounds, partial initialization, shutdown, path
  containment, and fallback behavior alongside the happy path.
- Compare every compatibility change against all affected profiles where the
  subsystem is shared. A correction for one profile (`q2re`, `q1`, `hexen2`,
  `heretic2`, `ufoai`, etc.) must not silently alter sibling profiles.
- Use the evidence levels and gate ledger in
  [`docs/fntech2/COMPATIBILITY.md`](docs/fntech2/COMPATIBILITY.md). Update it
  when a gate gains evidence or a new blocker is found.
- Full-compatibility evidence requires profile-appropriate clean builds, the
  complete automated suite, legitimate module/asset probes, demo playback,
  save/load verification, and bidirectional client/server interoperability where
  applicable. Record executable identity, commit, platform, architecture,
  profile, command line, fixture/installation identity, and outcome without
  committing proprietary inputs or credentials.
- Changes must remain robust and portable across supported Windows, Linux, and
  macOS build paths. Platform- and architecture-specific restrictions must be
  explicit rather than hidden behind the current development environment.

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
  renderer parity, weapon wheel/DOF UX, and packaging ideas. Any incorporated
  code must be reviewed for scope and attributed in `CREDITS.md` and
  `THIRD_PARTY_NOTICES.md`.
- `E:\Repositories\fnTech3`
  ([themuffinator/fnTech3](https://github.com/themuffinator/fnTech3)) — sister
  id Tech 3 unified engine, pinned at
  `0e007edab1cab21a785e3505b11188ab3641eef3` (GPL-2.0-or-later; reviewed
  through `b2f4f37e35e5d06dadb94892c386a86c8b947131`). Reference for unified
  profile architecture, compatibility ledger discipline, documentation
  generation, release workflow, launcher, input/audio/CRT, and renderer
  patterns.
- Local legitimate installations (read-only — never write to them):
  - Steam / GOG / local retail installations of supported id Tech 2 titles
    (including `C:\Program Files (x86)\Steam\steamapps\common\Quake 2`,
    `E:\Games\q2Clean`, `E:\Games\Quake2`, `E:\Games\Q2TEST`, and other locally
    supplied retail/demo game directories).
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
    for Windows x64 builds (`q2re`, architecture-neutral VM/built-in profiles
    `q1`, `q1re`, `qw`, `hexen2`, `daikatana`, `anachronox`, `sof`, 64-bit
    `tfol`/`aqtion`/`dday`, and 64-bit development).
  - `meson/build/win32-dev/fntech2.exe` and `meson/build/win32-dev/fntech2.ded.exe`
    for Windows x86 builds (32-bit retail module compatibility for `q2`,
    `q2-demo`, `q2-test`, `gravitybone`, `tfol`, `aqtion`, `dday`,
    `paintball2`, `kingpin`, `sin`, `heretic2`, and `ufoai`, plus
    architecture-neutral VM/built-in profiles).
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
