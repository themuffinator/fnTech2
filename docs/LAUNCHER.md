# fnTech2 Launcher Guide

`fntech2-launcher` is a standalone, native SDL3 + Dear ImGui desktop hub
modeled after [fnTech3](https://github.com/themuffinator/fnTech3)'s launcher.
It serves as one unified front door for your supported id Tech 2 games —
discovering legitimate local installations across all twenty registered
profiles without modifying their game folders, explaining native-module
architecture boundaries honestly, and launching `fntech2` with an explicit,
immutable `+set com_gameProfile <key>` and `+set basedir <path>` so purists and
modern players alike can jump straight into any title, mod, or map.

## What the launcher discovers

On startup (and whenever you click **Rescan**), `fntech2-launcher` probes
read-only archive markers (`pak0.pak`, `pak0.pk3`, `pak0.sin`, `Htic2-0.pak`,
`data/pak1.pak`, `anoxdata/*.dat` `ADAT` v9 archives, `base/0ufos.pk3` /
`0base.pk3`, `QuakeEX.kpf`, `Q2Game.kpf`, `gfx.wad`, `strings.txt`,
`progs.dat`) across all twenty registered profiles (`q1`, `q1re`, `hexen2`,
`q2`, `q2-demo`, `q2-test`, `q2re`, `kmq2`, `sin`, `heretic2`, `kingpin`, `daikatana`,
`sof`, `anachronox`, `gravitybone`, `tfol`, `aqtion`, `dday`, `paintball2`,
and `ufoai`):

- **Steam** libraries (`libraryfolders.vdf` + `appmanifest_*.acf` for Quake
  `2310`, Hexen II `9060`, Quake II `2320`, Quake II RTX `1089130`, Gravity Bone
  `974090`, Thirty Flights of Loving `214700`, AQtion `1978800`, Kingpin
  `38430`, SiN Gold `1313`, Daikatana `242980`, and Anachronox `242940`);
- **GOG Galaxy** installations (Windows registry and common GOG paths);
- **Xbox / Microsoft Store** installations (`BethesdaSoftworks.Quake2` and
  `BethesdaSoftworks.ProjAthena` packages);
- **Common local retail folders** (`C:\Games`, `E:\Games`, `Program Files`,
  portable directories alongside the launcher); and
- **User-added folders** via **+ Add game** (persisted in `launcher.json`
  under the user's fnTech2 config folder).

Each discovered folder is classified through the same deterministic marker
prober (`Com_ProbeGameProfileMarkers` in `src/common/game_profile.cpp`) that
`fntech2` and `fntech2.ded` use at startup. Selecting a playable card reveals
inline **Mod**, **Map** (scanned across loose `maps/*.bsp` and `.pak`/`.pkz`/
`.pk3`/`.kpf`/`.sin`/`.dat` archives), and **Skill** pickers directly on the
card as well as in **Name, mod and options…**.

## Drag-and-drop mod installation, presets & Companion GPL modules

- **Safe drag-and-drop mod installation:** Drop a `.zip`, `.pk3`, `.pkz`, or
  mod folder directly onto the launcher window to install it into an isolated
  writable mod directory under your fnTech2 `homedir` (`<homedir>/<mod>/`).
  Archive extraction rejects path traversal (`..`), absolute paths, and
  symlinks, and never writes into your read-only retail game directory.
- **Per-mod launch presets:** Save named per-installation presets (mod, map,
  skill, custom launch flags, and optional companion module path) inside
  `launcher.json` and switch between them with one click on the game card.
- **Companion GPL Game-Module Manager:** fnTech2 stays strictly engine-only and
  never redistributes retail or third-party game modules. When a profile or
  open-source mod uses an optional user-supplied GPL game library (for example
  a 64-bit community `game_x64.dll` / `game.so`), the launcher lets you browse
  to or clear that module path per title and passes `+set sys_gamelibpath`
  alongside an isolated save/config slot so retail savegames are never
  overwritten.

## Unified multi-architecture dispatch

Because id Tech 2 spans 1996 bytecode VMs, 1997–2001 32-bit Windows DLLs,
2023 64-bit remaster DLLs, and architecture-neutral clean-room built-in
runtimes, `fntech2-launcher` handles every architecture boundary transparently:

- **Architecture-neutral (both Windows x64 `win64/` and Windows x86 `win32/`,
  plus Linux & macOS)** — Quake (`q1`) and Quake Rerelease (`q1re`, `progs.dat`
  QuakeC VM, labeled `QuakeC`), Hexen II (`hexen2`, `progs.dat`/`progs2.dat`
  HexenC VM, labeled `HexenC`), Daikatana (`daikatana`, clean-room GPL runtime,
  labeled `Native`), Anachronox (`anachronox`, clean-room RPG runtime, labeled
  `Built-in`), Soldier of Fortune (`sof`, clean-room `GetSoFGameAPI`, labeled
  `Built-in`), plus dual-arch standalone titles when their matching native
  module is present (Thirty Flights of Loving `kmq2gamex64`/`x86.dll`, AQtion
  `gamex86_64`/`gamex86.dll`, D-Day: Normandy `gamex86_64`/`gamex86.dll`).
- **Windows x86 (`win32/`)** — loads 32-bit `gamex86.dll` (classic Quake II,
  mission packs, *Zaero*, demos, `q2test`, Digital Paint: Paintball 2
  `pball/gamex86.dll`, Kingpin: Life of Crime `main/gamex86.dll`, retail SiN /
  SiN Gold `gamex86.dll`, Heretic II `base/gamex86.dll` + `Player.dll` +
  `H2Common.dll`), 32-bit `kmq2gamex86.dll` (Gravity Bone, 32-bit Thirty
  Flights of Loving), and 32-bit `base/game.dll` (UFO: Alien Invasion 2.5).
- **Windows x64 (`win64/`)** — loads 64-bit `game_x64.dll` (Quake II
  Rerelease) and 64-bit `kmq2gamex64.dll` / `gamex86_64.dll` (64-bit Thirty
  Flights of Loving, AQtion, D-Day: Normandy).

In a **unified Windows package**, `fntech2-launcher` sits beside `win64/` and
`win32/` engine folders (or `fntech2-x64.exe` / `fntech2-x86.exe`), inspects
every companion binary with `Com_ProbeBinaryArchitecture`, and automatically
dispatches the matching architecture for each title or mod — so one Steam
library launches classic `q2` (`x86`), `q2re` (`x64`), `heretic2` (`x86`), and
`q1re` (`x64`) with one click each. When only a single architecture binary is
installed, opposite-architecture titles remain visible under **Not playable in
this build** with a clear **Needs x86** or **Needs x64** indicator rather than
failing silently at launch.

## Command-line options

```text
fntech2-launcher [options]
  --version                  Print version and exit
  --settings <path>          Use an explicit launcher.json path
  --theme <system|dark|light> Override UI color theme
  --size <WxH>               Set initial window size (e.g. 1280x820)
  --scale <factor>           Override UI scale factor
  --select <group>           Select a title group at startup (e.g. gravitybone)
  --search-folder <dir>      Add an extra folder to scan
  --no-system-scan           Skip Steam/GOG/Xbox/common folder scans
  --screenshot <path.png>    Render offscreen/windowed, save PNG, and exit
```

## Privacy and safety

- `fntech2-launcher` never writes into retail game directories.
- It never synthesizes online authentication, store ownership, or telemetry.
- All compatibility and module-ABI decisions remain enforced inside `fntech2`
  itself.
