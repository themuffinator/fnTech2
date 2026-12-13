# Getting Started with fnTech2

fnTech2 is an engine-only source port. It includes no game data, maps, models,
sounds, or retail game libraries — point it at your own legitimate installation
(or use [`fntech2-launcher`](LAUNCHER.md) to discover installed games
automatically).

## 1. Choose a profile at startup

fnTech2 locks a single immutable game profile before loading files, network
protocols, or game modules. Pass `+set com_gameProfile <profile>` on the
command line:

| Profile | Aliases | Target game |
| --- | --- | --- |
| `q1` | `quake`, `quake1`, `id1` | Retail Quake (`id1`), official mission packs (`hipnotic`, `rogue`), and QuakeC mods |
| `q1re` | `quake1re`, `q1-rerelease`, `quake-rerelease` | 2021 Quake Rerelease (`QuakeEX.kpf` + `id1/`, `dopa`, `mg1`) |
| `hexen2` | `hx2`, `hexen-2`, `hexenii`, `hexen-ii` | Hexen II (`data1`), *Portal of Praevus* (`portals`), Hexen II Demo, and HexenC mods |
| `q2` | `quake2`, `q2-retail` | Classic retail Quake II (`3.05`–`3.20`/`3.21`) and official mission packs (`xatrix`, `rogue`, `ctf`) |
| `q2-demo` | `q2demo`, `quake2-demo` | Official Quake II shareware / demo releases (`3.05`–`3.20`) |
| `q2-test` | `q2test`, `quake2-test` | October 1997 pre-release `q2test` |
| `q2re` | `quake2re`, `q2-rerelease`, `rerelease` | 2023 Quake II Rerelease |
| `gravitybone` | `gb`, `gravity-bone` | Gravity Bone (2008 Blendo Games / KMQuake2) |
| `tfol` | `thirtyflightsofloving`, `thirty-flights-of-loving`, `thirtyflights` | Thirty Flights of Loving (2012 Blendo Games / KMQuake2) |
| `aqtion` | `aq2`, `action`, `actionquake2` | AQtion / Action Quake 2 Standalone |
| `dday` | `dday-normandy`, `ddaynormandy`, `normandy` | D-Day: Normandy Standalone |
| `paintball2` | `pb2`, `pball`, `dpball` | Digital Paint: Paintball 2 |
| `kingpin` | `kp`, `kpin`, `kingpin-life-of-crime` | Kingpin: Life of Crime (1999 Xatrix / Interplay) |
| `sin` | `sin1`, `singold`, `sin-gold`, `sin_gold` | SiN / SiN Gold (1998 Ritual Entertainment) |
| `heretic2` | `htic2`, `heretic-ii`, `heretic-2`, `hereticii` | Heretic II (1998 Raven Software / Activision) |
| `daikatana` | `dk`, `dk1`, `john-romeros-daikatana` | John Romero's Daikatana (2000 Ion Storm) |
| `anachronox` | `anox`, `anoxdata` | Anachronox (2001 Ion Storm) |
| `ufoai` | `ufo`, `ufo-ai`, `ufoalieninvasion` | UFO: Alien Invasion 2.5 |
| `sof` | `soldieroffortune`, `sof1`, `sof-platinum`, `sof-gold` | Soldier of Fortune (2000 Raven Software / Activision, standalone `base/`) |

If you omit `com_gameProfile` (or pass `auto`), fnTech2 probes deterministic
archive markers (`pak0.pak`, `pak0.pk3`, `pak0.sin`, `Htic2-0.pak`,
`data/pak1.pak`, `anoxdata/*.dat`, `base/0ufos.pk3`, `QuakeEX.kpf`,
`Q2Game.kpf`, `gfx.wad`, `strings.txt`, `progs.dat`) via
`Com_ProbeGameProfileMarkers` in `basedir`, application directories, and store
paths, rejecting missing or mixed-game folders with an actionable error. Legacy
`+set com_rerelease` is bridged into startup selection and locked read-only.

Run `gameList` in the console at any time to see every profile and which one is
active.

## 2. Specify game and writable home folders

Always keep your writable configs, saves, logs, and screenshots separate from
the read-only game installation using `basedir` and `homedir`:

```powershell
# Quake 1 retail (Windows x64 or x86 build; add -hipnotic or -rogue for mission packs)
.\fntech2.exe +set com_gameProfile q1 +set basedir "<Quake 1 folder>" +set homedir ".\.tmp\q1-home" +set vid_fullscreen 0

# Hexen II retail (Windows x64 or x86 build; add -portals for Portal of Praevus)
.\fntech2.exe +set com_gameProfile hexen2 +set basedir "<Hexen II folder>" +set homedir ".\.tmp\hexen2-home" +set vid_fullscreen 0

# Quake II Rerelease (Windows x64 build; add +set r_renderer vulkan to start on Vulkan)
.\fntech2.exe +set com_gameProfile q2re +set basedir "C:\Program Files (x86)\Steam\steamapps\common\Quake 2\rerelease" +set homedir ".\.tmp\q2re-home" +set vid_fullscreen 0

# Classic Quake II retail with mission pack (Windows x86 build; example: The Reckoning)
.\fntech2.exe +set com_gameProfile q2 +set basedir "<Quake II folder>" +set homedir ".\.tmp\q2-home" +set game xatrix +set vid_fullscreen 0

# Quake II Demo or Q2Test (Windows x86 build)
.\fntech2.exe +set com_gameProfile q2-demo +set basedir "<Quake II Demo folder>" +set homedir ".\.tmp\q2demo-home" +set vid_fullscreen 0
.\fntech2.exe +set com_gameProfile q2-test +set basedir "<Q2Test folder>" +set homedir ".\.tmp\q2test-home" +set vid_fullscreen 0

# Standalone titles (Gravity Bone, TFoL, AQtion, D-Day, Paintball 2, Kingpin, SiN, Heretic II, Daikatana, Anachronox, UFO:AI, Soldier of Fortune) — or use the desktop launcher
.\fntech2.exe +set com_gameProfile ufoai +set basedir "<UFOAI-2.5 folder>" +set homedir ".\.tmp\ufoai-home" +set vid_fullscreen 0
.\fntech2.exe +set com_gameProfile sof +set basedir "<Soldier of Fortune folder>" +set homedir ".\.tmp\sof-home" +set vid_fullscreen 0
.\fntech2-launcher.exe
```

Passing an explicit `+set homedir <path>` prevents fnTech2 from writing into
your Windows `Saved Games\NightDive Studios\Quake II` directory.

For a portable setup that stores configs, saves, and logs beside the executable
without passing a full path, either launch with `+set fs_portable 1` or create
an empty `portable.txt` file in the same directory as `fntech2`. When local
game data (`baseq2/pak0.pak` or `Q2Game.kpf`) is present in the default
directory, fnTech2 prefers it over Steam/GOG/Xbox auto-discovery.

## 3. Running a dedicated server

```powershell
.\fntech2.ded.exe +set com_gameProfile q2re +set basedir "<Quake II Rerelease folder>" +set homedir ".\.tmp\q2re-server" +map q2dm1
```

## 4. Basic controls and console

- Press **~** (the key below **Esc**) to open or close the console.
- Type `gameList` to check available profiles and active selection.
- Type `version` to see the running fnTech2 build string.
- Settings are stored in `fntech2config.cfg` (or the active profile's scoped
  `fntech2_<profile>.cfg`) inside your `homedir`.
- Switching from Steam KEX, Yamagi Quake II, or Q2PRO? See the
  [Migration Guide](MIGRATION.md).
