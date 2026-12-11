# Games Guide

Every build of fnTech2 includes all four initial game profiles and, when
built with Vulkan headers (`-Dvulkan=auto`, enabled by default when available),
both the **OpenGL** and **Vulkan** renderers (`+set r_renderer opengl` or
`+set r_renderer vulkan`, or via **Video Setup -> renderer**). No build flag
hides a game. **No profile has full compatibility sign-off yet** — see the
[compatibility ledger](fntech2/COMPATIBILITY.md) for the exact evidence behind
each gate.

## Quake II (`q2`)

- **Canonical key**: `q2` (aliases: `quake2`, `q2-retail`)
- **Base directory**: `baseq2` (mission packs and mods selected with `+set game xatrix`, `rogue`, `ctf`, etc.)
- **Scope**: Original retail Quake II (`3.05` through `3.20` and `3.21` GPL),
  plus official expansions (*The Reckoning*, *Ground Zero*, *Threewave CTF*).
- **Native module boundary**: Retail Windows game modules are 32-bit x86
  (`gamex86.dll`, API version 3, adapted via `game3_proxy` and
  `game3_convert`). Loading retail `gamex86.dll` requires a 32-bit Windows x86
  build (`win32-dev`).
- **Protocols (`q2proto`)**: Vanilla `34`, R1Q2 `35`, Q2PRO `36`, and legacy
  demo protocol `26`. Early retail point-release protocols (`26`–`33`) require
  audit and verification.
- **Current status**: Experimental bootstrap. Profile selection, unit tests,
  and windowed OpenGL/Vulkan parity on Windows x86 (`base1` with retail
  `gamex86.dll`) are recorded; full mission-pack, demo, savegame, audio, and
  bidirectional network gates remain open.

## Quake II Demo (`q2-demo`)

- **Canonical key**: `q2-demo` (aliases: `q2demo`, `quake2-demo`)
- **Base directory**: `baseq2`
- **Scope**: All official Quake II shareware and demo releases (`3.05` through
  `3.20` demos, including the `3.05`, `3.12`, `3.14`, `3.19`, and `3.20` demo
  packages and demos).
- **Native module boundary**: Retail Windows demo modules are 32-bit x86
  (`gamex86.dll`). Store auto-discovery is disabled for this profile so it
  never silently mounts a retail Steam Rerelease folder; supply `+set basedir`
  pointing at your demo installation.
- **Current status**: Experimental bootstrap. Early demo protocol versions,
  demo `pak0.pak` markers, and demo module ABI verification remain open.

## Quake II Test (`q2-test`)

- **Canonical key**: `q2-test` (aliases: `q2test`, `quake2-test`)
- **Base directory**: `baseq2`
- **Scope**: The October 1997 pre-release Quake II technology test
  (`q2test.exe`, `baseq2/pak0.pak`, pre-retail `gamex86.dll`). As noted in id
  Software's original `readme.txt`, `q2test` is a pre-release single-player
  test build with pre-retail data, 10 Hz input sampling, and networking
  disabled.
- **Native module boundary**: Pre-release Windows module is 32-bit x86
  (`gamex86.dll`) whose exact `game_import_t`/`game_export_t` layout and asset
  format differences from retail `3.20` must be measured from a legitimate
  `q2test` installation.
- **Current status**: Experimental bootstrap. Pre-release contract audit and
  all runtime gates remain open.

## Quake II Rerelease (`q2re`)

- **Canonical key**: `q2re` (aliases: `quake2re`, `q2-rerelease`, `rerelease`)
- **Base directory**: `baseq2` (inside the `rerelease/` installation tree)
- **Scope**: The 2023 Nightdive / id Software *Quake II Rerelease* (Steam,
  GOG, and Microsoft Store editions), including `Q2Game.kpf`, `mapdb.json`,
  `.nav` navigation meshes, MD5 models, KFont, weapon wheel/carousel, and the
  bundled campaigns/expansions.
- **Native module boundary**: Retail Windows Rerelease ships 64-bit x64
  `game_x64.dll` exporting both `GetGameAPI` and `GetCGameAPI`. Loading retail
  `game_x64.dll` requires a 64-bit Windows x64 build (`win64-dev`).
- **Protocols (`q2proto`)**: `Q2REPRO` (`1038`), `KEX_DEMOS` (`2022`), and
  `KEX` (`2023`).
- **Current status**: Experimental bootstrap on top of `Paril/q2repro`
  (`d9b75971`). Build, profile/renderer tests, and windowed OpenGL/Vulkan
  visual parity (`base1`, `q2dm1`, Video Setup menu, live GL ↔ VK switching)
  are recorded; full campaign/save, demo, audio, input, and retail KEX peer
  interoperability gates remain open in fnTech2's ledger until independently
  verified here.
