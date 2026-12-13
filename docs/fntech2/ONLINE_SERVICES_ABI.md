# fnTech2 optional online-services provider boundary (maintainer specification)

> **Maintainer-only architecture document.** Per project policy, fnTech2 is
> strictly `GPL-2.0-or-later` and engine-only. Optional external bridge
> libraries are never required, never bundled in fnTech2 releases, quietly
> blocked when absent, and never referenced in player-facing documentation.

## 1. Compliance invariants

1. **Zero proprietary SDK or service artifacts in `fnTech2`:** This repository
   must never contain Steamworks headers/libraries, PlayFab SDK
   headers/libraries, proprietary runtime binaries (`steam_api*.dll`,
   `PlayFabMultiplayer*.dll`, `Party*.dll`), private PlayFab Title IDs,
   credentials, auth tickets, retail assets, or reverse-engineered KEX engine
   structures.
2. **Engine-only independence:** Startup profile detection, filesystem mounting
   (`.pak`, `.pkz`, `.pk3`, `.kpf`), native game modules, rendering, audio,
   input, local saves, demos, and direct UDP multiplayer must never depend on
   the presence of any external bridge library.
3. **Quiet blocking when absent:** When no optional bridge library is present
   (the standard engine-only distribution):
   - Emit **zero** startup/shutdown warnings, error messages, or UI popups
     (developer-only debug logging via `Com_DPrintf` is permitted).
   - Return `FNTECH2_ONLINE_RESULT_UNAVAILABLE` from every online query/action.
   - Never synthesize authentication, store ownership, `social_id`, room codes,
     lobbies, friend lists, or achievement unlocks (`AGENTS.md` invariant 10).
4. **Strict profile scoping:** Only profiles that explicitly declare online
   rerelease support (`q1re` and `q2re`) activate the optional provider loader.
   All other profiles (`q1`, `hexen2`, `q2`, `q2-demo`, `q2-test`, `sin`,
   `heretic2`, `kingpin`, `daikatana`, `sof`, `anachronox`, `gravitybone`,
   `tfol`, `aqtion`, `dday`, `paintball2`, `ufoai`) never load or invoke online
   providers.
5. **User documentation silence:** Player-facing documentation (`README.md`,
   `docs/templates/*`, `.install/README.html`, `docs/GAMES.md`,
   `docs/GETTING_STARTED.md`, `docs/LAUNCHER.md`, `BUILD.md`, `CHANGELOG.md`)
   must not mention optional bridge library names, ABI symbols, private
   repositories, or drop-in library instructions. This is enforced mechanically
   by `tests/online_provider_source_tests.py`.

## 2. Dual-slot C ABI design

[`inc/common/online_provider_api.h`](../../inc/common/online_provider_api.h)
defines a pure `extern "C"`, fixed-width, size-tagged, bounded-buffer ABI with
two independently optional provider slots:

| Slot | Default executable-dir filename | Exported factory symbol | Intended external bridge role |
| --- | --- | --- | --- |
| **Platform** | Win64: `fntech2_platform64.dll`<br>Win32: `fntech2_platform.dll`<br>Linux: `libfntech2_platform.so`<br>macOS: `libfntech2_platform.dylib` | `FnTech2Platform_GetProvider` | Storefront/platform identity, ownership check, achievements, stats, rich presence, overlay, friends, RGBA avatars, and session/web auth tickets. |
| **Online** | Win64: `fntech2_online64.dll`<br>Win32: `fntech2_online.dll`<br>Linux: `libfntech2_online.so`<br>macOS: `libfntech2_online.dylib` | `FnTech2Online_GetProvider` | Crossplay session login (consuming platform auth tickets via host callback), lobby search/host/join/room codes, `social_id` / `lobby_usernum` mapping, virtual packet relay transport, lobby text chat, voice state, and match detail reporting. |

### Why two decoupled slots + host-brokered auth tickets

- Either slot can be present independently (for example, platform achievements
  and rich presence without crossplay lobbies, or vice versa).
- When the Online bridge needs a platform auth ticket (for example, to sign a
  storefront user into a crossplay session), it calls
  `host->request_platform_auth_ticket(...)`. fnTech2 brokers that call to the
  Platform slot if loaded and capable, or returns
  `FNTECH2_ONLINE_RESULT_UNAVAILABLE` if absent. The two external libraries
  never need to link against each other.
- An external implementation may internally delegate to an out-of-process IPC
  helper (`steamshim`-style) behind the same C ABI without changing a single
  line of fnTech2.

## 3. Hardened loading and ABI validation

[`src/common/online.c`](../../src/common/online.c) enforces:

1. **Path containment:** Default lookup resolves **strictly** against the
   running executable's directory (never the current working directory, `PATH`,
   `basedir`, `homedir`, or mod folders). Bare filenames with path separators
   or `..` are rejected. An explicit absolute path may be supplied only via
   `CVAR_NOSET` command-line overrides (`online_platformLib`,
   `online_serviceLib`) for controlled testing.
2. **ABI & size negotiation:**
   - Exact major ABI match (`FNTECH2_ONLINE_ABI_VERSION == 0x00010000u`).
   - Minimum base structure size validation before reading function pointers.
   - **Per-capability function-table validation:** Every advertised capability
     bit in `info.capabilities` and `status.capabilities` is verified against
     both `provider->size` and non-NULL function pointers. Any capability whose
     required functions are missing is silently masked out.
3. **Bounded strings and buffers:** All strings crossing the ABI live in
   caller-owned fixed-size arrays, are force-NUL-terminated by the host, and
   all variable-size payloads (`ticket`, `rgba`, relay packets, match details)
   use explicit capacity + written-size parameters.
4. **Role discipline:** Dedicated servers (`COM_DEDICATED`) request only
   `FNTECH2_ONLINE_ROLE_SERVER` and never ask a bridge to initialize client
   overlays or interactive sign-in.
5. **Startup metadata passed to bridges (`fntech2_online_startup_t`):**
   - `title_id` (`FNTECH2_ONLINE_TITLE_Q1RE` or `FNTECH2_ONLINE_TITLE_Q2RE`)
   - `profile_key` (`"q1re"` or `"q2re"`)
   - `steam_app_id` (`2310` for `q1re`, `2320` for `q2re`)
   - `roles` (`CLIENT`, `SERVER`, or both for listen hosts)
   - `retail_install_path` (validated read-only `basedir`)
   - `write_dir` (isolated `homedir`)
   - `game_directory` (`"id1"` or `"baseq2"`)
   - `protocol_version` (profile preferred protocol)
   - `engine_version` (`APPLICATION " " VERSION`)

## 4. Profile engine wiring (`q1re` and `q2re`)

### Shared engine wiring (`src/common/online.c`, `src/common/common.c`)

- `Online_Init()` runs in `Qcommon_Init()` **after** `Com_InitGameProfile()`,
  `FS_Init()`, and `Com_LockGameProfileCvars()`, ensuring zero influence on
  profile selection, `basedir`/`homedir`, or archive precedence.
- `Online_Frame()` pumps callbacks on both loaded slots and dispatches bounded
  queued events on the main thread (lobby join requests, invite connect
  strings, overlay state, chat messages, peer disconnects).
- `Online_Shutdown()` tears down the Online slot before the Platform slot,
  clears all state, and unloads library handles during `Com_Quit()` and fatal
  error teardown.

### `q2re` hooks

- **Achievements (`src/client/parse.c`):** `Q2P_SVC_ACHIEVEMENT` extracts the
  bounded achievement ID string and calls `Online_UnlockAchievement(id)`.
- **Verified `social_id` & `lobby_usernum` (`src/server/main.c`,
  `src/server/server.h`):** Connected clients store a verified `social_id` and
  `lobby_usernum` queried from the Online slot for `NA_RELAY` peers (remaining
  `""` and `-1` for unauthenticated UDP/loopback or when absent). Server slot
  allocation invokes `ge->ClientChooseSlot` (when exported) and passes the
  verified `social_id` into `ge->ClientConnect` and `ent->sv.lobby_usernum`.
- **Match details (`src/server/game.c`):** `PF_ReportMatchDetails_Multicast`
  forwards `(is_end, msg_write.data, msg_write.cursize)` to
  `Online_ReportMatchDetails` when `CAP_MATCH_REPORT` is active, then clears
  `msg_write` unconditionally.
- **Relay transport (`inc/common/net/net.h`, `src/common/net/net.c`):** Adds
  `NA_RELAY` (`relay:<peer_id>`) routed through `Online_SendRelayPacket` /
  `Online_PollRelayPacket`. When no relay bridge is active, `NET_GetPackets`
  skips relay polling in a single branch and `NET_StringToAdr` /
  `NET_SendPacket` quietly fail for `relay:` addresses.
- **Presence & lobby metadata (`src/client/main.c`, `src/server/init.c`):**
  Updates platform rich presence and active lobby metadata on level/state
  changes; forwards lobby text chat when `CAP_TEXT_CHAT` is active.

### `q1re` hooks

- **Dedicated `q1re` startup profile (`inc/common/game_profile.h`,
  `src/common/game_profile.cpp`, `src/common/files.c`):** Registers
  `FNTECH2_PROFILE_Q1RE` (`key = "q1re"`, `base_game = "id1"`, Steam App
  `2310`, `steam_subdir = "rerelease"`, `fntech2_q1re.cfg`, `.pak`/`.pk3`/`.kpf`
  mounting `QuakeEX.kpf`). `Com_GameIsQ1()` returns `true` for both `q1` and
  `q1re`, while `Com_GameIsQ1RE()` isolates rerelease-specific contracts
  (`QuakeEX.kpf` mounting and optional online providers) from classic `q1`.
- **Q1 relay transport (`inc/q1/q1_net.h`, `src/q1/q1_net.c`):** Extends
  `q1_qsocket_t` with `is_relay` and `relay_peer_id` so `Q1_NET_Connect`,
  `Q1_NET_CheckNewConnections`, `Q1_NET_SendMessage`,
  `Q1_NET_SendUnreliableMessage`, `Q1_NET_GetMessage`, `Q1_NET_Poll`, and
  `Q1_NET_Close` transparently tunnel NetQuake Protocol `15`/`666`/`999`
  messages over the Online slot's relay transport when available, and quietly
  refuse `relay:` connections when absent.
- **Q1RE online adapter (`inc/q1/q1_online.h`, `src/q1/q1_online.c`):**
  Provides `Q1_Online_NotifyAchievement(id)` (ready for `Q1-06` `QUAKE_EX`
  achievement hooks), `Q1_Online_UpdatePresence(...)`, and main-thread lobby
  join dispatch without colliding with classic `q1`.

## 5. Verification

- **Unit & ABI hardening (`tests/online_provider_tests.c` +
  `tests/online_fake_providers.c`):** Builds real test-only shared libraries
  (`install: false`) exercising both slots dynamically on Win64, Win32, and
  Linux/macOS: quiet absence, profile gating, ABI version rejection, truncated
  struct rejection, NULL-function capability masking, path-traversal rejection,
  auth-ticket brokerage, `q2re` and `q1re` achievements/presence/lobbies/chat/
  match-details, `NA_RELAY` packet round-trip, and `Q1_NET` relay socket
  round-trip.
- **Source & compliance audit (`tests/online_provider_source_tests.py`):**
  Verifies zero proprietary SDK headers/binaries/Title IDs in the repository,
  strict silence in all user-facing docs, and lifecycle ordering invariants.
