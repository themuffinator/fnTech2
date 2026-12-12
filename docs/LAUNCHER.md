# fnTech2 Launcher Guide

`fntech2-launcher` is a standalone, native SDL3 + Dear ImGui desktop launcher
modeled after [fnTech3](https://github.com/themuffinator/fnTech3)'s launcher.
It discovers legitimate local installations of supported id Tech 2 titles without
modifying their game folders, explains native-module architecture boundaries
honestly, and launches `fntech2` with an explicit, immutable
`+set com_gameProfile <key>` and `+set basedir <path>`.

## What the launcher discovers

On startup (and whenever you click **Rescan**), `fntech2-launcher` probes
read-only archive markers (`pak0.pak`, `pak0.pk3`, `Q2Game.kpf`) across:

- **Steam** libraries (`libraryfolders.vdf` + `appmanifest_*.acf` for Quake
  `2310`, Quake II `2320`, Quake II RTX `1089130`, Gravity Bone `974090`,
  Thirty Flights of Loving `214700`, and AQtion `1978800`);
- **GOG Galaxy** installations (Windows registry and common GOG paths);
- **Xbox / Microsoft Store** installations;
- **Common local retail folders** (`C:\Games`, `E:\Games`, `Program Files`,
  portable directories alongside the launcher); and
- **User-added folders** via **+ Add game** (persisted in `launcher.json`
  under the user's fnTech2 config folder).

Each discovered folder is classified through the same deterministic marker
prober (`Com_ProbeGameProfileMarkers` in `src/common/game_profile.cpp`) that
`fntech2` and `fntech2.ded` use at startup.

## Native module architecture awareness

Retail id Tech 2 games ship platform-specific native game modules (while
Quake 1 uses an architecture-neutral QuakeC bytecode VM):

- **Both Windows x64 (`win64-dev`) and Windows x86 (`win32-dev`)** can run
  retail Quake 1 (`q1`, `progs.dat` QuakeC VM) as well as dual-arch standalone
  titles when their matching native DLL is present (Thirty Flights of Loving
  `kmq2gamex64`/`x86.dll`, AQtion `gamex86_64`/`gamex86.dll`, D-Day: Normandy
  `gamex86_64`/`gamex86.dll`).
- **Windows x86 (`win32-dev`)** can directly load 32-bit `gamex86.dll` (classic
  Quake II, mission packs, demos, `q2test`, Digital Paint: Paintball 2
  `pball/gamex86.dll`) and 32-bit `kmq2gamex86.dll` (Gravity Bone, 32-bit
  Thirty Flights of Loving).
- **Windows x64 (`win64-dev`)** can directly load 64-bit `game_x64.dll` (Quake
  II Rerelease) and 64-bit `kmq2gamex64.dll` / `gamex86_64.dll` (64-bit Thirty
  Flights of Loving, AQtion, D-Day: Normandy).

When a discovered installation requires the opposite CPU architecture from the
companion `fntech2` executable beside `fntech2-launcher`, it is still shown
transparently under **Not playable in this build** with a clear **Needs x86**
or **Needs x64** indicator rather than failing silently at launch.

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
