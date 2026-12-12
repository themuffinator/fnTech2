# 2026-12-12 — Retail Quake 1 (`q1`) compatibility implementation and verification

- **Date**: `2026-12-12`
- **Base commit**: `e95c9dbdcac3c31674e76d593de41ed56cee6342`
- **Submodule**: `q2proto` @ `17cdce41baa1032dee9e79cfe2f110a90f7b13e8` (kept upstream-clean)
- **Host / toolchain**: Windows 11, MSVC 19.50.35724 (`x64`) / MSVC 19.44.35222 (`x86`), Meson 1.10.2 + Ninja, OpenGL (`Intel(R) Iris(R) Xe Graphics`) & Vulkan (`NVIDIA GeForce RTX 4060 Laptop GPU`), OpenAL Soft WASAPI
- **Builds verified**:
  - `meson/build/win64-dev` (`x86_64`): `fntech2.exe`, `fntech2.ded.exe`, `fntech2-launcher.exe`, `14/14` Meson unit tests
  - `meson/build/win32-dev` (`x86`): `fntech2.exe`, `fntech2.ded.exe`, `fntech2-launcher.exe`, `14/14` Meson unit tests
  - Python source & documentation contract suite: `71/71` `pytest` checks

## Scope implemented

1. **Profile & launcher (`q1`)**:
   - Registered immutable startup profile `q1` (aliases `quake`, `quake1`, `id1`), `base_game = "id1"`, config `fntech2_q1.cfg` / `fntech2_q1_server.cfg`, Steam App `2310`, QuakeC bytecode ABI (`FNTECH2_MODULE_ABI_QUAKEC`, architecture-neutral across `x64`/`x86`/Linux/macOS), deterministic `id1/pak0.pak` and loose `id1/gfx.wad` + `id1/progs.dat` marker detection, classic `-hipnotic` / `-rogue` / `-game` / `-basedir` / `-listen` / `-dedicated` CLI support, and launcher discovery + emblem (`EmblemKind::Q1`, mission pack labels for `hipnotic` and `rogue`).
2. **Assets & dual OpenGL / Vulkan rendering**:
   - `src/q1/q1_wad.c`: 768-byte `gfx/palette.lmp`, WAD2 (`gfx.wad`) parser, QPIC `.lmp`, `CONCHARS` 128×128 font, fullbright extraction (`224..254`), and player shirt/pants colormap translation (including retail reversed bands `8..13`).
   - `src/q1/q1_bsp.c`: BSP29 (`29`), `2PSB`, and `BSP2` loader with embedded miptex + fullbright glowmaps, `+0..+9`/`+a..+j` animated texture chains, monochrome & `.lit` RGB lightmaps, PVS, classic 2-layer scrolling sky (plus synthesized 6-face cubemap for Vulkan parity), turbulent liquids (`*`), fence (`{`), and 4 collision hulls.
   - `src/q1/q1_model.c`: MDL (`IDPO` v6) baker with `onseam` back-face UV doubling, frame/skin groups, fullbright glowmaps, and player skin translation; SPR (`IDSP` v1) sprite baker; and standalone external brush-item `.bsp` (`maps/b_*.bsp`) multi-mesh baker.
   - Full parity across both OpenGL (`src/refresh/`) and Vulkan (`src/rend_vk/`), including seamless live `r_renderer` (`opengl` ↔ `vulkan`) `vid_restart force` switching.
3. **64-bit-safe QuakeC v6 VM, server physics & retail `.sav` savegames**:
   - `src/q1/q1_progs.c` & `src/q1/q1_pr_cmds.c`: Complete 64-bit-safe QuakeC v6 VM (`progs.dat`, all 67 opcodes, all 78 standard builtins + `checkextension`, negative-index dynamic string handles, runaway-loop abort protection).
   - `src/q1/q1_world.c`, `q1_sv_move.c`, `q1_sv_phys.c`, `q1_sv_main.c`: Area-node spatial grid, hull clipping, monster step/walkmove/movetogoal AI, full entity physics (`WALK`, `STEP`, `FLY`, `TOSS`, `BOUNCE`, `PUSH`, `NOCLIP`), and Hipnotic/Rogue mission pack extensions.
   - `src/q1/q1_save.c`: Retail `SAVEGAME_VERSION = 5` text `.sav` serializer/parser (supporting both `//` and `/* ... */` comments for full compatibility with retail and modern NetQuake engines).
4. **NetQuake Protocol `15` / FitzQuake `666` / RMQ `999`, demos & client UI**:
   - `src/q1/q1_net.c`: Loopback & UDP transport (default port `26000`), exact NetQuake control packets (`CCREQ_CONNECT`/`CCREP_ACCEPT`/`CCREQ_SERVER_INFO`/`CCREQ_PLAYER_INFO`/`CCREQ_RULE_INFO`), reliable chunking + ACK/retransmit, and protocol-aware coord/angle codecs.
   - `src/q1/q1_cl_parse.c`, `q1_cl_main.c`, `q1_sbar.c`, `q1_menu.c`: Full Q1 client with viewmodel/bob/cshift/temp entities/beams/particles/dlights, OpenAL Soft audio, retail `.dem` playback (`demo1..3.dem`, `playdemo`, `startdemos`, `q1_timedemo`) and recording (`record`/`stop`), dedicated stufftext command buffer + `cmd` forwarding, authentic `gfx.wad` Status Bar (stock, `hipnotic`, and `rogue` layouts), and retail `gfx/*.lmp` Menus with in-menu OpenGL ↔ Vulkan renderer toggle.

## Recorded verification evidence

### Automated unit tests (`14/14` Win64, `14/14` Win32, `71/71` Python)

- `q1_compat_tests`: verified palette/fullbright/player-colormap/WAD2/QPIC/CONCHARS (plus malformed/truncated rejection), MDL `IDPO` v6 (`onseam` doubling, frame groups, glowmap, malformed rejection) & SPR `IDSP` v1, QuakeC v6 ABI sizes, synthetic bytecode execution (float/vector ops, 64-bit dynamic strings, runaway loop trap, malformed `progs.dat`), and NetQuake `15`/`666`/`999` coord/angle codecs + loopback + real localhost UDP `CCREQ_SERVER_INFO` handshake.
- `game_profile_tests` & `launcher_core_tests`: verified `q1` catalog registration, aliases, `id1/pak0.pak` and loose `id1/` marker probing, mixed `id1/`+`baseq2/` ambiguity rejection, immutability, and launcher discovery + `hipnotic` mod detection.

### Live windowed & headless retail probes (all read-only fixtures, isolated `homedir`)

1. **Retail `id1` OpenGL (Win64)**: `start`, `e1m1` (`maps/b_*.bsp` items), `menu_main`, retail `demo1.dem` (`the Necropolis`), `save s0` → cross-process `load s0` (`e1m1`, `time=1.64`, `165` edicts), and `record testrec e1m1` (`6,226 B`) → `stop` → `playdemo testrec` — all exit code `0`, visually verified via `screenshotpng` (`0` startup warnings).
2. **Retail `id1` Vulkan (Win64, NVIDIA RTX 4060)**: `start`, `menu_main`, `e1m1`, `demo1.dem` — visual parity with OpenGL verified via `screenshotpng`.
3. **Live OpenGL → Vulkan → OpenGL switch (`vid_restart force`)**: switched live on `start` (`Intel Iris Xe` OpenGL → `NVIDIA RTX 4060` Vulkan → `Intel Iris Xe` OpenGL), all three frames visually verified via `screenshotpng`.
4. **Official Mission Pack 1 (`-hipnotic`, *Scourge of Armagon*, OpenGL)**: `start` (*Command HQ*) and `hip1m1` (*The Pumping Station*, `353` edicts, `160` models, `144` sounds) with retail `hipnotic/progs.dat` and Hipnotic Status Bar — exit code `0`, visually verified.
5. **Official Mission Pack 2 (`-rogue`, *Dissolution of Eternity*, Vulkan)**: `start` and `r1m1` (*Deviant's Domain*, `290` edicts, `184` models, `126` sounds) with retail `rogue/progs.dat` and Rogue Status Bar — exit code `0`, visually verified.
6. **Retail `E:\Games\Quake` (`PAK0.PAK` + `PAK1.PAK`, Vulkan)**: auto-detected `q1`, mounted `380` PAK entries read-only, honored retail `default.cfg` (`viewsize 110`), rendered `start` — exit code `0`.
7. **Win32 x86 build (`meson/build/win32-dev/fntech2.exe`, OpenGL)**: ran retail `id1` `start` and `e1m1` cleanly — exit code `0`.
8. **Live UDP Protocol `15` multiplayer (`fntech2.ded` ↔ `fntech2` on `127.0.0.1:26015`)**: `dm1` (*Place of Two Deaths*), Vulkan client spawned with fullbright health boxes (`b_bh25.bsp`), live chat echoed, clean disconnect — exit code `0`.
9. **Bidirectional NetQuake Protocol `15` & `.sav` interoperability against independent engine (`QuakeSpasm-Spiked` 0.93.2)**:
   - *Direction A (`QuakeSpasm-Spiked` `sv_protocol 15` server → `fnTech2` Vulkan client, UDP `26018`)*: handshake (`CCREQ_CONNECT` → `CCREP_ACCEPT` + `svc_stufftext "cmd pext"`), spawned in `dm1`, live chat echoed, screenshot verified.
   - *Direction B (`fnTech2.ded` Protocol `15` server → `QuakeSpasm-Spiked` client, UDP `26019`)*: `QSSClient entered the game`, live chat `QSSClient: Hello fnTech2 Server` received on `fntech2.ded`.
   - *Bidirectional `.sav` (`SAVEGAME_VERSION = 5`)*: `fnTech2` `e1m1` save loaded cleanly in `QuakeSpasm-Spiked` and re-saved (`94,151 B`), which then loaded cleanly back into `fnTech2` (`map=e1m1, time=1.64, edicts=165`, screenshot verified).
10. **Non-regression**: `q2re` (`win64-dev`, `game_x64.dll` + `Q2Game.kpf`, `base1`), classic `q2` (`win32-dev`, `gamex86.dll`, `base1`), and `q2-test` (`win32-dev`, `E:\Games\Q2TEST\gamex86.dll`, `demo1`) all booted and exited `0`.

## Open limitations

- Direct live wire/save interoperability against the unmodified 1997 `Winquake.exe` binary was attempted in the non-interactive Windows 11 terminal session, where `Winquake.exe` failed before socket initialization (`GetNumberOfConsoleInputEvents` / Win95 compatibility); bidirectional Protocol `15` and `.sav` interop above was therefore verified against independent NetQuake engine `QuakeSpasm-Spiked` 0.93.2, leaving an interactive desktop run against 1997 `Winquake.exe` as an open confirmation item.
- Full 4-episode + mission-pack playthroughs and subjective physical audio/controller checks remain open.
