# fnTech2 architecture overview

This is the maintainer's map of fnTech2: how one engine carries immutable id
Tech 2 game profiles, where each subsystem lives, and how changes are verified.
The rules every change must keep are in [AGENTS.md](../../AGENTS.md); the
evidence and open gates for each profile are in the
[compatibility ledger](COMPATIBILITY.md); building is described in the
[Build Guide](../../BUILD.md). Player-facing documentation is indexed in
[`docs/README.md`](../README.md).

## Lineage

fnTech2 builds on one GPL-2.0-or-later id Tech 2 engine baseline and mirrors
the unified-engine architecture of
[fnTech3](https://github.com/themuffinator/fnTech3):

- [Paril/q2repro](https://github.com/Paril/q2repro) (`rerelease-game` branch),
  pinned at `d9b759715e798cdba37200998607152480231850`, supplies the engine
  codebase (descended from [Q2PRO](https://github.com/skullernet/q2pro) and id
  Software's GPL Quake II release).
- [res2k/q2proto](https://github.com/res2k/q2proto), pinned at
  `17cdce41baa1032dee9e79cfe2f110a90f7b13e8`, supplies the wire and demo
  protocol layer (`q2proto/`).
- [WORR](https://github.com/DarkMatter-Productions/WORR) (GPL-2.0-or-later,
  `cae4f51b8c6a6cda5a18419ac54645c0a767adb9`) supplies the Vulkan renderer
  architecture, GLSL shaders, and shared OpenGL/Vulkan parity front-end
  adapted into `src/rend_vk/`, `src/renderer/`, and `src/refresh/`.

fnTech2 is engine-only and strictly `GPL-2.0-or-later`. It contains no retail
game data, maps, models, sounds, `Q2Game.kpf`, proprietary runtimes, or
reverse-engineered proprietary engine code (including the KEX engine). Every
profile is implemented from GPL-compatible baselines, public specifications,
and black-box interoperability against user-supplied legitimate installations.

## Profiles

### The catalog

[`inc/common/game_manager.h`](../../inc/common/game_manager.h),
[`inc/common/game_profile.h`](../../inc/common/game_profile.h),
[`src/common/game_profile.cpp`](../../src/common/game_profile.cpp), and
[`src/common/game_profile_engine.c`](../../src/common/game_profile_engine.c)
define the static profile catalog, deterministic archive-marker probing
(`Com_ProbeGameProfileMarkers`), archive/module precedence rules, and immutable
startup selector. Each catalog entry owns its compatibility-sensitive identity:
canonical key and aliases, display title, base directory, profile-scoped config
names, archive flags (`.pak`, `.pkz`, `.pk3`, `.kpf`, `.sin`, `DKPAK`, `ADAT`
`.dat`), store auto-discovery
policy, expected retail game-module ABI and architecture, single-player
enforcement (`single_player_only`), and supported protocol families.

| Profile | Aliases | Base directory | Discovery mode | Primary protocols | Retail module ABI / arch |
| --- | --- | --- | --- | --- | --- |
| `q1` | `quake`, `quake1`, `id1` | `id1` | Steam App `2310` / local | NetQuake `15`, FitzQuake `666`, RMQ `999`, `.dem` demos | QuakeC v6 bytecode VM (`progs.dat`, architecture-neutral x64/x86/Linux/macOS) |
| `q1re` | `quake1re`, `q1-rerelease`, `quake-rerelease` | `id1` | Steam App `2310` (`rerelease/`) / local | NetQuake `15`, FitzQuake `666`, RMQ `999`, `.dem` demos | QuakeC bytecode VM (`progs.dat`) + `QuakeEX.kpf` + optional online boundary |
| `qw` | `quakeworld`, `qworld`, `qwcl`, `qwsv` | `id1` (`qw/` layered) | Companion card / standalone `qw/` / explicit | QuakeWorld Protocol `28` (UDP `27500`), `.qwd` / `.mvd` demos (`26`–`28`) | QuakeC QW bytecode VM (`qwprogs.dat` CRC `54730`, architecture-neutral x64/x86/Linux/macOS) |
| `hexen2` | `hx2`, `hexen-2`, `hexenii`, `hexen-ii` | `data1` | Steam App `9060` / local | Raven `18` (v1.11), Raven `19` (v1.12 / *Portal of Praevus*), UDP `26900` | HexenC v6 bytecode VM (`progs.dat` / `progs2.dat`, architecture-neutral x64/x86/Linux/macOS) |
| `hw` | `hexenworld`, `h2w`, `hwcl`, `hwsv` | `data1` (`hw/` layered) | Companion card / standalone `hw/` / explicit | HexenWorld Protocol `24`–`26` + Raven static Huffman (UDP `26950`), `.qwd` demos | HexenC HW bytecode VM (`hwprogs.dat`, 5 official CRCs, 121 builtins, architecture-neutral x64/x86/Linux/macOS) |
| `q2` | `quake2`, `q2-retail` | `baseq2` | Classic Steam/GOG/local | Vanilla `34` (R1Q2 `35`, Q2PRO `36`, classic `26`–`34` demos) | Classic `GetGameAPI` v1/v2/v3 (`gamex86.dll`, Windows x86) |
| `q2-demo` | `q2demo`, `quake2-demo` | `baseq2` | Explicit (`-1`) | Legacy demo `26`–`34` | Classic demo `GetGameAPI` v1/v2/v3 + root-dir fallback (`gamex86.dll`, Windows x86) |
| `q2-test` | `q2test`, `quake2-test` | `baseq2` | Explicit (`-1`) | Protocol `25` demos, loopback `34` SP | Pre-release `GetGameAPI` v1, 42 imports (`gamex86.dll`, Windows x86) |
| `q2re` | `quake2re`, `q2-rerelease`, `rerelease` | `baseq2` | Rerelease Steam/GOG/Xbox | `Q2REPRO` (`1038`), `KEX` (`2023`), `KEX_DEMOS` (`2022`) | Rerelease `GetGameAPI` + `GetCGameAPI` (`game_x64.dll`, Windows x64) |
| `kmq2` | `kmquake2`, `lazarus`, `kmq2-lazarus` | `baseq2` | Companion card / explicit | KMQuake2 ABI (extended `1038` / `36`, `.pk3`, `.savz`, `.arena`) | KMQuake2 `0.20`–`0.21` / Lazarus `GetGameAPI` v3 (`kmq2gamex64.{dll,so,dylib}` x64 / `kmq2gamex86.dll` x86) |
| `gravitybone` | `gb`, `gravity-bone` | `baseq2` | Steam App `974090` / local | KMQuake2 ABI (loopback `1038`, SP-only) | KMQuake2 `GetGameAPI` v3, 47 imports (`kmq2gamex86.dll`, Windows x86) |
| `tfol` | `thirtyflightsofloving`, `thirty-flights-of-loving`, `thirtyflights` | `baseq2` | Steam App `214700` / local | KMQuake2 ABI (loopback `1038`, SP-only) | KMQuake2 0.20 `GetGameAPI` v3, 59 imports (`kmq2gamex86.dll` x86 / `kmq2gamex64.{dll,so,dylib}` x64) |
| `aqtion` | `aq2`, `action`, `actionquake2` | `action` | Steam App `1978800` / local | Q2PRO `36`, R1Q2 `35`, Vanilla `34`, `26`–`34` demos | Classic `GetGameAPI` v3 (`gamex86_64`/`gamex64`/`gamex86` in `action/` or `action/<platform>/`, x64/x86) |
| `dday` | `dday-normandy`, `ddaynormandy`, `normandy` | `dday` | Explicit (`-1`) / local | Q2PRO `36`, R1Q2 `35`, Vanilla `34`, `26`–`34` demos | Classic `GetGameAPI` v3 (`gamex86_64`/`gamex86` + `.real` fallback in `dday/` or `dday/<platform>/`, x64/x86) |
| `paintball2` | `pb2`, `pball`, `dpball` | `pball` | Explicit (`-1`) / local | Vanilla `34` (PB2 extensions), Q2PRO `36`, `26`–`34` demos | Classic `GetGameAPI` v3 (`pball/gamex86.dll` + `dp_botlib.dll`, Windows x86) |
| `kingpin` | `kp`, `kpin`, `kingpin-life-of-crime` | `main` | Steam App `38430` / GOG / Interplay / local | Kingpin Protocol `31`/`32` (default UDP `31510`, `.dm2` demos) | Kingpin `GetGameAPI` v3 (`main/gamex86.dll`, Retail 49-import & 1999 Demo 48-import auto-detected, Windows x86) |
| `sin` | `sin1`, `singold`, `sin-gold`, `sin_gold` | `base` | Steam App `1313` / local | Extended `1038`, `.dm2` `3436`, retail SiN `41` | SiN `GetGameApi` v13/v14, 90 imports (`gamex86.dll`, Windows x86) |
| `heretic2` | `htic2`, `heretic-ii`, `heretic-2`, `hereticii` | `base` | Explicit (`-1`) / local | Protocol `51` codec + `1038` transport (UDP `28910`), `.dm2` (`51`/`3436`) | Heretic II `GetGameAPI` v3, 77 imports (`base/gamex86.dll` + `Player.dll` + `H2Common.dll` via `quake2.dll` shim, Windows x86) |
| `daikatana` | `dk`, `dk1`, `john-romeros-daikatana` | `data` | Steam App `242980` / GOG / local | Q2PRO `36` (default UDP `27992`), `.dm2` demos | Built-in clean-room GPL runtime (`src/daikatana/`, architecture-neutral x64/x86/Linux/macOS; closed-source `dlls/*.dll` not loaded) |
| `anachronox` | `anox`, `anoxdata` | `anoxdata` | Steam App `242940` / local | Loopback Q2PRO `36` (SP-only), `.dm2` demos | Built-in clean-room RPG runtime (`FNTECH2_MODULE_ABI_ANACHRONOX`, architecture-neutral x64/x86/Linux/macOS) |
| `ufoai` | `ufo`, `ufo-ai`, `ufoalieninvasion` | `base` | Explicit (`-1`) / local | UFO:AI TCP Protocol `18` (port `27910`) | UFO:AI 2.5 `GetGameAPI` v10 (`base/game.dll`, Windows x86; 64-bit `game.dll`/`game.so` on x64) |
| `sof` | `soldieroffortune`, `sof1`, `sof-platinum`, `sof-gold` | `base` | GOG / local | Q2PRO `36` (admitting `37`, `3434`–`3436`) | Built-in clean-room `GetSoFGameAPI` (architecture-neutral x64/x86/Linux/macOS) |

### Selection, launcher, and immutability

`Com_InitGameProfile` in [`src/common/game_profile_engine.c`](../../src/common/game_profile_engine.c)
runs from `Qcommon_Init` ([`src/common/common.c`](../../src/common/common.c))
after early command-line `+set` parsing and `Sys_Init`, and strictly before
`FS_Init`, network initialization, or module loading:

1. `com_gameProfile` is registered `CVAR_NOSET` with default `"auto"`.
   An explicit canonical key or alias wins. An unknown value terminates
   immediately with `ERR_FATAL` listing valid profiles.
2. With `"auto"`, fnTech2 probes archive markers (`pak0.pak`, `pak0.pk3`,
   `pak0.sin`, `Htic2-0.pak`, `data/pak1.pak`, `anoxdata/*.dat`,
   `base/0ufos.pk3`, `QuakeEX.kpf`, `Q2Game.kpf`, `gfx.wad`, `strings.txt`,
   `progs.dat`) in
   `basedir`, application directories, and store paths via
   `Com_DetectGameProfile`, rejecting mixed or contradictory installations
   explicitly. Legacy `+set com_rerelease` is bridged into startup selection
   and locked read-only once activated.
3. Activation locks the internal active-profile pointer permanently for the
   process lifetime; any second activation attempt targeting a different
   profile triggers `ERR_FATAL`. After `Com_AddEarlyCommands(true)` finishes,
   `Com_LockGameProfileCvars` adds `CVAR_ROM` to both `com_gameProfile` and
   `com_rerelease`.
4. `gameList` prints the catalog, aliases, architecture boundaries, and active
   selection in the console.
5. The standalone SDL3 + Dear ImGui launcher (`src/launcher/`, built as
   `fntech2-launcher`) shares the exact same `game_profile.cpp` marker prober
   to discover Steam/GOG/Xbox/local/manual installs read-only and launch
   `fntech2` with explicit `+set com_gameProfile` and `+set basedir`.

### Per-profile cvar policy

[`inc/common/game_cvar_profile.h`](../../inc/common/game_cvar_profile.h) and
[`src/common/game_cvar_profile.c`](../../src/common/game_cvar_profile.c) provide
one declarative, table-driven source of truth for game-specific engine cvar
contracts across all twenty-two profiles (eliminating ad-hoc `Com_GameIs*()`
default ternaries and subsystem init-order overrides):

1. **Default & flag policy rules** (`Com_GameCvar_Resolve`): automatically
   applied inside `Cvar_Get()` ([`src/common/cvar.c`](../../src/common/cvar.c))
   for every engine/game registration once a profile is active. Immediately
   after `Com_ActivateGameProfileId()`, `Cvar_ApplyProfilePolicy()` re-bases
   any cvars registered prior to profile selection (such as `Con_Init()`'s
   `con_font`/`con_background` and `allow_download`) while preserving explicit
   early CLI `+set` values. Shared renderer flag-parity rules also enforce
   consistent `CVAR_ARCHIVE` flags across OpenGL and Vulkan, and strip
   profile-inappropriate `CVAR_USERINFO`/`CVAR_ARCHIVE`/`CVAR_LATCH` flags
   (e.g., `dogtag` on non-`q2re`, `skin` on NetQuake/Hexen II, `game` latch on
   Q1 runtime).
2. **Profile-scoped & pre-config cvar specs**: drive
   `Cvar_RegisterProfileEarlyCvars()` before `FS_AddConfigFiles(true)` so
   retail `default.cfg` writes target engine-owned archived cvars rather than
   untracked custom cvars, and expose `Com_GameCvar_IsAllowedForProfile()`.
3. **Post-`default.cfg` sanitization rules** (`Cvar_SanitizeProfileDefaultCfg`):
   executed inside `FS_AddConfigFiles()` strictly after retail `default.cfg`
   and strictly before the user's profile config (`fntech2_<profile>.cfg` or
   `fntech2_<profile>_server.cfg`), neutralizing legacy year-2000 retail
   settings (such as *Soldier of Fortune*'s `vid_gamma 0.0` / `vid_fullscreen 1`)
   without ever clobbering user-saved preferences.
4. **Authoritative default port table** (`Com_GameCvar_DefaultPort`): shared by
   `NET_DefaultPort()`, Q1/Hexen II/QW/HW networking, server browser, and
   `game_ui_spec.c` (lockstep-verified by `tests/game_cvar_profile_tests.c`).
5. **Diagnostics & presets integration**: `cvarprofile` prints the active
   profile's effective overrides, scoped cvars, default port, and sanitization
   rules in the console; [`src/client/presets.c`](../../src/client/presets.c)
   queries `Com_GameCvar_DefaultForProfile()` so experience presets stay
   aligned with the engine policy across all profiles.

## Boundaries and subsystems

### Filesystem and archives

[`src/common/files.c`](../../src/common/files.c) mounts `.pak` (including
72-byte Daikatana compressed `.pak` archives via `FS_DKMEM`), `.pkz`, `.pk3`,
`.kpf`, `.sin` (`SPAK`/`SRPK`), and Anachronox `ADAT` v9 `.dat` (`FS_ADAT`)
archives under the active profile's `FS_BaseGame()` directory (`id1`, `data1`,
`baseq2`, `action`, `dday`, `pball`, `main`, `base`, `data`, or `anoxdata`,
exposing `FS_ServerGameDir()` for server info and downloads) using
natural sorting (`src/common/natsort.c`, matching Rerelease precedence) and
embeds `fntech2.menu` (with a `q2repro.menu` compatibility alias). `FS_FindBaseDir`
queries Steam (`src/common/steam.c`), GOG, and Xbox/MS Store paths according to
the active profile's discovery policy and preserves any explicit `+set homedir`
without overwriting it with the Windows `Saved Games` rerelease path.
`FS_AddConfigFiles` loads the active profile's client or dedicated server
config (`Com_GameManagerConfigFile(profile, COM_DEDICATED)`) after `default.cfg`
and `Cvar_SanitizeProfileDefaultCfg()` so live `mod_switch` preserves user
bindings and video settings when entering a mod without its own config file. Shared Quake II
commercial expansion rules (`inc/common/q2_expansions.h`,
`src/common/q2_expansions.c`) govern *Zaero* and *Juggernaut* mod recognition,
Yamagi-compatible `sv_entfile` (`maps/<map>@<crc>.ent`) validation in
[`src/common/cmodel.c`](../../src/common/cmodel.c), streaming VFS `.cin`
fallback in [`src/client/cin.c`](../../src/client/cin.c), classic sound-table
overflow resilience (`sv_allow_index_overflow`) in
[`src/server/game.c`](../../src/server/game.c), honest `kmq2 ABI` module
classification in `FS_ListMods()` and [`src/common/gamedll.c`](../../src/common/gamedll.c),
and curated `MapDB` fallbacks with bounded BSP `worldspawn` title extraction in
[`src/common/mapdb.c`](../../src/common/mapdb.c).

### Game modules (`sgame` and `cgame`)

- [`src/common/gamedll.c`](../../src/common/gamedll.c) resolves profile-scoped
  game DLLs/SOs (`gamex86`, `gamex86_64`, `gamex64`, `gamex86_64.real`,
  `gamex86.real`, `game_x64`, `kmq2gamex86`, `kmq2gamex64`, `game.dll`/`game.so`)
  with explicit PE/ELF architecture diagnostics, AQtion/D-Day
  `<base_game>/<platform>/` subfolder lookup, and root-directory `gamex86.dll`
  fallback (after mod dir and base dir) for `q2`, `q2-demo`, `q2-test`, and
  `sin`.
- [`src/server/game.c`](../../src/server/game.c) hosts the server game
  boundary, delegating classic API v1/v2/v3, AQtion, and D-Day: Normandy modules
  through [`src/server/game3_proxy/game3_proxy.c`](../../src/server/game3_proxy/game3_proxy.c)
  (including `longjmp`-safe scoped `basedir` CWD handling for `aq2-tng`'s
  `action/action.ini` and `dday`'s `dday/motd.txt`, `dday/ents/*.ent`,
  `dday/campaigns/`, and `dday/navigation/`) and [`src/common/game3_convert.c`](../../src/common/game3_convert.c),
  delegating October 1997 `q2-test` modules through the isolated boundary in
  [`inc/shared/q2test_game.h`](../../inc/shared/q2test_game.h) and
  [`src/server/q2test_proxy/q2test_proxy.c`](../../src/server/q2test_proxy/q2test_proxy.c)
  (42 `game_import_t` entries, merged `FL_*`/`SVF_*` `svflags` translation,
  shape-validated `Q2T_SVC_TEMP_ENTITY`, and `Q2T_SVC_INVENTORY` padding), and
  delegating Blendo / KMQuake2 modules (`gravitybone`, `tfol`) through the
  isolated proxy in [`inc/shared/kmq2_game.h`](../../inc/shared/kmq2_game.h)
  and [`src/server/kmq2_proxy/`](../../src/server/kmq2_proxy/kmq2_proxy.c)
  (handling 47 `game_import_t` entries for Gravity Bone and 59 for TFoL,
  shadow `kmq2_cvar_t`, `LARGE_MAP_SIZE`
  `Kmq2_Pmove` + TFoL 4× fly speed, `svc_fog (21 → 27)` translation, custom
  Blendo TE tunneling, `renderfx` bit remapping, and save/load bridging).
  For Gravity Bone's [1,892-byte x86 edicts](2026-12-17-gravitybone-save-relocation.md),
  the proxy records the spawned map's effect callbacks by style and restores
  them after `ReadLevel`, before the next simulation frame. The disk layout
  and the shared edict prefix stay unchanged.
- [`src/server/save_classic.c`](../../src/server/save_classic.c) and
  [`src/server/save.c`](../../src/server/save.c) implement the pure
  bounds-checked retail classic savegame codecs (`server.ssv` and `137,216 B`
  `<map>.sv2` for `q2`/`q2-demo`/`q2-test`, plus Heretic II `64 B`-comment
  `server.ssv` and `123,136 B` `<map>.sv2` preserving the 24-slot contiguous
  `CS_STATUSBAR`, while preserving `SSV2` for `q2re`).
- [`inc/shared/heretic2_game.h`](../../inc/shared/heretic2_game.h),
  [`src/common/h2_quake2_shim.c`](../../src/common/h2_quake2_shim.c),
  [`src/common/h2_shim_host.c`](../../src/common/h2_shim_host.c),
  [`src/server/heretic2_proxy/`](../../src/server/heretic2_proxy/heretic2_proxy.c),
  [`inc/format/heretic2.h`](../../inc/format/heretic2.h),
  [`src/common/heretic2_assets.c`](../../src/common/heretic2_assets.c),
  [`inc/common/heretic2_proto.h`](../../inc/common/heretic2_proto.h),
  [`src/common/heretic2_proto.c`](../../src/common/heretic2_proto.c), and
  [`src/client/heretic2_client.c`](../../src/client/heretic2_client.c) implement
  the isolated Heretic II subsystem: frozen 77-import game ABI and clean-room
  Win32 x86 `quake2.dll` 9-export bridge (with pre-init preferred-base
  reservation for retail non-ASLR DLLs), `.m8`/`.m32`/16-node `.fm`/`.sp2`/
  `.fnt`/`.bk`/`pics/Skies/`/`H2_NormalizeSurfFlags` OpenGL+Vulkan parity,
  Protocol `51` codec (keeping `q2proto/` upstream-clean), damped third-person
  camera, clean-room Client Effects, and native `CS_STATUSBAR` HUD interpreter.
- [`inc/common/kmq2_script.h`](../../inc/common/kmq2_script.h) and
  [`src/common/kmq2_script.c`](../../src/common/kmq2_script.c) parse KMQuake2
  model `.script` files shared across both OpenGL (`src/refresh/mesh.c`) and
  Vulkan (`src/rend_vk/vk_entity.c`).
- [`inc/format/skm.h`](../../inc/format/skm.h) and
  [`src/common/skm.c`](../../src/common/skm.c) implement the bounds-checked
  hierarchical `SKM1`+`SKP` skeletal model baker (multi-mesh `pb2{r,b,p,y}.skin`
  team skins, `.skinlist` lookup) and Paintball 2 `hr4/` 4× texture & logical
  dimension helpers shared across OpenGL (`src/refresh/models.c`,
  `src/refresh/images.c`) and Vulkan (`src/rend_vk/vk_entity.c`,
  `src/rend_vk/vk_ui.c`).
- [`inc/format/mdx.h`](../../inc/format/mdx.h),
  [`src/common/mdx.c`](../../src/common/mdx.c),
  [`inc/shared/kingpin_game.h`](../../inc/shared/kingpin_game.h),
  [`inc/common/kingpin_proto.h`](../../inc/common/kingpin_proto.h),
  [`src/common/kingpin_proto.c`](../../src/common/kingpin_proto.c),
  [`src/server/kingpin_proxy/`](../../src/server/kingpin_proxy/kingpin_proxy.c),
  and [`src/client/kingpin_client.c`](../../src/client/kingpin_client.c)
  implement the isolated **Kingpin: Life of Crime** (`kingpin`) runtime:
  bounds-checked `IDPX` v4 multi-subobject MDX baker + per-subobject skin and
  hide-mask rendering across OpenGL and Vulkan (with embedded-palette `.pcx`
  and `.tga` wall/HUD/actor textures and conflict-free `SURF_ALPHA` →
  `SURF_ALPHATEST` `draw_flags`), frozen Retail & 1999 Demo ABI proxy with
  automatic runtime ABI detection (`StopRender`/`GetNumJuniors`, Demo
  `MAX_SOUNDS=256` `+128` configstring normalization, Demo `TE_*` boundary
  normalization, `longjmp`-safe scoped `basedir` CWD guard with `"."` shadow
  `basedir`, `Kingpin_Pmove`, `SV_SkinIndex`, `MDX_GetObjectBounds`, Base85
  savegame bridging), upstream-clean Protocol `31`/`32` wire & `.dm2` demo
  codec (`3104` configstrings, UDP `31510`), OpenAL `voice_pitch` + Kingpin
  sexed sounds, world fog, lightflares, directional `CS_JUNIORS`, and the
  Kingpin HUD/layout renderer.
- [`inc/format/sin.h`](../../inc/format/sin.h),
  [`src/common/sin_assets.c`](../../src/common/sin_assets.c),
  [`src/common/sin_model.c`](../../src/common/sin_model.c),
  [`inc/shared/sin_game.h`](../../inc/shared/sin_game.h), and
  [`src/server/sin_proxy/`](../../src/server/sin_proxy/sin_proxy.c) implement
  clean-room SiN (`sin`) asset and module support: `SPAK`/`SRPK` `.sin`
  archives, `RBSP` v1 maps (`180 B` texinfo, `36 B` faces, `16` lightmap
  styles, `BSPX`), `.swl` mipmapped paletted textures (256-slot magenta
  color-key transparency), `SDEF`+`SBM`+`SAM` animated models and `SPRT`
  sprites across OpenGL and Vulkan, `.mus` soundtracks (`src/client/sound/ogg.c`),
  SiN HUD (`HUD_DrawSiN()` in `src/client/screen.c`), and the isolated 90-slot
  `GetGameApi` v13/v14 server proxy with SiN `Sin_Pmove` and Möller–Trumbore
  `fulltrace` hit-location raycasting.
- [`inc/format/daikatana.h`](../../inc/format/daikatana.h),
  [`src/common/daikatana_assets.c`](../../src/common/daikatana_assets.c),
  [`inc/format/dkm.h`](../../inc/format/dkm.h), and
  [`src/common/dkm.c`](../../src/common/dkm.c) implement Daikatana's clean-room
  72-byte PAK decompression, `IBSP` v41 flag remapping, WAL v3, 8/24/32-bit BMP
  (+ magenta chroma-key), DKF font, `CVSC` XOR `0x96` `.vsc`, Microsoft IMA
  ADPCM (`0x0011`) WAV, and `DKMD` v1/v2 (11-10-11) multi-surface model baker
  shared across OpenGL, Vulkan, audio (`src/client/sound/mem.c`), and the
  architecture-neutral built-in server runtime
  ([`inc/daikatana/dk_game.h`](../../inc/daikatana/dk_game.h),
  `src/daikatana/`) plus native HUD
  ([`src/client/daikatana_hud.c`](../../src/client/daikatana_hud.c)).
- [`inc/format/sof.h`](../../inc/format/sof.h),
  [`src/common/sof_assets.c`](../../src/common/sof_assets.c),
  [`src/common/sof_ghoul.c`](../../src/common/sof_ghoul.c),
  [`src/sof/sof_game.c`](../../src/sof/sof_game.c), and
  [`src/client/sof_hud.c`](../../src/client/sof_hud.c) implement the clean-room
  Soldier of Fortune (`sof`) subsystem: `.m32` v4, `.ifl`, `.adp` 4-bit IMA
  ADPCM, `pics/sky/*.txt`, `.fnt`, `.rof`, `.sp`, `.ghb` GHOUL loading,
  `IBSP` v46 world faces/leaves (`src/common/bsp_template.c`), the built-in
  architecture-neutral `GetSoFGameAPI` server runtime, and the native
  `pics/interface2` HUD across OpenGL and Vulkan.
- [`inc/q1/`](../../inc/q1/q1_defs.h) and [`src/q1/`](../../src/q1/q1_progs.c)
  implement the self-contained **Quake 1** (`q1`), **Quake Rerelease** (`q1re`),
  **QuakeWorld** (`qw`), and **Hexen II** (`hexen2`) bytecode-VM runtimes when
  selected at startup:
  WAD2/`palette.lmp`/`QPIC`/`CONCHARS` decoding (`q1_wad.c`),
  BSP29/`2PSB`/`BSP2`/`BSPX`/`.lit`/HDR `LIT2` + QuakeWorld MD4 `qw_checksum`/
  `qw_checksum2` + scrolling sky & Vulkan sky
  cubemap baking (`q1_bsp.c`), MDL `IDPO` v6 / `RAPO` v50 / SPR `IDSP` v1 & v2 /
  standalone item `.bsp` / Remaster `.md5mesh`+`.lmp` bakers (`q1_model.c`),
  64-bit-safe QuakeC v6 / FTE v7 (`PR_EXT_QC_32BIT`) + isolated CSQC
  (`q1_csqc.c`) + QuakeWorld `qwprogs.dat` (`CRC 54730`, `qw_pr_cmds.c` builtins
  `#0..#82`, Protocol `28` netchan/delta/OOB/demos in `qw_defs.h`, `qw_common.c`,
  `qw_pmove.c`, `qw_sv.c`, `qw_cl.c`, UDP `27500`) + HexenC v6 (`h2_defs.h`,
  `h2_*.c`, 118 builtins, 8-hull BSP29,
  6-hull physics & `movechain`, hub persistence, `H2_CE_*`, Raven Protocols
  `18`/`19`, UDP `26900`) VMs, `effectinfo.txt` (`q1_effectinfo.c`),
  `q1_loc.c` (`$qc_*` localization), retail `SAVEGAME_VERSION = 5` `.sav`
  savegames (`q1_save.c`), NetQuake `15`/`666`/`999` loopback, UDP & relay
  transport (`q1_net.c`), and native Status Bars/HUDs/Menus (`q1_sbar.c`,
  `q1_menu.c`, `q1_slist.c`) feeding both the OpenGL and Vulkan renderers.
- [`inc/format/anachronox.h`](../../inc/format/anachronox.h),
  [`inc/format/anox_model.h`](../../inc/format/anox_model.h),
  [`src/common/anox_assets.c`](../../src/common/anox_assets.c),
  [`src/common/anox_model.c`](../../src/common/anox_model.c),
  [`src/anachronox/`](../../src/anachronox/anox_game.c), and
  [`src/client/anox_hud.c`](../../src/client/anox_hud.c) implement the
  strictly clean-room Anachronox (`anachronox`) subsystem: `ADAT` v9 `.dat`
  archive mounting (all 11 retail archives), `ATD1`/8-24-32-bit `BMP` textures,
  multi-surface `MD2` v15 (`ver_hi=0/1/2`) & `MDA1` model baking with two-sided
  alpha-tested foliage on OpenGL and Vulkan, `entity.dat`/`.gdb`/`textureinfo.dat`/
  `.ape`/`.bed` parsers, an architecture-neutral built-in RPG server runtime
  with cross-process JSON saves, and the native `GRAPHICS.dat` HUD.
- [`inc/ufoai/ufoai_bridge.h`](../../inc/ufoai/ufoai_bridge.h) and
  `src/ufoai/` implement the UFO: Alien Invasion 2.5 (`ufoai`) runtime when the
  `ufoai` startup profile is selected: BSP v78 multi-tile loading, Random Map
  Assembly (`sv_rma`), 3D grid routing/tracing, `.ufo` script parser, native
  `base/game.dll` (`GAME_API_VERSION = 10`) server boundary with PE/ELF
  architecture checking, TCP Protocol `18` networking, Battlescape, Campaign
  (`HARD_LINKED_CGAME=1`: 3D Earth Geoscape, 2D map, PHALANX bases, research,
  equipment, and self-contained C++ XML `.savx` saves), self-contained GNU `.mo`
  i18n (`cl_i18n.cpp`), FreeType 2 TrueType font rasterizer, OpenAL Soft +
  FFmpeg audio bridge, and declarative UI engine driving fnTech2's unified
  OpenGL (`src/refresh/mesh3d.c`) and Vulkan (`src/rend_vk/vk_mesh3d.{h,c}`)
  `R_Mesh3D`/`R_UI` renderer bridge with live `r_renderer` switching.
- [`src/client/cgame.c`](../../src/client/cgame.c) and
  [`src/client/cgame_classic.c`](../../src/client/cgame_classic.c) host
  rerelease `GetCGameAPI` and classic/Blendo client-side presentation
  respectively.

The [Blendo camera and lighting paths](2026-12-18-blendo-lighting.md) use the active
profile, including when Thirty Flights runs bundled Gravity Bone. The
client translates the two KMQuake2 bloom stats into bounded render
parameters. OpenGL embeds `src/renderer/blendo_bloom.glsl` and Vulkan
includes it in the prefilter shader and its provenance hash. Linear
and HDR pipelines keep the general bloom chain. On the original maps
the world supplies model light and the nearest surface receives the
shadow, so a moving lift can receive shadows without relighting its
passengers.

### Protocols and demos (`q2proto`) and optional online boundary

`q2proto/` (`q2proto_proto_vanilla.c`, `q2proto_proto_r1q2.c`,
`q2proto_proto_q2pro.c`, `q2proto_proto_q2repro.c`, `q2proto_proto_kex.c`)
combined with `src/common/q2proto-glue.c`, `src/common/q2proto-packing.c`,
`src/common/q2proto_shared.c` (`Q2PROTO_ParseChallenge` plain retail `3.20`
challenge fallback), and [`src/client/demo_q2test.c`](../../src/client/demo_q2test.c)
(bounds-checked Protocol `25` demo decoder) provides the wire and demo codec
layer with profile-strict protocol admission while keeping `q2proto/`
upstream-clean.

For `q1re` and `q2re`, [`inc/common/online_provider_api.h`](../../inc/common/online_provider_api.h),
[`src/common/online.c`](../../src/common/online.c), and
[`src/q1/q1_online.c`](../../src/q1/q1_online.c) define an optional, clean-room
C provider boundary and virtual relay transport (`NA_RELAY` / `q1_net_relay_ops_t`)
that stays quietly unavailable with zero console noise or synthesized state in
engine-only distributions (maintainer details in
[`ONLINE_SERVICES_ABI.md`](ONLINE_SERVICES_ABI.md)).

### Renderer, UI, audio, input, and desktop runtime

- **Enhanced liquids** use a shared, fixed-step shallow-water solver on
  High and Ultra. `liquid_scene.c` groups connected BSP faces and identifies
  stream directions and waterfall outlets. `liquid_flow.c` evolves elevation,
  horizontal velocities and foam inside each wet mask. `liquid_volume.c`
  samples the bed and couples a local 32 × 32 × 6 pressure-projected grid to
  the fine surface. Submerged motion and falling water drive circulation.
  `liquid_scene.c` transports discharge down each active fall, resolves
  waterline obstacles from renderer bounds and advances suspended particles.
  Both renderers read the same slope, elevation and foam atlas and falling
  sheet data. Classic bypasses the simulation. Module physics, collision and
  water levels stay independent. See the [surface tests](2026-12-16-shallow-water.md)
  and [subsurface tests](2026-12-16-liquid-volume.md).

- **Renderer (`PERF-01`–`PERF-13`, `REND-01`–`REND-04`, `REND-06`–`REND-20`)**: `src/renderer/` provides the modular
  in-process `refexport_t` dispatch layer (`r_renderer` = `opengl` or `vulkan`,
  selectable from Video Setup or console with live switching and automatic
  OpenGL fallback), shared view setup, shadow front-end (`shadow_frontend.c`
  with adaptive tiers, `80–90%` dual-watermark VRAM auto-budgeting, per-face
  cube invalidation, and copy-free dual-cube static/dynamic split),
  `16×8×24` compute clustered dynamic lighting (`light_cluster.c`), truthful
  4-tier hardware capability ladder (`hw_caps.c`, `r_renderTier`), shared frame
  render-graph (`render_graph.c`), double-buffered immutable frame snapshot
  (`frame_snapshot.c`), cross-map texture LRU (`tex_lru.c`), progressive mip
  streaming & unified 5-category residency (`asset_residency.c`, `listAssetResidency`),
  load-stage profiler (`load_profiler.c`), DDS BC1–BC7 / KTX2 / PNG / JPG / TGA
  image codecs (`dds.c`, `ktx2.c`, `image_codec.c`), Forward+ SSR / contact shadows
  (`ssr.c`), CAS / opt-in Halton TAA (`taa.c`), projected light cookies / octahedral gobos /
  IESNA LM-63 profiles & HDR coronas (`light_cookies.c`), clean-room `64×64`
  Void-and-Cluster blue noise & 3D strip LUTs (`blue_noise.c`), generalized
  1-bounce portals & security cameras (`portals.c`), crease-preserving Phong
  model subdivision (`model_subdiv.c`), clean-room `glTF 2.0` replacement loader
  (`gltf_loader.c`), versioned `fntech2.sky3d` 3D portal sky replacements
  (`REND-23`: `inc/renderer/sky3d.h`, `src/renderer/sky3d.c`,
  `src/refresh/sky3d_gl.{h,c}`, `src/rend_vk/vk_sky3d.{h,c}`, format spec in
  [`docs/SKY3D_FORMAT.md`](../SKY3D_FORMAT.md)), era-authentic retro/CRT parameters (`inc/renderer/retro_params.h`,
  `inc/renderer/crt_params.h`), and unified `gl_*`/`vk_*`/`r_*` cvar
  synchronization (`cvar_sync.c`).
  `src/common/jobs.c` supplies the bounded parallel job system (parallel
  `pvs2`, archive I/O, Vulkan secondary shadow recording, and cold pipeline
  warming), while `src/common/fs_index.c` supplies the `O(1)` loose-dir VFS
  index.
  - **OpenGL** (`src/refresh/`): unified GLSL + legacy renderer with persistent
    coherent rings, disk-cached shader binaries, GPU compute lightstyles, GPU
    instancing, bindless MDI & compute culling, GPU-resident shadowmaps +
    classic planar `gl_shadows`, bloom, HDR/auto-exposure, optical bokeh DOF,
    color correction/LUT, era-authentic retro/CRT stages, `R_Mesh3D` (`mesh3d.c`),
    and `common/aspect.h` FOV/UI scaling.
  - **Vulkan** (`src/rend_vk/`): dynamic `VK_NO_PROTOTYPES` Vulkan 1.0 backend
    (`qvk.{h,c}`, loading `vulkan-1.dll` / `libvulkan.so.1` / `libvulkan.1.dylib`
    on both x64 and x86 without static loader linkage) with slab VRAM
    suballocation (`vk_alloc.c`, 4-stage 32-bit OOM fallback), disk-persisted &
    parallel-warmed `VkPipelineCache`, embedded SPIR-V shaders, concurrent
    render-thread shadow/world prep, descriptor-indexed bindless MDI & compute
    culling, GPU compute lightstyles, GPU-resident shadowmaps + classic planar
    `gl_shadows`, bloom/DOF/HDR/color correction/retro/CRT post-processing,
    `R_Mesh3D` (`vk_mesh3d.{h,c}`), logical `.wal`/`.pcx` override dimensions,
    and `common/aspect.h` parity. Linear HDR (`REND-09`), zero-tweak realtime
    lighting / automatic map-light & GI extraction / unified Sun CSM (`REND-11`),
    unified legacy + PBR materials, tangent frames, POM, BSPX deluxemaps,
    IBL/probes, SSS, clearcoat & outdoor weather wetness (`REND-10`, `REND-16`),
    scalable compute-froxel / Tier 1 raymarched volumetric lighting & fog
    (`REND-12`), Forward+ Hi-Z SSR & contact shadows (`REND-14`), single-TMU
    light cookies/gobos/IES, HDR coronas & `r_realtime_gi 3` dynamic GI
    (`REND-15`), optional 1-bounce portals & security cameras (`REND-17`),
    blue-noise Vogel-disk PCF / cutout shadow dithering / lit smoke / reactive
    decals / scotopic & 3D strip LUTs (`REND-18`), CAS upscale & opt-in Halton
    TAA/TAAU (`REND-19`), and crease-preserving model subdivision + `glTF 2.0`
    replacement models (`REND-20`) are landed across both backends; optional
    path tracing (`OPT-01`) remains deferred roadmap work.
  - **External `.relight` (`RLIT` v1.0, `slopmap2`)**:
    [`inc/common/relight.h`](../../inc/common/relight.h) and
    [`src/common/relight.c`](../../src/common/relight.c) implement a clean-room
    `RLIT` v1.0 external relight container loader shared across `BSP_Load`
    (`src/common/bsp.c`), `BSP_LoadQ1` (`src/q1/q1_bsp.c`), and both OpenGL
    and Vulkan backends without mutating `.bsp` files or `bsp->checksum`. It
    verifies header/payload IEEE 802.3 CRC-32, MD4 checksum, FIPS 180-4
    SHA-256, and canonical `SLOP_GEOM_V1` geometry hashes across all nine
    `slopmap2` BSP families (`q1_bsp29`, `q1_bsp2`, `q1_bsp2rmq`, `h2_bsp29`,
    `h2_bsp2`, `h2_bsp2rmq`, `hl_bsp30`, `q2_ibsp38`, `q2_qbism38`),
    decompresses RFC 1950 zlib lumps, enforces forward-compatibility rules,
    and applies binary and JSON relight lumps (`LIGHTING`, `RGBLIGHTING`,
    `LIGHTING_E5BGR9`, `INDIRECT_RGBLIGHTING`, `INDIRECT_HDRLIGHTING`,
    `LIGHTINGDIR`, `LMOFFSET`, `LMSHIFT`, `DECOUPLED_LM`, `LMSTYLE`/`LMSTYLE16`
    including >4 styles/face, `FACENORMALS`, `LIGHTGRID_OCTREE`, `LIGHTGRIDS`,
    `LIGHTGRID_OCTREE_HDR`, `LIGHTGRIDS_HDR`, `ENTITY_LIGHTS`,
    `LIGHTING_ENTITIES`, `LIGHTSTYLES`, `COLOR_PIPELINE`, `ATMOSPHERE`,
    `SURFACE_MATERIALS`, `REFLECTION_PROBES`, `METADATA`, `LIGHTING_SETTINGS`).
    Controlled via `r_relight`, `r_relight_verify`, `r_relight_variant`,
    `r_relight_indirect`, `r_relight_color_pipeline`, `r_relight_atmosphere`,
    and `r_relight_deluxemap`, and inspected with `relightinfo`,
    `relightcheck`, and `bsplist verbose` (`FS_EXT_BIT_RELIGHT`).
- **UI & 14-tier Experience Presets**: `src/client/presets.c`
  (`inc/client/presets.h`) owns the shared **14-tier** vanilla-to-modern &
  era-authentic retro experience preset ladder (`Vanilla / Purist`, `Retro CRT`,
  `Software (1997)`, `Rendition Verite (1996)`, `Matrox Mystique (1996)`,
  `PowerVR PCX2 (1997)`, `3dfx Voodoo2`, `PlayStation 1`, `Nintendo 64`,
  `Low Power`, `Competitive`, `Balanced`, `Quality`, `Ultra`), truthful live
  hardware auto-detect, 15-second Keep-or-Revert transactional display guard,
  per-row reset marks, and dependent-row capability gates across console,
  classic UI, and modern UI. `src/client/ui/` provides the classic built-in
  menu framework (`fntech2.menu`, `mapdb.json` episode/level browser,
  Mods/Maps/Demo/Server browsers) alongside `src/client/wheel.c` (rerelease
  weapon wheel and carousel), `src/q1/q1_menu.c` (`q1`/`q1re`/`hexen2` native
  menus), and `src/ufoai/` declarative UI. When built with `-Drmlui`,
  `src/client/ui_rmlui/` provides the default MIT `RmlUi 6.3` + FreeType 2
  retained modern UI behind a narrow `extern "C"` client facade
  (`inc/client/ui_modern.h`, `ui_backend modern|classic`, defaulting to
  `modern` with zero overhead when switched to `classic`) driven by symmetric OpenGL
  (`src/refresh/draw.c`) and Vulkan (`src/rend_vk/vk_ui.c`) `refexport_t` 2D
  geometry and sub-rect upload hooks ([`RMLUI_MODERN_UI.md`](RMLUI_MODERN_UI.md),
  [2026-12-12 record](2026-12-12-rmlui-modern-ui.md)).
  The retained menu and console share one pointer. The client draws its
  cached arrow or I-beam above the on-screen keyboard and hides the system
  cursor only after it can draw the replacement inside the focused window.
  `FNTECH2_UICAP_CAREER` selects `blendo.rml` for `gravitybone` and `tfol`.
  Classic resolves `ifprofile blendo` for shared rows and tests the individual
  keys for each game's artwork, commands, credits and save slots.
  Standalone Gravity Bone offers 19 manual slots. [Thirty Flights](2026-12-18-tfol-menus-and-reloads.md)
  reserves `save1` for checkpoints and offers 23 manual slots. Its Career menu
  sets commentary before running the mounted `newgame` or `gravitybonegame`
  alias. Both stories keep the same TFoL profile and module.
- **Audio & Input**: `src/client/sound/` provides OpenAL Soft with EFX reverb
  (`al_reverb`), live device hotplug & disconnect recovery (`qal_hotplug.c`),
  selectable output devices, HRTF, Doppler, `s_bsp_soundpos`, classic Software
  DMA fallback (`dma.c`), and FFmpeg-backed music/cinematics (`ogg.c`,
  `.ogg`/`.mp3`/`.wav`/IMA ADPCM/`.adp`/`.cin`/`.roq`/`.smk`/`.ogv`).
  `src/client/input_policy.c`, `gamepad.c`, and `gamepad_motion.c` implement
  low-latency raw/CPI mouse input, cross-backend SDL3 gamepads, gravity-aligned
  RWS gyro aiming, Flick Stick, outer-rim boost, and 12-voice combat/audio
  haptics with gyro dampening.
- **Desktop & Core Lifecycle (`CORE-01`–`CORE-04`)**: `src/client/vid_policy.c`,
  `save_ui.c`, `mod_config.c`, `src/common/game_icon.cpp`, and
  `src/common/mem_budget.c` provide borderless windowed fullscreen
  (`vid_fullscreen 0/1/2`), multi-monitor `vid_display`, `vid_restart fast`
  window reuse, Alt+Tab-safe FBO gamma (`r_ignorehwgamma 1`), atomic rotating
  quicksaves/autosaves, `cl_loadpaused`, CRC-verified `sv_map_fixes`, per-mod
  delta config isolation, high-DPI per-game window icons (`cl_gameIcon`),
  `com_headless 2`, and Win32 `/LARGEADDRESSAWARE` + graceful OOM budgets.

### Bots and runtime navigation

- **Facade and profile isolation**: [`inc/server/bot_api.h`](../../inc/server/bot_api.h),
  [`inc/server/bot.h`](../../inc/server/bot.h), and
  [`src/server/bot_bridge.c`](../../src/server/bot_bridge.c) define a narrow
  `extern "C"` server facade keeping all engine-internal bot types isolated from
  frozen `q2re` (`inc/shared/game.h`) and classic `q2` (`game3_proxy`) POD
  layouts. Bots occupy real server client slots (`client_t::is_bot`), emit
  standard `usercmd_t`, and drive both native `q2re` callbacks and classic `q2`
  `ClientCommand` / model-path classification transparently.
- **Zero-authoring runtime navigation (`src/bot/nav_*.{hpp,cpp}`)**: builds
  multi-hull Recast/Detour polygon navmeshes (`subprojects/recastnavigation.wrap`,
  zlib) directly from live BSP collision brushes (working identically in
  headless `fntech2.ded` and `fntech2`), layered with sparse 3D `VolumeNav`
  swimming/flying cells, certified water-jump exits, automatic entity and
  ballistic portal synthesis (`func_door`, `func_plat`, `trigger_teleport`,
  `trigger_push`, `CONTENTS_LADDER`, physics-proven drops/jumps), precomputed
  WCC/SCC directed reachability quick-rejects, single-source Dijkstra cost
  fields with branch-and-bound early exit, collision-verified safe
  string-pulling, zlib `.fnnav` disk caching (`navcache/`), and full
  `GetPathToGoal` routing. Optional `bot_nav_backend legacy` preserves the
  legacy `.nav` file loader (`src/server/nav.c`).
- **Bot brain (`src/bot/bot_*.{hpp,cpp}`)**: resolves a 3-layer data-driven
  trait stack (continuous skill curve `1..5` with reflected variance, orthogonal
  play styles, and sparse character modifiers with hard bounds) once per spawn
  into a flat cache-hot POD `BotTraits` struct. Subsystems include budgeted
  multi-point perception with a 64-slot PVS/PHS row cache and hearing ring
  buffer, human spring-damper aim physics with bounded under-pressure mistakes,
  stateless `BotCombat` shot safety and projectile dodging, decoupled movement
  with fall/hazard guards and air recovery, stateless deterministic
  `BotObjective` team-role allocation (CTF, Freeze Tag, Horde, Co-op), utility
  tactics with witnessed item respawn timing, separate `.chat` banks with typing
  delay and throttling, and a 257-bucket quarter-ms frame profiler
  (`bot_profile`, `bot_status`, `nav_info`, `nav_build`, `addbot`, `addbots`,
  `bot_startmatch`, `removebot`, `kickbots`). One-click Start Server bot
  controls (`rules`, `bot_startCount`, `bot_skill`, `bot_minClients`, and
  `bot_startmatch`) are exposed synchronously in both classic `fntech2.menu`
  and modern RmlUi `multiplayer.rml`, while `bot_enable 0` guarantees zero
  server-frame or navmesh overhead in bot-free matches and demos.

## Verification

- `meson test -C <builddir>` runs C/C++ unit tests (`aspect_tests`,
  `input_policy_tests`, `game_profile_tests`, `launcher_core_tests`,
  `kmq2_abi_tests`, `sin_compat_tests`, `q2_classic_compat_tests`,
  `zaero_juggernaut_compat_tests`, `skm_tests`, `kingpin_compat_tests`,
  `daikatana_compat_tests`, `q1_compat_tests`, `q1_lightgrid_ref_tests`,
  `heretic2_compat_tests`, `anachronox_compat_tests`, `ufoai_compat_tests`,
  `sof_compat_tests`, `hexen2_compat_tests`, `sdl3_tests`, `renderer_tests`,
  `jobs_tests`, `perf_loading_tests`, `bot_core_tests`, `bot_nav_tests`,
  `bot_combat_tests`, `online_provider_tests`, `presets_tests`,
  `audio_hotplug_tests`, `gamepad_motion_tests`, `core_features_tests`,
  `rmlui_core_tests`, `relight_tests`, `libpng:pngtest`);
  `rmlui_bench` benchmarks RmlUi frame and layout budgets across 720p–4K.
- `tests/bot_soak_test.py` runs headless multi-bot soak and p95 frame-time
  verification against user-supplied retail installations with isolated
  `.tmp/` home directories.
- `python -m pytest` runs the Python source and documentation contract suite
  (`tests/*_tests.py`).
- Dated evidence records under `docs/fntech2/` pair human-readable Markdown
  reports (`YYYY-MM-DD-<slug>.md`) with machine-readable JSON companions
  (`YYYY-MM-DD-<slug>.json`).
