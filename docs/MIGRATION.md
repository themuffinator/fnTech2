# Migrating to fnTech2

This guide helps players moving from the **Steam Quake II Rerelease (KEX)**,
**Yamagi Quake II**, or **Q2PRO** switch to **fnTech2** without modifying or
risking their existing installations, configs, saves, or demos.

fnTech2 is **engine-only**: it reads your legitimate Steam, GOG, Xbox, or CD
game folders read-only and stores all writable configs, saves, logs, and
screenshots in a separate `homedir`.

---

## Quick start (Unified Windows package)

1. Extract `fntech2-<version>-windows-unified.zip` anywhere on disk (no
   need to copy files into your Steam or Quake II folder).
2. Double-click **`fntech2-launcher.exe`** in the root folder.
3. The launcher automatically discovers your read-only Steam, GOG, Xbox, and
   local installations and dispatches the matching `win64/fntech2.exe` (for
   64-bit titles like Quake II Rerelease) or `win32/fntech2.exe` (for 32-bit
   titles like classic Quake II, mission packs, demos, Q2Test, Gravity Bone,
   and Paintball 2) automatically.
4. Select any card to choose a **Mod**, **Map**, and **Skill** inline before
   clicking **Launch**.

---

## Migrating from Steam Quake II Rerelease (KEX)

- **Game data:** Leave `C:\Program Files (x86)\Steam\steamapps\common\Quake 2`
  completely untouched. fnTech2 detects both the classic root install (`q2`)
  and the `rerelease/` install (`q2re`) automatically.
- **Saves:** fnTech2 reads `q2re` saves in your writable `homedir` (and
  defaults to your standard Windows `Saved Games\NightDive Studios\Quake II`
  folder unless you isolate it with `+set homedir <path>` or `portable.txt`).
  Always back up `save/` before switching engines.
- **Renderer:** OpenGL is default; switch live to native Vulkan via
  **Video Setup → renderer** or `+set r_renderer vulkan`.
- **Online services:** fnTech2 does not impersonate Steam lobbies or PlayFab.
  Direct IP / LAN multiplayer, dedicated servers, and the multi-master Server
  Browser work natively; PlayFab crossplay lobbies remain exclusive to the
  retail Steam KEX executable.

## Migrating from Yamagi Quake II

- **Configs & binds:** Yamagi stores settings in `yq2.cfg`. Copy your key
  bindings (`bind ...`), sensitivity, and FOV lines into `autoexec.cfg` inside
  your fnTech2 `homedir/baseq2/` (fnTech2 saves its own cvars in
  `fntech2config.cfg`).
- **Native Linux `game.so` modules:** Because retail Quake II ships a 32-bit
  Windows `gamex86.dll`, Linux x64/ARM64 builds require native 64-bit `.so`
  game modules. If you already have `yamagi-quake2` installed from your Linux
  distribution, fnTech2 automatically discovers classic `baseq2`/`xatrix`/
  `rogue`/`ctf` `game.so` libraries in `/usr/lib/**/yamagi-quake2/` (including
  `0644` permissions). You can also point `+set sys_gamelibpath <dir>` or the
  `FNTECH2_GAMELIB_DIR` environment variable at any companion library folder.
- **Savegames:** Classic retail 3.20 savegames created with original
  `gamex86.dll` work on Windows x86 builds; saves created by 64-bit native
  Linux game modules are specific to that module's ABI and pointer width.
- **Mods & expansions:** Place community mods under `<basedir>/<mod>` or
  `<homedir>/<mod>` and switch in-game via **Single Player / Multiplayer →
  Mods & Expansions...** (`pushmenu mods`) or the console command
  `mod_switch <mod> [map]`.

## Migrating from Q2PRO

- **Configs:** fnTech2 descends from `q2repro` / `Q2PRO`, so almost all Q2PRO
  cvars, binds, `cl_fps` / `cl_async`, HUD scripts, and aliases transfer
  directly. Copy your existing `q2config.cfg` binds into `autoexec.cfg` in
  your `homedir/baseq2/`.
- **Multiplayer & Server Browser:** Open **Multiplayer → Browse All Servers**
  (`pushmenu servers`). Configure master servers via `ui_masters`, toggle
  favorites with `F`, filter live with `/` (search), `E` (hide empty), `U`
  (hide full), `A` (hide AC/PW), `M` (profile-compatible only), `P` (max
  ping), and `G` (direct connect).
- **Legacy `r1ch.net` anticheat:** Servers requiring `anticheat >= 2` display
  an `[AC]` badge. Because `r1ch.net` is retired, fnTech2 disconnects cleanly
  with an actionable warning rather than hanging or faking verification (set
  `cl_anticheat_allow_unverified 1` only if you intentionally want to attempt
  joining an unverified server).
- **Demos & MVD:** Existing `.dm2` (Protocols `25`–`34`, R1Q2 `35`, Q2PRO
  `36`) and `.mvd2` recordings play directly. Use the interactive `scr_demobar`
  scrub bar or console commands `demo_pause`, `demo_step`, `demo_speed`,
  `demo_rewind`, `demo_ff`, and `seek`.

## Steam Deck & Linux Handhelds

- Install via Flatpak (`packaging/flatpak/io.github.themuffinator.fnTech2.yml`),
  AppImage, or a local Meson build.
- fnTech2 automatically detects `~/.local/share/Steam` (the Steam Deck default)
  and Steam Deck / Gamescope environments (`SteamDeck=1`, `STEAM_GAMEPADUI=1`,
  `GAMESCOPE_WAYLAND_DISPLAY`).
- SDL3 native gamepad support and Gamescope Wayland fullscreen/windowing work
  out of the box. Add `fntech2-launcher` as a Non-Steam Game in Steam Gaming
  Mode for one-click access to all installed profiles.

## macOS (Apple Silicon)

- Build natively on ARM64 with Homebrew (`molten-vk`, `vulkan-headers`,
  `openal-soft`, `libpng`, `jpeg-turbo`, `curl`) or package `fnTech2.app` via
  `packaging/macos/build-app-bundle.sh`.
- fnTech2 automatically probes `~/Library/Application Support/Steam`, Mach-O
  thin and Universal `.dylib` game libraries (`gamearm64.dylib`,
  `game_arm64.dylib`, `game.dylib`), and MoltenVK (`libvulkan.1.dylib` /
  `libMoltenVK.dylib`) inside the app bundle or `/opt/homebrew/lib`.

## Stability guarantees (`1.x` commitment)

- **Profile isolation:** Selecting one game profile (`q2`, `q2re`, `q1`, etc.)
  never alters another profile's configs, archive rules, protocols, or saves.
- **Read-only installs:** fnTech2 never writes into Steam, GOG, Xbox, or CD
  install directories.
- **Portable mode:** Create an empty `portable.txt` next to the binary (or
  pass `+set fs_portable 1`) to keep all writable files beside the engine.
- **Engine-only releases:** Every official release archive is automatically
  audited by `scripts/package_release.py` and shipped with `SHA256SUMS.txt`.
