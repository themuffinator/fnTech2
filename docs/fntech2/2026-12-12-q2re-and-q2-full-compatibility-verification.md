# 2026-12-12 Quake II Rerelease (`q2re`), Classic `q2`, Community Mods & MVD/HTTP Verification

- **Date:** 2026-12-12
- **Version:** `0.1.0`
- **Branch:** `feat/q2-defacto-gates` (based on `6d86d26009b6d1401ac33a45806d8ea93b21a8f6`)
- **Host:** Windows 11 x64 (NVIDIA GeForce RTX 4060 Laptop GPU + Intel Iris Xe Graphics) and WSL2 Ubuntu 24.04 x86_64
- **Machine-readable companion:** [2026-12-12-q2re-and-q2-full-compatibility-verification.json](2026-12-12-q2re-and-q2-full-compatibility-verification.json)
- **Owning roadmap tasks:** `Q2RE-01` (GitHub `#22`), `Q2CL-01`, `Q2CL-02`, `Q2MP-01`, `UXLN-02` (`#23` partial)

## Summary

This verification round resolved the remaining engineering and compatibility gaps across Quake II Rerelease (`q2re`), classic Quake II (`q2`), classic/rerelease community mods & `QBSP`/`BSPX` maps (`Q2CL-02`), and competitive multiplayer tooling (`Q2MP-01`):

1. **`q2re` `cgame` lifecycle (`#22`), KFont scaling (`#23` partial), and KEX `2023` demo seek fix:**
   - Added tracked session lifecycle helpers `CG_InitSession()` / `CG_ShutdownSession()` (`src/client/cgame.c`, `src/client/client.h`, `src/client/parse.c`, `src/client/main.c`, `src/client/precache.c`, `src/client/screen.c`, `src/client/predict.c`) so `cgame->Init()` and `cgame->Shutdown()` never double-fire or leak on map change, disconnect, load failure, or `CG_Unload()`; wired `cl.attractloop` into `CG_CL_InAutoDemoLoop()`.
   - Fixed `CG_SCR_FontLineHeight(int scale)`, `CG_MeasureKFontWidth(const char *str, size_t maxlen, int scale)`, and `CG_SCR_DrawBind()` return height in `src/client/cgame.c` to multiply by `max(scale, 1)`.
   - Fixed a zlib memory leak in `CL_CleanupDemos()` (`Q2PROTO_deflate_args_destroy` + `Z_Freep(&cls.demo.z_buffer)` before `memset`) and `src/client/main.c`.
   - Fixed an upstream `q2repro` KEX Protocol `2023` multiplayer demo seek bug in `src/client/demo.c`: `emit_delta_frame()` previously set `Q2P_PSD_CLIENTNUM` unconditionally even when `!cls.demo.q2proto_context.features.playerstate_clientnum`, causing `kex_server_write_playerstate` to return `Q2P_ERR_BAD_DATA` whenever `clientNum != 0`, and `CL_EmitDemoSnapshot()` committed corrupt partial snapshots without checking write results.
2. **Upstream `q2repro` MVD `.mvd2` wire-codec and spectator-camera fixes:**
   - Fixed flag-unaware float coordinate writes in `src/common/msg.c` (`MSG_WriteCoordP`, `MSG_WriteCoordE`, `MSG_WritePosP`, `MSG_WritePos`, `MSG_WriteDeltaCoord`, `MSG_WriteExtCoord`) so classic `q2` (`SHORT2COORD`), `Q2PRO_EXTENDED_V2` (delta/ext coords), and `q2re` (`float`) all match their reader counterparts.
   - Fixed `PPS_REMOVE` / `PPS_MOREBITS` emission and `MSG_PS_RERELEASE` vs `MSG_PS_EXTENSIONS` field encoding in `MSG_WriteDeltaPlayerstate_Packet` and `MSG_PackPlayer`, and widened `player_packed_t.gunframe` to `uint16_t` (`inc/common/msg.h`).
   - Fixed broken `extrabits` shifting in `SV_MvdMulticast`, `SV_MvdUnicast`, and `SV_MvdStartSound` (`src/server/mvd.c`), fixed `MVD_ParseServerData` & `emit_gamestate` (`src/server/mvd/parse.c`, `src/server/mvd/client.c`) misreading `PROTOCOL_VERSION_MVD_RERELEASE` (`3038`) as `EXTENDED_LIMITS_2`, synced `svs.server_info.game_api` and `mvd_waitingRoom.csr` on rerelease MVD playback (`src/server/mvd/parse.c`, `src/server/mvd/game.c`), fixed `MVD_FollowStop` mixing `ANGLE2SHORT` with float-degree `delta_angles` (`src/server/mvd/game.c:453`), and repaired unbalanced braces/flag initialization in `src/client/gtv.c`.
3. **Full live verification across `q2re`, `q2`, 8 classic mods, community `BSPX`/35.6 MB `QBSP`, MVD/GTV, and Linux `libcurl` HTTP downloads.**

## Clean builds & automated test suites

| Target | Toolchain | Flags | Build | Unit tests |
| --- | --- | --- | --- | --- |
| Windows x64 (`meson/build/win64-dev`) | MSVC 19.44.35222 | `/WX` (`-Dwerror=true`) | `fntech2.exe`, `fntech2.ded.exe` PASS | `14 / 14` Meson PASS |
| Windows x86 (`meson/build/win32-dev`) | MSVC 19.44.35222 | `/WX` (`-Dwerror=true`) | `fntech2.exe`, `fntech2.ded.exe` PASS | `14 / 14` Meson PASS |
| Linux x86_64 (WSL2 `/var/tmp/fntech2-linux-build`) | GCC 13.3.0 | `-Dwerror=true -Dunit-tests=true -Dbuild-game=true` | `463 / 463` targets (`fntech2` + `libcurl 8.5.0`, `fntech2.ded`, `baseq2/gamex86_64.so`) PASS | `12 / 12` Meson PASS |
| Python test suites (`pytest`) | Python 3.11 | Full `tests/` suite | N/A | All passing (`test_cgame_lifecycle_kfont_scaling_and_demo_cleanup`, `test_mvd_wire_codec_and_header_contracts`, roadmap, docs, packaging) |

## Observed facts (retail & live runtime)

### 1. Quake II Rerelease (`q2re`, Win64 x64, stock retail `game_x64.dll`)

- **Retail installation (read-only):** Steam `C:\Program Files (x86)\Steam\steamapps\common\Quake 2\rerelease` with clean stock Nightdive `game_x64.dll` (`6,896,128 B`, `sha256=EC0C576BFC3AB070...` loaded read-only via `+set libdir "...\rerelease-"`).
- **Filesystem, `Q2Game.kpf`, `mapdb.json`, `.nav`, and archive precedence:**
  - Verified `Q2Game.kpf` (`534` files) + `pak0.pak` (`14,663` files, `222` BSPs including `12` `QBSP` up to `35.6 MB`, `179` `BSPX`, `174` `.nav`), `2,308` localization strings, and `mapdb.json` (`5` episodes / `258` maps).
  - Verified natural-sorted archive precedence (`pak10.pak > pak2.pak`, `NATSORT_WINNER_PAK10`) and clean rejection of malformed `.pak` and `.pkz` archives.
- **Native ABI & architecture enforcement:**
  - Stock retail `game_x64.dll` `GetGameAPI` and `GetCGameAPI` initialized, ran across campaigns/demos/MP, and shut down cleanly with zero lifecycle warnings.
  - Disguised 32-bit x86 `gamex86.dll` named `game_x64.dll` rejected cleanly: `binary targets x86 (32-bit), which is incompatible with this x86_64 (Win64) build of fnTech2`.
- **All 5 retail campaigns, weapon wheel & cross-process `SSV2` savegames (Vulkan + OpenGL):**
  - Base Quake II (`base1`, `++wheel` 20-weapon radial weapon wheel with DOF bokeh verified on Vulkan `q2re_vk_wheel_open.png` and OpenGL `q2re_gl_wheel_open.png`).
  - *The Reckoning* (`xswamp`, Vulkan `q2re_vk_xatrix.png`), *Ground Zero* (`rmine1`, Vulkan `q2re_vk_rogue.png`).
  - *Call of the Machine* (`mguhub` `33.5 MB` `QBSP` Vulkan/OpenGL parity `q2re_vk_cotm_qbsp.png`/`q2re_gl_cotm_qbsp.png`; `mgu1m1` `23.8 MB` `QBSP` `q2re_vk_mgu1m1.png`; `mgu4m2` `35.6 MB` `QBSP` Vulkan/OpenGL parity `qbsp_vk_mgu4m2_35mb.png`/`qbsp_gl_mgu4m2_35mb.png`).
  - *Quake II 64* (`q64/outpost`, Vulkan/OpenGL parity `q2re_vk_n64.png`/`q2re_gl_n64.png`).
  - Cross-process `SSV2` savegame (`q2re_cross` saved under Vulkan, loaded in fresh OpenGL process `q2re_gl_crossload.png`, followed by live GL → VK switch `q2re_vk_after_crossload_switch.png`) and corrupt `game.ssv`+`server.ssv` rejection (`Couldn't read server file.`, `exit=0`).
- **Rerelease / KEX demos (`#22`):**
  - Retail KEX Protocol `2022` from `pak0.pak`: `demo1.dm2` (`q2re_vk_kex2022_demo1.png`, visually verified at `41%`, `2x`, `[PAUSED]`), `xdemo1.dm2` (OpenGL `q2re_gl_kex2022_xdemo1.png`), `rdemo1.dm2` (Vulkan `q2re_vk_kex2022_rdemo1.png`) with `demo_speed 2`, `demo_ff 2`, `demo_rewind 1`, `seek 40%`, `demo_pause`, `demo_step 4`.
  - Retail KEX Protocol `2023` multiplayer demo (`dm1.dm2` on `q2dm1`, `q2re_vk_kex2023_dm1.png` at `40%`, `2x`, `[PAUSED]`) — zero errors after `features.playerstate_clientnum` fix.
  - Live `record` → `demo` → `seek 50%` → pause → step round-trips for both KEX `2023` (`cl_demo_protocol_kex 1`, `rt_kex2023.dm2`, `7,961 B`, `q2re_vk_rt_2023.png`) and Q2REPRO `1038` (`cl_demo_protocol_kex 0`, `rt_q2repro1038.dm2`, `7,242 B`, `q2re_vk_rt_1038.png`), plus corrupt `.dm2` rejection (`Unexpected end of file`, `exit=0`).
- **Wire protocol, bidirectional Protocol `1038` interop & optional online services:**
  - `fntech2.exe` (Win64 Vulkan) ↔ `fntech2.ded.exe` (Win64) on `q2dm1` (`q2re_vk_mp_netgraph.png`, live chat `FNTECH2_Q2RE_MP_OK`).
  - Bidirectional Protocol `1038` interop against upstream `Q2REPRO` (`r1~c8ab33b`): Direction A (`fntech2.exe` Vulkan → `q2reproded.exe`, `proto1038`, bidirectional chat, `exit=0`) and Direction B (`q2repro.exe` → `fntech2.ded.exe`, connected + chat `SmokeOne: Q2REPRO_TO_FNTECH2_DIR_B_OK`, `exit=0`).
  - Black-box observation & accepted non-goal (`AGENTS.md` invariants 10 & 12): retail `quake2ex_steam.exe` multiplayer runs over proprietary PlayFab Party / Steam Networking Sockets rather than raw UDP Q2 netchan (`q2proto_server.c:173-174` explicitly disallows `Q2P_PROTOCOL_KEX` connect packets); fnTech2 refuses to synthesize PlayFab or Steam auth/lobbies and fails unavailable online services honestly.

### 2. Classic Quake II (`q2`, Win32 x86) — Multi-Unit Sweep & Bidirectional Retail Savegames

- **Multi-unit dedicated sweep (`E:\Games\q2Clean` / `E:\Games\Quake2`):** `17 / 17` maps passed (`baseq2` 9/9: `base1`, `bunk1`, `jail1`, `mine1`, `fact1`, `power1`, `city1`, `boss1`, `boss2`; `xatrix` 3/3: `xswamp`, `xsewer1`, `xmoon1`; `rogue` 3/3: `rmine1`, `rlava1`, `rhangar1`; `ctf` 2/2: `q2ctf1`, `q2ctf4`).
- **Late-game Vulkan + OpenAL EFX captures:** Visually verified `q2_vk_city1.png`, `q2_vk_xatrix_xmoon1.png`, and `q2_vk_rogue_rhangar1.png`.
- **Bidirectional retail 1998 `quake2.exe` ↔ `fnTech2` classic savegames:**
  - Direction A: `fnTech2` OpenGL save `fnt2_gl_ret_a` (`base1`) loaded cleanly by retail 1998 `quake2.exe` (`+set vid_ref soft`, `exit=0`).
  - Direction B: retail 1998 `quake2.exe` save `ret_fnt2_b` (`base2`, `base2.sv2 = 137,216 B`, `server.ssv = 3,232 B`) loaded cleanly by `fnTech2` OpenGL (`SpawnServer: base2`, `42 entities inhibited`, `Connected to loopback`).
  - Observed retail DLL constraint: under Vulkan, NVIDIA's Vulkan ICD relocates 1998 `gamex86.dll` away from `0x20000000`, so retail `gamex86.dll`'s own `ReadLevel` prints `ReadLevel: function pointers have moved` when loading a save produced at a different base address (identical to retail 1998 behavior); OpenGL preserves `0x20000000` matching retail `quake2.exe`.

### 3. Community Mods, `BSPX` & `QBSP` (`Q2CL-02`)

- **8 / 8 classic mods verified on Win32 x86 (`E:\Games\Quake2`):** `oblivion` (GL & VK), `lithium` (`Lithium II v1.24`, VK `mod_vk_lithium.png`), `3tctf` (VK), `opentdm` (`q2dm1`, `deathmatch 1`, VK `mod_vk_opentdm.png`), `coopordie` (VK), `stroggdm` (VK), `gladiator` (VK), `tourney` (VK).
- **Community `BSPX` (`LIGHTGRID_OCTREE` + `FACENORMALS`) & `QBSP`:** `mm-admortem-rc1` (Vulkan `bspx_vk_admortem.png` & OpenGL parity), `mm-aerowalk-rc1` (Vulkan), and `35.6 MB` `QBSP` mega-map `mgu4m2` (Vulkan & OpenGL parity).

### 4. MVD / GTV, Multi-Protocol Demo Scrubbing & Linux `libcurl` HTTP Downloads (`Q2MP-01`)

- **Live GTV relay:** `fntech2.ded.exe` (`sv_mvd_enable 2`, port `27940`) accepted live GTV relay (`fntech2.ded.exe +mvdconnect 127.0.0.1:27940` → `Connected to the game server!`, `----- MVD_GameInit -----`) while a live Vulkan client connected and chatted (`q2_vk_mp_netgraph.png`).
- **Live `.mvd2` record & playback round-trips (Vulkan RTX 4060):**
  - Classic `q2` (Win32 x86): recorded `rt_q2.mvd2` (`7,072 B`) → played back in fresh Vulkan client (`mvd_vk_q2.png`, Protocol `36` loopback, `0` wire errors, `exit=0`).
  - Rerelease `q2re` (Win64 x64, stock retail `game_x64.dll`): recorded `rt_q2re.mvd2` (`13,222 B`) → played back in fresh Vulkan client (`mvd_vk_q2re_fixed.png`, Protocol `1038` loopback, upright spectator camera after `MVD_FollowStop` fix, `0` wire errors, `exit=0`).
- **Multi-protocol interactive demo scrubbing:** Verified `demo_speed`, `demo_ff`, `demo_rewind`, `seek %`, `demo_pause`, `demo_step` across classic `26` (`baseq2/demo1`), `32` (`xatrix/xdemo1`), `34` (`rogue/demo1`), Q2PRO `36`, KEX `2022`, KEX `2023`, and Q2REPRO `1038`.
- **Live `libcurl 8.5.0` HTTP asset downloads (WSL2 Linux x86_64):** Local HTTP server (`127.0.0.1:18088`) + `fntech2.ded` (`sv_downloadserver http://127.0.0.1:18088/`) + `xvfb-run fntech2` (`cl_http_downloads 1`, `cl_http_filelists 1`) verified graceful `404 Not Found` fallback on missing `.filelist` and live `200 OK` download of `baseq2/maps/http_test_base1.bsp` (`1,991,536 B`, `93 MB/sec`, exact `sha256=14a77bafa8da58e8aad91f57feb5adbac4c4ed8168b5c251b778793b3b515eef`), clean map entry, and `exit=0`.

## Remaining open items (outside this round)

- Physical audio listening / HRTF / device hotplug (`AUD-01`) and physical gamepad controller hardware (`INP-01`), keeping `q2re` and `q2` Rendering/Audio/Input gates at `PARTIAL`.
- Full manual end-to-end playthroughs and standalone `3.05`–`3.19` retail/shareware installer binaries not present locally (`Q2CL-01`, `Q2DT-02`).
- External classic mods not in local fixtures (*Zaero*, *Chaos DM*, *LMCTF*, *Weapons Factory*, *Rocket Arena 2*, *Freeze Tag*) (`Q2CL-02`) and live public internet Protocol `34`/`35`/`36` server sessions (`Q2MP-01`).
