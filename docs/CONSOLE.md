# Console, Configs, and Storage Commands

The drop-down console lets you inspect engine state, tweak any setting live,
switch maps or mods, and check storage folders without leaving the game.

## Opening and using the console

- Press `` ` `` (the grave/tilde key below `Esc`) to open or close the console.
- Type a command or setting name and press `Enter`.
- Press `Tab` to auto-complete commands, cvars, and map names; use `Up` and
  `Down` arrows to recall previous lines.
- Use `PageUp` / `PageDown` or the mouse wheel to scroll through history.
- Console and HUD strings support `^0`–`^9` color tags (for example
  `echo "^3Gold ^2Green ^7White"`).

> [!TIP]
> Playing on a controller or handheld? Enable the built-in controller-navigable
> on-screen keyboard with `ui_onScreenKeyboard 1` (automatic on gamepad text
> entry) or `2` (always open on text fields and console).

## How settings and configs are saved

fnTech2 keeps your retail game directory read-only and saves all writable files
inside your profile's `homedir`:

- Each profile saves its own config file (for example `fntech2config.cfg` for
  Quake II, `fntech2_q1.cfg` for Quake, `fntech2_kingpin.cfg` for Kingpin) so
  tuning one game never clobbers another.
- Mods store only their own delta changes in per-mod configs so switching mods
  never corrupts your base settings.
- Put your personal keybinds, aliases, and startup tweaks in `autoexec.cfg`
  inside your writable profile config folder — fnTech2 executes it automatically
  on startup without overwriting it.
- To run completely portable from a USB drive or self-contained folder, create
  an empty `portable.txt` next to `fntech2.exe` (or pass `+set fs_portable 1`).

## Managing files, folders, and caches

fnTech2 separates **regenerable caches** (compiled OpenGL/Vulkan shader caches,
`.fnnav` bot navigation caches, and BSP caches) from your configs, saves, and
screenshots (`fs_cachepath`), and routes screenshots and videos to your OS
Pictures and Videos folders by default (`fs_screenshotPath`, `fs_videoPath`).

| Command | What it does |
| --- | --- |
| `paths` | Prints every active folder (`Base Install`, `Home`, `Saves`, `Configs`, `Screenshots`, `Videos`, `Demos`, `Logs`, `Crashes`, `Cache`) along with file counts and byte totals |
| `openSaveFolder` | Opens your active saves folder in Explorer / Finder / file manager |
| `openConfigFolder` | Opens your active configs folder |
| `openScreenshotsFolder` | Opens your active screenshots folder |
| `openVideosFolder` | Opens your active videos folder |
| `openDemosFolder` / `openLogsFolder` / `openCacheFolder` | Opens demos, logs, or regenerable caches folder |
| `cache_clear` | Safely deletes only regenerable cache files (never touches saves, configs, demos, or retail folders) |

All of these controls — plus a native OS folder picker — are also available in
**Settings → Files & Storage** in both the Classic and Modern RmlUi menus. On
dedicated servers (`fntech2.ded`) and SteamOS Gaming Mode, desktop file-manager
launch commands fail closed safely.

## Useful diagnostic commands

| Command | What it shows |
| --- | --- |
| `gameList` | Lists all 22 registered id Tech 2 profiles, their active status, and native-module architecture boundaries |
| `preset <name>` | Applies one of the built-in experience presets (`vanilla`, `software`, `voodoo2`, `psx`, `n64`, `crt`, `lowpower`, `competitive`, `balanced`, `quality`, `ultra`) |
| `inputStats` | Shows mouse polling/coalescing stats (`1–8 kHz` batching), active gamepad ownership, and remapper guard state |
| `listAssetResidency` | Prints resident VRAM/RAM usage across textures, mip streaming, geometry, shadows, and volumetrics |
| `listSounds` | Prints loaded OpenAL/DMA audio samples and current `s_memoryBudgetMB` residency |
| `sidecar_status` | Shows whether `fntech2-pkg.fnz` is loaded and how many scoped engine sidecars are active for your profile |
| `vid_displays` | Lists detected monitors, resolutions, refresh rates, and usable work areas |
| `al_devices` | Lists detected OpenAL Soft audio playback endpoints |

For the full list of player-facing console variables, see the
[CVar Reference](CVARS.md).
