# Getting Started with fnTech2

fnTech2 is an engine-only source port. It includes no game data, maps, models,
sounds, or retail game libraries — point it at your own legitimate installation
of Quake II or Quake II Rerelease.

## 1. Choose a profile at startup

fnTech2 locks a single immutable game profile before loading files, network
protocols, or game modules. Pass `+set com_gameProfile <profile>` on the
command line:

| Profile | Aliases | Target game |
| --- | --- | --- |
| `q2` | `quake2`, `q2-retail` | Classic retail Quake II (`3.05`–`3.20`/`3.21`) and official mission packs (`xatrix`, `rogue`, `ctf`) |
| `q2-demo` | `q2demo`, `quake2-demo` | Official Quake II shareware / demo releases (`3.05`–`3.20`) |
| `q2-test` | `q2test`, `quake2-test` | October 1997 pre-release `q2test` |
| `q2re` | `quake2re`, `q2-rerelease`, `rerelease` | 2023 Quake II Rerelease |

If you omit `com_gameProfile` (or pass `auto`), fnTech2 currently bridges
legacy `+set com_rerelease 0` to `q2` and defaults to `q2re`, matching the
inherited `q2repro` default until full installation-marker probing lands.

Run `gameList` in the console at any time to see every profile and which one is
active.

## 2. Specify game and writable home folders

Always keep your writable configs, saves, logs, and screenshots separate from
the read-only game installation using `basedir` and `homedir`:

```powershell
# Quake II Rerelease (windowed)
.\fntech2.exe +set com_gameProfile q2re +set basedir "C:\Program Files (x86)\Steam\steamapps\common\Quake 2\rerelease" +set homedir ".\.tmp\q2re-home" +set vid_fullscreen 0

# Classic Quake II retail with mission pack (example: The Reckoning)
.\fntech2.exe +set com_gameProfile q2 +set basedir "<Quake II folder>" +set homedir ".\.tmp\q2-home" +set game xatrix +set vid_fullscreen 0

# Quake II Demo or Q2Test
.\fntech2.exe +set com_gameProfile q2-demo +set basedir "<Quake II Demo folder>" +set homedir ".\.tmp\q2demo-home" +set vid_fullscreen 0
.\fntech2.exe +set com_gameProfile q2-test +set basedir "<Q2Test folder>" +set homedir ".\.tmp\q2test-home" +set vid_fullscreen 0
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
- Settings are stored in `fntech2config.cfg` inside your `homedir`.
- Switching from Steam KEX, Yamagi Quake II, or Q2PRO? See the
  [Migration Guide](MIGRATION.md).
