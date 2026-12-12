# 2026-12-12 — Clean-room optional online-services boundary (`q1re` and `q2re`)

**Closes roadmap task [`ONL-01`](roadmap/online-services.md).**

## Scope and compliance summary

Implemented fnTech2's strictly `GPL-2.0-or-later`, engine-only optional
online-services provider boundary for both **Quake Rerelease** (`q1re`) and
**Quake II Rerelease** (`q2re`) per
[`ONLINE_SERVICES_ABI.md`](ONLINE_SERVICES_ABI.md):

- **Immutable `q1re` startup profile (`inc/common/game_profile.h`,
  `src/common/game_profile.cpp`, `src/common/files.c`,
  `src/launcher/launcher_icons.cpp`)**: Registered `FNTECH2_PROFILE_Q1RE`
  (`key = "q1re"`, aliases `quake1re` / `q1-rerelease` / `quake-rerelease`,
  `base_game = "id1"`, Steam App `2310`, `steam_subdir = "rerelease"`,
  `fntech2_q1re.cfg`, `FNTECH2_ARCHIVE_KPF`, `QuakeEX.kpf` marker probing and
  VFS mounting, `Com_GameIsQ1RE()`, while preserving `Com_GameIsQ1()` across
  both `q1` and `q1re` and keeping classic `q1` strictly isolated).
- **Clean-room dual-slot C ABI (`inc/common/online_provider_api.h`)**:
  Pure `extern "C"` fixed-width, size-tagged, bounded-buffer ABI with zero
  proprietary SDK headers, binaries, or service identifiers — separating the
  optional **Platform** slot (`FnTech2Platform_GetProvider`) and **Online**
  slot (`FnTech2Online_GetProvider`) with host-brokered auth-ticket forwarding.
- **Hardened quiet optional loader (`inc/common/online.h`,
  `src/common/online.c`)**: Resolves optional libraries strictly from the
  executable directory (or explicit `CVAR_NOSET` absolute override for testing),
  rejects path traversal, validates ABI version, struct size, and per-capability
  function pointers (masking off any capability with missing callbacks), scopes
  strictly to `q1re` and `q2re`, and **quietly blocks all online functionality
  with zero console output, dialogs, or synthesized state when absent**.
- **Engine & virtual relay hooks**:
  - `src/common/common.c`: runs `Online_Init()` / `Q1_Online_Init()` strictly
    after `Com_InitGameProfile()`, `FS_Init()`, and `Com_LockGameProfileCvars()`,
    pumps `Online_Frame()`, and tears down cleanly in `Com_Quit()` and fatal
    shutdown.
  - `inc/common/net/net.h`, `src/common/net/net.c`: adds `NA_RELAY`
    (`relay:<hex_peer_id>[:ch]`) with zero-overhead fast-path skip and quiet
    refusal when no relay transport bridge is loaded.
  - `src/client/parse.c`, `src/client/main.c`, `src/server/server.h`,
    `src/server/main.c`, `src/server/game.c`, `src/server/user.c`: wires `q2re`
    `Q2P_SVC_ACHIEVEMENT`, verified `social_id` / `lobby_usernum` into
    `ClientChooseSlot` / `ClientConnect`, `PF_ReportMatchDetails_Multicast`,
    lobby chat forwarding, and session presence updates.
  - `inc/q1/q1_net.h`, `src/q1/q1_net.c`, `inc/q1/q1_online.h`,
    `src/q1/q1_online.c`: registers optional `q1_net_relay_ops_t` for `q1re`
    (`relay:` sockets over `Q1_NET_Connect`, `Q1_NET_CheckNewConnections`,
    `Q1_NET_SendMessage`, `Q1_NET_SendUnreliableMessage`, `Q1_NET_GetMessage`,
    `Q1_NET_Close`) and exposes `Q1_Online_NotifyAchievement` /
    `Q1_Online_UpdatePresence` ready for `Q1-06`.

## Verification evidence

- **Builds (`win64-dev` x64 & `win32-dev` x86)**: Both MSVC x64 (`19.50`) and
  MSVC x86 (`19.44`) compiled cleanly with zero warnings/errors. `dumpbin
  /dependents` on `meson/build/win64-dev/fntech2.exe` confirmed zero static or
  import-table linkage to any proprietary Steam/PlayFab or bridge DLL.
- **Meson C/C++ unit tests (`15/15` PASS on both `win64-dev` and `win32-dev`)**:
  - `online_provider_tests`: dynamically loads three uninstalled synthetic test
    shared modules (`fntech2_test_platform_provider`,
    `fntech2_test_online_provider`, `fntech2_test_bad_provider`) to verify path
    traversal rejection, quiet absence with zero synthesized state, classic `q1`
    / `q2` profile gating, wrong-ABI rejection, NULL-callback capability
    stripping, cross-slot auth-ticket brokerage (`2320` for `q2re`, `2310` for
    `q1re`), achievements, rich presence, lobby search/create/room-code/members,
    verified `social_id` / `lobby_usernum` peer identity, `NA_RELAY` packet
    loopback, match details, chat, and full `Q1_NET` relay socket round-trip.
  - `game_profile_tests` & `launcher_core_tests`: verified 11-profile catalog,
    `q1re` alias resolution, `QuakeEX.kpf` + `id1/pak0.pak` marker probing,
    corrupt `QuakeEX.kpf` detection, mixed `q1re` + `q2re` ambiguity rejection,
    and launcher dual `Quake` (`q1`) + `Quake/rerelease` (`q1re`) discovery.
- **Python contract & compliance suite (`75/75` PASS via `python -m pytest`)**:
  - `tests/online_provider_source_tests.py`: verifies zero proprietary SDK
    headers/binaries in the repository, zero mentions of external bridge
    libraries across all user-facing docs, SDK-free `online_provider_api.h`,
    strict `Online_Init` ordering after `FS_Init` / `Com_LockGameProfileCvars`,
    and zero `Com_Printf`/`Com_WPrintf`/`Com_EPrintf` noise in `src/common/online.c`.
  - `tests/roadmap_contract_tests.py`, `tests/generate_docs_tests.py`, and
    `tests/docs_links_tests.py`: all passed.
- **Isolated live probes (`win64-dev`, `.tmp/online-probe/`)**:
  - Retail `q2re` (`C:\Program Files (x86)\Steam\steamapps\common\Quake 2\rerelease`,
    read-only) headless `fntech2.ded.exe` and windowed `fntech2.exe` (`base1`,
    OpenGL `960x540`, `quake000.png` 670,853 B): clean startup, `11` profiles in
    `gameList`, `social_id` honestly empty when no bridge is loaded, zero online
    console noise; synthetic dual-slot bridge load/shutdown on `q2dm1` passed.
  - `q1re` fixture (read-only copy of `E:\Games\Quake\Id1` + synthetic
    `QuakeEX.kpf`) headless `fntech2.ded.exe` and windowed `fntech2.exe`
    (`start`, OpenGL `960x540`, `quake000.png` 504,298 B): `com_gameProfile auto`
    selected `q1re`, mounted `QuakeEX.kpf` + `id1/`, rendered full-color `start`
    with zero online console noise; synthetic dual-slot bridge load/shutdown
    passed.
  - Classic `q1` non-regression (`E:\Games\Quake`, read-only): `com_gameProfile auto`
    selected `q1` (ignoring explicit `online_*Lib` overrides) and ran cleanly.

## Open follow-ups (`ONL-02`)

Live verification with full 2021 Quake Remaster `rerelease/` retail data
(`Q1-06`: `dopa`, `mg1`, `$qc_*`, `QUAKE_EX` achievement builtins feeding
`Q1_Online_NotifyAchievement`), full `Q2RE-01` campaign/interop qualification,
and Linux x64 runtime sign-off remain tracked in [`ONL-02`](roadmap/online-services.md).
