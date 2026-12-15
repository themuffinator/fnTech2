# Migrating to fnTech2

This guide helps players moving from **existing id Tech 2 engines and source
ports** — **Steam Quake II Rerelease (KEX)**, **Yamagi Quake II**, **Q2PRO**,
**KMQuake2**, **QuakeSpasm / Ironwail / vkQuake / FTEQW / Steam Quake
Rerelease**, **Hammer of Thyrion (Hexen II)**, or **retail licensee /
standalone installs** — switch to **fnTech2** without modifying or risking
their existing installations, configs, saves, or demos. Whether you prefer a
strict 1996–1998 purist/retro setup, a stripped-down competitive config, or a
modern remastered desktop experience, fnTech2 lets you keep your preferred
style with zero forced compromises.

fnTech2 is **engine-only**: it reads your legitimate Steam, GOG, Xbox, or CD
game folders read-only and stores all writable configs, saves, logs, and
screenshots in a separate `homedir` (with profile-scoped configs such as
`fntech2_q1.cfg`, `fntech2_kingpin.cfg`, `fntech2_heretic2.cfg`, etc., plus
per-mod config isolation).

---

## Quick start (Unified Windows package)

1. Extract `fntech2-<version>-windows-unified.zip` anywhere on disk (no
   need to copy files into your Steam, GOG, or retail game folders).
2. Double-click **`fntech2-launcher.exe`** in the root folder.
3. The launcher automatically discovers your read-only Steam, GOG, Xbox, and
   local installations across all twenty-two id Tech 2 profiles and dispatches
   the matching `win64/fntech2.exe` (for 64-bit and architecture-neutral
   titles) or `win32/fntech2.exe` (for 32-bit retail DLL titles) automatically.
4. Select any card to choose a **Mod**, **Map**, and **Skill** inline, drop a
   `.zip`/`.pk3`/`.pkz` mod archive onto the window to install it safely into
   your isolated `homedir`, or manage saved per-mod presets and optional
   user-supplied GPL companion modules before clicking **Launch**.
5. Open `manual/index.html` (or `README.html`) inside the extracted folder at
   any time for the searchable offline player manual.

---

## Migrating from Steam Quake II Rerelease (KEX)

- **Game data:** Leave `C:\Program Files (x86)\Steam\steamapps\common\Quake 2`
  completely untouched. fnTech2 detects both the classic root install (`q2`)
  and the `rerelease/` install (`q2re`) automatically.
- **Saves:** fnTech2 reads `q2re` saves in your writable `homedir` (and
  defaults to your standard Windows `Saved Games\NightDive Studios\Quake II`
  folder unless you isolate it with `+set homedir <path>` or `portable.txt`).
  Always back up `save/` before switching engines.
- **Renderer & presets:** OpenGL is default; switch live to native Vulkan via
  **Video Setup → renderer** or `+set r_renderer vulkan`. Pick any of the 11
  experience presets (`Vanilla`, `Software (1997)`, `Voodoo2`, `PSX`, `N64`,
  `Retro CRT`, `Low Power`, `Competitive`, `Balanced`, `Quality`, `Ultra`) in
  Settings or via `preset <name>`.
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
- **Map fixes & expansions:** Yamagi-style `maps/<map>@<crc>.ent` entity
  mapfixes (including *Juggernaut* and *Zaero* fixes) work natively under
  `sv_entfile` / `sv_map_fixes`. Commercial expansions *Zaero* (`-zaero`) and
  *Juggernaut* (`-juggernaut`) are supported first-class alongside `xatrix`,
  `rogue`, and `ctf`.
- **Savegames:** Classic retail 3.20 savegames created with original
  `gamex86.dll` work on Windows x86 builds; saves created by 64-bit native
  Linux game modules are specific to that module's ABI and pointer width.
- **Mods & expansions:** Place community mods under `<basedir>/<mod>` or
  `<homedir>/<mod>` and switch in-game via **Single Player / Multiplayer →
  Mods & Expansions...** (`pushmenu mods`) or `mod_switch <mod> [map]`.

## Migrating from Q2PRO

- **Configs:** fnTech2 descends from `q2repro` / `Q2PRO`, so almost all Q2PRO
  cvars, binds, `cl_fps` / `cl_async`, HUD scripts, and aliases transfer
  directly. Copy your existing `q2config.cfg` binds into `autoexec.cfg` in
  your `homedir/baseq2/`.
- **Competitive defaults:** Run `preset competitive` for high-refresh decoupled
  frame pacing, zero bloom/DOF/bob clutter, and `0.00 ms` classic UI overhead.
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

## Migrating from QuakeSpasm, Ironwail, vkQuake, FTEQW & Steam Quake Rerelease

- **No DLLs needed on any OS:** Both classic **Quake** (`q1`) and the **2021
  Quake Rerelease** (`q1re`) run on fnTech2's architecture-neutral 64-bit-safe
  QuakeC v6 / FTE v7 + Client-Side QuakeC (`csprogs.dat`) VM — they work
  identically on Windows x64, Windows x86, Linux, Steam Deck, and macOS.
- **Game data & Remaster:** Point `basedir` at your untouched `Quake/` folder
  (`q1` — detects `id1/`, `hipnotic/`, `rogue/`, and custom mods) or your
  `Quake/rerelease/` folder (`q1re` — mounts `QuakeEX.kpf`, `dopa`, `mg1`,
  `$qc_*` localization, Nine Inch Nails OGG tracks, and live-toggleable
  `r_q1_md5 1|0` MD5 overrides on both OpenGL and Vulkan).
- **Mega-maps & community mods:** *Arcane Dimensions* 1.80, *Alkaline*,
  *Copper*, *Dwell*, `.pk3`/`.zip` mods, `BSP2`/`2PSB`/`BSPX`, HDR `LIT2`,
  `effectinfo.txt`, and `csprogs.dat` work out of the box with live
  `game <mod>` switching, `-game` mod stacking, and in-game Mods/Maps/Server
  Browsers.
- **Saves, demos & multiplayer:** Retail `SAVEGAME_VERSION = 5` `.sav` saves
  and NetQuake Protocol `15` / FitzQuake `666` / RMQ `999` demos and UDP
  multiplayer interoperate cleanly (live-verified bidirectionally with
  `QuakeSpasm-Spiked`), with speedrun demo controls (`demo_setspeed`,
  `demo_pause`, `demo_seek`, `demo_rewind`, `scr_showtimer`, `scr_showspeed`)
  and fixed `72 Hz` physics over any display refresh rate.

## Migrating from KMQuake2 & Blendo Games

- **Gravity Bone & Thirty Flights of Loving:** Point `fntech2-launcher` (or
  `+set com_gameProfile gravitybone` / `tfol`) at your read-only Steam or
  itch.io folder. Retail `kmq2gamex86.dll` runs on Windows x86 (`win32`),
  while 64-bit `kmq2gamex64.{dll,so,dylib}` runs on x64 builds — with shared
  `.script` materials, `.roq`/`.cin` cinematics, VFS OGG music, and OpenGL &
  Vulkan parity.
- **General KMQuake2 / Lazarus mods:** Use the dedicated `kmq2` profile
  (`+set com_gameProfile kmq2` or the launcher's KMQuake2 companion card) for
  KMQuake2 `0.20`–`0.21` and Lazarus campaigns, `.pk3` + `basegame`..`basegame3`
  layering, zlib `.savz` saves, `.arena` + `levelshots/`, and OpenGL/Vulkan
  `.script` shaders (`Q2CL-03` closed). Classic `q2` continues to flag
  KMQuake2-ABI modules honestly as `kmq2 ABI` rather than misloading them.

## Migrating from Hammer of Thyrion (Hexen II / HexenWorld), QuakeWorld & Commercial / Standalone id Tech 2 Installs

- **QuakeWorld (`qw`) & HexenWorld (`hw`):** Both run on fnTech2's
  architecture-neutral 64-bit-safe QuakeC/HexenC VMs (`qw/` over `id1/` on
  Protocol `28` UDP `27500`; `hw/` + optional `portals/` over `data1/` on
  Huffman Protocols `24`–`26` UDP `26950`), with `.qwd` demo support and
  companion cards in `fntech2-launcher`.
- **Hexen II (`hexen2`):** Runs on fnTech2's architecture-neutral HexenC VM
  (`data1/`, `-portals` for *Portal of Praevus*, Protocols `18`/`19`, UDP
  `26900`). Currently fixture-verified awaiting user-supplied retail testing;
  see the [Compatibility Ledger](fntech2/COMPATIBILITY.md#hexen-ii-hexen2-gate-matrix).
- **Built-in clean-room licensee runtimes (`daikatana`, `anachronox`, `sof`):**
  Point fnTech2 at your untouched retail or official demo folder — they run
  identically on Windows x64, Windows x86, Linux, and macOS without needing
  closed-source retail Windows DLLs.
- **Native-module licensees & standalones (`sin`, `heretic2`, `kingpin`,
  `paintball2`, `ufoai`, `aqtion`, `dday`):** Leave your retail or standalone
  folder read-only; fnTech2 isolates all configs and saves in `homedir`. On
  Windows, the unified launcher dispatches `win32/fntech2.exe` automatically
  for 32-bit retail modules (`sin`, `heretic2`, `kingpin`, `paintball2`,
  `ufoai`) and supports both x64 and x86 for dual-arch standalones (`aqtion`,
  `dday`, `tfol`).

## Steam Deck & Linux Handhelds

- Install via Flatpak (`packaging/flatpak/io.github.themuffinator.fnTech2.yml`),
  AppImage, or a local Meson build.
- fnTech2 automatically detects `~/.local/share/Steam` (the Steam Deck default)
  and Steam Deck / Gamescope environments (`SteamDeck=1`, `STEAM_GAMEPADUI=1`,
  `GAMESCOPE_WAYLAND_DISPLAY`).
- SDL3 native gamepad, gravity-aligned **gyro aiming**, **Flick Stick**,
  haptics, and Gamescope Wayland fullscreen/windowing work out of the box. Add
  `fntech2-launcher` as a Non-Steam Game in Steam Gaming Mode for one-click
  access to all installed id Tech 2 profiles.

## macOS (Apple Silicon)

- Build natively on ARM64 with Homebrew (`molten-vk`, `vulkan-headers`,
  `openal-soft`, `libpng`, `jpeg-turbo`, `curl`) or package `fnTech2.app` via
  `packaging/macos/build-app-bundle.sh`.
- Architecture-neutral profiles (`q1`, `q1re`, `hexen2`, `daikatana`,
  `anachronox`, `sof`) run immediately with your retail assets; native-module
  profiles probe `~/Library/Application Support/Steam`, Mach-O thin and
  Universal `.dylib` libraries (`gamearm64.dylib`, `game_arm64.dylib`,
  `game.dylib`), and MoltenVK (`libvulkan.1.dylib` / `libMoltenVK.dylib`).

## Stability guarantees (`1.x` commitment)

- **Profile isolation:** Selecting one game profile (`q1`, `q2`, `q2re`,
  `heretic2`, `ufoai`, etc.) never alters another profile's configs, archive
  rules, protocols, or saves.
- **Read-only installs & separated caches:** fnTech2 never writes into Steam,
  GOG, Xbox, or CD install directories. Regenerable caches (`fs_cachepath`) stay
  separate from configs and saves, screenshots/videos route to OS Pictures and
  Videos by default (`fs_screenshotPath` / `fs_videoPath`), and **Settings →
  Files & Storage** exposes active paths, folder openers, native folder pickers,
  and a safe regenerable-cache cleaner.
- **Portable mode:** Create an empty `portable.txt` next to the binary (or
  pass `+set fs_portable 1`) to keep all writable files, caches, and media
  beside the engine.
- **Engine-only releases & offline manual:** Every official release archive is
  mechanically audited by `scripts/package_release.py` and
  `scripts/verify_release_layout.py`, bundles the deterministic engine sidecar
  package (`fntech2-pkg.fnz`) and searchable offline HTML manual (`manual/`),
  and ships with `SHA256SUMS.txt`.
