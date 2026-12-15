# Getting Started with fnTech2

fnTech2 is a unified, engine-only source port built to appeal to **every id Tech
2 player — from strict 1996–1998 purists and retro-hardware fans to competitive
speedrunners and modern high-refresh remaster enthusiasts**. Currently spanning
twenty-two profiles across nineteen id Tech 2 titles, it includes no game data,
maps, models, sounds, or retail game modules — point it at your own legitimate
installations (or run [`fntech2-launcher`](LAUNCHER.md) to discover them
automatically) and fnTech2 reads them without modifying them.

## 1. Easiest start: `fntech2-launcher`

Run `fntech2-launcher.exe` (or `./fntech2-launcher` on Linux/macOS):

1. It scans your Steam, GOG, Xbox/Microsoft Store, and common local folders
   read-only and lists every discovered id Tech 2 title.
2. Click any playable card to pick a **Mod / Expansion**, **Map**, and
   **Skill** directly inline.
3. Click **Launch**. In a unified Windows package, the launcher automatically
   dispatches `win64/fntech2.exe` or `win32/fntech2.exe` to match each title's
   native-module architecture.

## 2. Choose a profile from the command line

fnTech2 locks a single immutable game profile before loading files, network
protocols, or game modules. Pass `+set com_gameProfile <profile>` (or omit it /
pass `auto` for deterministic marker detection):

| Lineage | Profile | Aliases | Target game |
| --- | --- | --- | --- |
| Quake | `q1` | `quake`, `quake1`, `id1` | Retail Quake (`id1`), official mission packs (`hipnotic`, `rogue`), and QuakeC/CSQC mods |
| Quake | `q1re` | `quake1re`, `q1-rerelease`, `quake-rerelease` | 2021 Quake Rerelease (`QuakeEX.kpf` + `id1/`, `dopa`, `mg1`) |
| Quake | `qw` | `quakeworld`, `qworld`, `qwcl`, `qwsv` | QuakeWorld (`qw/` over `id1/`, Protocol `28`, `qwprogs.dat`) |
| Quake | `hexen2` | `hx2`, `hexen-2`, `hexenii`, `hexen-ii` | Hexen II (`data1`), *Portal of Praevus* (`portals`), Hexen II Demo, and HexenC mods |
| Quake | `hw` | `hexenworld`, `h2w`, `hwcl`, `hwsv` | HexenWorld (`hw/` + optional `portals/` over `data1/`, Protocols `24`–`26`, Siege) |
| Quake II | `q2` | `quake2`, `q2-retail` | Classic retail Quake II (`3.05`–`3.20`/`3.21`), mission packs (`xatrix`, `rogue`, `ctf`), commercial expansions (*Zaero*, *Juggernaut*), and mods |
| Quake II | `q2-demo` | `q2demo`, `quake2-demo` | Official Quake II shareware / demo releases (`3.05`–`3.20`) |
| Quake II | `q2-test` | `q2test`, `quake2-test` | October 1997 pre-release `q2test` |
| Quake II | `q2re` | `quake2re`, `q2-rerelease`, `rerelease` | 2023 Quake II Rerelease (all 5 campaigns) |
| Quake II | `kmq2` | `kmquake2`, `lazarus`, `kmq2-lazarus` | General KMQuake2 `0.20`–`0.21` & Lazarus campaigns/mods (`.pk3`, `.savz`, `.arena`, world/model `.script`) |
| Licensee | `sin` | `sin1`, `singold`, `sin-gold`, `sin_gold` | SiN / SiN Gold (1998 Ritual Entertainment) and *Wages of Sin* (`+set game 2015`) |
| Licensee | `heretic2` | `htic2`, `heretic-ii`, `heretic-2`, `hereticii` | Heretic II (1998 Raven Software / Activision) |
| Licensee | `kingpin` | `kp`, `kpin`, `kingpin-life-of-crime` | Kingpin: Life of Crime (1999 Xatrix / Interplay) |
| Licensee | `daikatana` | `dk`, `dk1`, `john-romeros-daikatana` | John Romero's Daikatana (2000 Ion Storm) |
| Licensee | `sof` | `soldieroffortune`, `sof1`, `sof-platinum`, `sof-gold` | Soldier of Fortune (2000 Raven Software / Activision) |
| Licensee | `anachronox` | `anox`, `anoxdata` | Anachronox (2001 Ion Storm) |
| Standalone | `gravitybone` | `gb`, `gravity-bone` | Gravity Bone (2008 Blendo Games / KMQuake2) |
| Standalone | `tfol` | `thirtyflightsofloving`, `thirty-flights-of-loving`, `thirtyflights` | Thirty Flights of Loving (2012 Blendo Games / KMQuake2) |
| Standalone | `aqtion` | `aq2`, `action`, `actionquake2` | AQtion / Action Quake 2 Standalone |
| Standalone | `dday` | `dday-normandy`, `ddaynormandy`, `normandy` | D-Day: Normandy Standalone |
| Standalone | `paintball2` | `pb2`, `pball`, `dpball` | Digital Paint: Paintball 2 |
| Standalone | `ufoai` | `ufo`, `ufo-ai`, `ufoalieninvasion` | UFO: Alien Invasion 2.5 |

With `auto`, fnTech2 probes deterministic archive markers (`pak0.pak`,
`pak0.pk3`, `pak0.sin`, `Htic2-0.pak`, `data/pak1.pak`, `anoxdata/*.dat`,
`base/0ufos.pk3`, `QuakeEX.kpf`, `Q2Game.kpf`, `gfx.wad`, `strings.txt`,
`progs.dat`) in `basedir`, application directories, and store paths, rejecting
missing or mixed-game folders with an actionable error. Legacy
`+set com_rerelease` is bridged into startup selection and locked read-only.

Run `gameList` in the console at any time to see every profile, its module
architecture boundary, and which profile is active.

## 3. Specify game and writable home folders

Always keep your writable configs, saves, logs, and screenshots separate from
the read-only game installation using `basedir` and `homedir`:

```powershell
# Quake 1 & Quake Rerelease (Win64/Win32/Linux/macOS; add -hipnotic, -rogue, or -game <mod>)
.\fntech2.exe +set com_gameProfile q1 +set basedir "<Quake 1 folder>" +set homedir ".\.tmp\q1-home" +set vid_fullscreen 0
.\fntech2.exe +set com_gameProfile q1re +set basedir "<Quake Rerelease folder>" +set homedir ".\.tmp\q1re-home" +set vid_fullscreen 0

# Hexen II (Win64/Win32/Linux/macOS; add -portals for Portal of Praevus)
.\fntech2.exe +set com_gameProfile hexen2 +set basedir "<Hexen II folder>" +set homedir ".\.tmp\hexen2-home" +set vid_fullscreen 0

# Quake II Rerelease (Win64 build; add +set r_renderer vulkan to start on Vulkan)
.\fntech2.exe +set com_gameProfile q2re +set basedir "C:\Program Files (x86)\Steam\steamapps\common\Quake 2\rerelease" +set homedir ".\.tmp\q2re-home" +set vid_fullscreen 0

# Classic Quake II retail (Win32 x86 build; use +set game xatrix/rogue/ctf or -zaero / -juggernaut)
.\fntech2.exe +set com_gameProfile q2 +set basedir "<Quake II folder>" +set homedir ".\.tmp\q2-home" +set game xatrix +set vid_fullscreen 0

# Quake II Demo or Q2Test (Win32 x86 build)
.\fntech2.exe +set com_gameProfile q2-demo +set basedir "<Quake II Demo folder>" +set homedir ".\.tmp\q2demo-home" +set vid_fullscreen 0
.\fntech2.exe +set com_gameProfile q2-test +set basedir "<Q2Test folder>" +set homedir ".\.tmp\q2test-home" +set vid_fullscreen 0

# Commercial licensees & standalone titles (see docs/GAMES.md for x64 vs x86 requirements)
.\fntech2.exe +set com_gameProfile kingpin +set basedir "<Kingpin folder>" +set homedir ".\.tmp\kingpin-home" +set vid_fullscreen 0
.\fntech2.exe +set com_gameProfile heretic2 +set basedir "<Heretic II folder>" +set homedir ".\.tmp\h2-home" +set vid_fullscreen 0
.\fntech2.exe +set com_gameProfile daikatana +set basedir "<Daikatana folder>" +set homedir ".\.tmp\daikatana-home" +set vid_fullscreen 0
.\fntech2.exe +set com_gameProfile sof +set basedir "<Soldier of Fortune folder>" +set homedir ".\.tmp\sof-home" +set vid_fullscreen 0
.\fntech2.exe +set com_gameProfile anachronox +set basedir "<Anachronox folder>" +set homedir ".\.tmp\anox-home" +set vid_fullscreen 0
.\fntech2.exe +set com_gameProfile ufoai +set basedir "<UFOAI-2.5 folder>" +set homedir ".\.tmp\ufoai-home" +set vid_fullscreen 0
```

Passing an explicit `+set homedir <path>` prevents fnTech2 from writing into
your Windows `Saved Games\NightDive Studios\Quake II` directory.

For a **portable setup** that stores configs, saves, and logs beside the
executable without passing a full path, launch with `+set fs_portable 1` or
create an empty `portable.txt` file in the same directory as `fntech2`. When
local game data is present in the default directory, fnTech2 prefers it over
Steam/GOG/Xbox auto-discovery.

## 4. Play your way: from 1996 purism to modern play

fnTech2 never forces purists into modern effects or modern players into 1997
limits — every enhancement turns cleanly on or off with zero disabled overhead:

- **14-tier experience presets**: open **Video / Settings → Presets** or run
  `preset <key>` in the console — choose from `vanilla` (1996–1998 purist),
  `retro_crt`, `software` (1997 256-color software-renderer look), `verite`
  (1996 Rendition Verité `vQuake`), `mystique` (1996 Matrox Mystique nearest +
  Gouraud), `powervr` (1997 PowerVR PCX2 tile dither), `voodoo2` (3dfx Voodoo2
  RGB565 + 4×1 DAC filter), `psx` (PlayStation 1 GTE snap + affine UVs), `n64`
  (Nintendo 64 3-point filtering + VI AA), `low_power`, `competitive`,
  `balanced`, `quality`, or `ultra` — composable with `r_signal_ntsc` (S-Video /
  NTSC Composite), `r_display_lcd` (1998 TFT/LCD + ghosting), `r_display_mono`
  (Amber/Green/White CRT phosphor + persistence), and `r_crt`.
- **Renderer backend**: switch live between OpenGL and Vulkan via **Video
  Setup → renderer** or `r_renderer opengl` / `r_renderer vulkan`. Non-destructive
  SlopStudio `slopmap2` `RLIT` (`.relight`) external relight packages load
  automatically beside maps when `r_relight 1` (supports variant selection via
  `r_relight_variant`, strict/geometry verification via `r_relight_verify`, and
  inspection via `relightinfo` / `relightcheck`).
- **Windowing & displays**: set `vid_fullscreen 0` (windowed), `1` (borderless
  fullscreen), or `>=2` (exclusive fullscreen mode index from `vid_modelist`),
  toggle borderless windowed mode with `r_noborder 1` (Alt+drag to move),
  optionally override exclusive refresh with `r_displayRefresh`, pick your
  monitor with `vid_display` (`vid_displays` lists connected monitors), minimize
  from console with `minimize`, and enjoy decoration-aware multi-monitor
  placement, debounced live resizing, seamless `vid_restart fast` window reuse,
  and Alt+Tab-safe shader gamma (`r_ignorehwgamma 1`).
- **Modern or Classic UI**: the HiDPI retained RmlUi 6.3 Modern UI and retained
  console are active by default (`ui_backend modern`, `con_retained 1`, with a
  15-second Keep-or-Revert display safety guard); switch anytime to zero-overhead
  classic menus (`fntech2.menu`, Q1 `.lmp`, Hexen II gothic menus) with
  `ui_backend classic`.
- **Audio & input**: select output devices, HRTF, and EFX reverb live in Audio
  Settings (OpenAL Soft recovers automatically when headphones/Bluetooth
  devices reconnect); plug in an SDL3 gamepad anytime for stick, trigger,
  weapon-wheel, gravity-aligned **gyro**, **Flick Stick**, and **haptics**
  support.
- **Saves & mods**: use `quicksave` (`F6`) and `quickload` (`F9`) with
  atomic rotating slots, `cl_loadpaused 0|1|2`, opt-in `sv_map_fixes 1`
  CRC-verified map fixes, and live `mod_switch <mod>` (Quake II) or
  `game <mod>` (Quake 1).
- **Zero-authoring bots**: run `addbot` (or `removebot` / `kickbots`) on stock
  or custom Quake II maps — fnTech2 builds Recast/Detour navmeshes on the fly
  with zero manual waypoint files required.

## 5. Running a dedicated server

```powershell
# Quake II Rerelease dedicated server
.\fntech2.ded.exe +set com_gameProfile q2re +set basedir "<Quake II Rerelease folder>" +set homedir ".\.tmp\q2re-server" +map q2dm1

# Quake 1 dedicated server (default UDP 26000)
.\fntech2.ded.exe +set com_gameProfile q1 +set basedir "<Quake 1 folder>" +set homedir ".\.tmp\q1-server" +map dm1
```

## 6. Basic controls and console

- Press **~** (the key below **Esc**) to open or close the console.
- Type `gameList` to check all twenty profiles and active selection.
- Type `version` to see the running fnTech2 build string.
- Settings are stored in `fntech2config.cfg` (or the active profile's scoped
  `fntech2_<profile>.cfg`) inside your `homedir`, with per-mod config isolation
  when switching mods.
- Switching from Steam KEX, Yamagi Quake II, Q2PRO, KMQuake2, QuakeSpasm /
  Ironwail / vkQuake / FTEQW, Hammer of Thyrion, or a standalone retail
  install? See the [Migration Guide](MIGRATION.md).
