# 2026-12-12 — Quake 1 (`q1` / `q1re`) ecosystem, 2021 Remaster, CSQC & tooling (`Q1-05`, `Q1-06`, `Q1-07`)

> **Status:** Records clean Win64 & Win32 builds, `15/15` Meson tests each, and live windowed OpenGL & Vulkan probes closing `Q1-05`, `Q1-06`, and `Q1-07` (plus `effectinfo.txt` polish on `Q1-04`). Full retail campaign playthroughs, direct interactive 1997 `Winquake.exe` desktop interop, and physical audio/controller checks remain open under `Q1-01`.

## Summary

This slice completes the Quake 1 de facto source-port ecosystem across `q1` and `q1re` while staying strictly clean-room `GPL-2.0-or-later` and portable across 32/64-bit architectures, GPU tiers, and both OpenGL and Vulkan:

1. **DarkPlaces/FTE `effectinfo.txt` & `FTE_PART_NAMESPACE_EFFECTINFO` (`Q1-04` polish)**
   - Added [`inc/q1/q1_effectinfo.h`](../../inc/q1/q1_effectinfo.h) and [`src/q1/q1_effectinfo.c`](../../src/q1/q1_effectinfo.c): multi-stage `effectinfo.txt` parser supporting `effect`, `count`, `countabsolute`, `type`, `color`, `size`, `alpha`, `time`, `gravity`, `bounce`, `airfriction`, `originjitter`, `velocityjitter`, `velocitymultiplier`, `lightradius`, `lightcolor`, `lighttime`, and `trailspacing`.
   - Wired `particleeffectnum` (`Q1_PF_particleeffectnum`), `"FTE_PART_NAMESPACE_EFFECTINFO"`, and true-color RGBA point/trail particle emission in `src/q1/q1_cl_main.c` and `src/q1/q1_pr_cmds.c`.
   - Verified on Arcane Dimensions 1.80 (`Q1_EffectInfo: loaded effectinfo.txt (132 effects, 355 stages)` and live floating embers on `ad_sepulcher`).

2. **Mod ecosystem, live switching, browsers & HUD/menu scaling (`Q1-05`)**
   - Enabled `.zip` archive mounting alongside `.pak`/`.pk3` for Q1 profiles (`src/common/files.c`), repeated comma/semicolon-stacked `-game <base> -game <addon>` mod stacking, and non-latched live `game <mod>` switching tearing down Q1 server/client state (`Q1_SV_PrepareGameSwitch()` / `Q1_SV_FinishGameSwitch()` / `Q1_CL_OnGameChanged()`) around `CL_RestartFilesystem(false)` with zero leaked handles.
   - Added `maps [filter]` with BSP worldspawn titles (`Q1_BSP_ReadTitleFromVFS()`) and `map`/`changelevel` tab completion (`Q1_Map_c`).
   - Added in-game **Mods Browser** (`menu_mods` / `Q1_M_MODS`), **Maps Browser** (`menu_maps` / `Q1_M_MAPS` with BSP titles, skill selector, and AppleDouble `._*` / item-box `b_*` filtering), and expanded `fntech2-launcher` Q1 community mod catalog (`src/launcher/launcher_catalog.cpp`: `ad`, `alkaline`, `copper`, `dwell`, `quoth`, `honey`, `dopa`, `mg1`, `mg3`, `slayers`, plus `.zip` discovery).
   - Added `scr_sbarscale`, `scr_menuscale`, `scr_conscale` (bridged to `con_scale`), and optional modern transparent widescreen HUD (`scr_sbarstyle 1`) in `src/q1/q1_sbar.c`, `src/q1/q1_menu.c`, and `src/q1/q1_cl_main.c`.

3. **2021 Quake 1 Enhanced Remaster parity (`Q1-06`)**
   - Added clean-room localization loader [`inc/q1/q1_loc.h`](../../inc/q1/q1_loc.h) / [`src/q1/q1_loc.c`](../../src/q1/q1_loc.c) loading `localization/loc_english.txt` and `localization/loc_english_mod.txt` (`1,646` entries on retail Steam `rerelease/`) with `$key` and `{0}`..`{7}` / `{}` positional & sequential argument expansion across prints, centerprints, map titles, finale/cutscene text, and `Q1_PF_VarString`.
   - Added `Q1_DecodeLmpSkin()` (`src/q1/q1_wad.c`) decoding Remaster `progs/*_XX_00.lmp` skins into opaque RGBA + fullbright glowmap textures, and enabled adjacent `.md5mesh` / `.md5anim` GPU-skinned model overrides on **both OpenGL (`src/refresh/models.c`) and Vulkan (`src/rend_vk/vk_entity.c`)** with live zero-hitch toggle `r_q1_md5 1|0` (synchronized to `gl_md5_use`/`vk_md5_use` and player skin recolor invalidation).
   - Wired `Q1_SVC_ACHIEVEMENT` (`52`) and map presence updates in `src/q1/q1_cl_parse.c` cleanly into `Q1_Online_NotifyAchievement` / `Q1_Online_UpdatePresence` (`q1re`-scoped, quiet when no optional provider is installed).
   - Verified read-only against Steam 2021 Remaster (`rerelease/`) under both `com_gameProfile=q1` and `com_gameProfile=auto` (auto-selecting `q1re` and mounting `QuakeEX.kpf` with `612` files), live-switching `id1` (`e1m1`) → `dopa` (*Dimension of the Past* `e5m1`) → `mg1` (*Dimension of the Machine* `start`), Nine Inch Nails `id1/music/track*.ogg` playback, and pixel-verified `r_q1_md5 1` ↔ `0` switching on both OpenGL and Vulkan.

4. **Client-Side QuakeC (`EXT_CSQC`), speedrun demo tooling & NetQuake `slist` (`Q1-07`)**
   - Added completely isolated clean-room Client-Side QuakeC VM [`inc/q1/q1_csqc.h`](../../inc/q1/q1_csqc.h) / [`src/q1/q1_csqc.c`](../../src/q1/q1_csqc.c) supporting v6 and FTE v7 16/32-bit `csprogs.dat`, strict bounds checks, `500,000`-op runaway watchdog, `setjmp`/`longjmp` fault isolation (`cl_nocsqc` override), virtual-to-framebuffer 2D scaling, WAD2 `"gfx/"` fallback stripping, and all `EXT_CSQC` 2D/3D/stat/string/tokenize/sprintf builtins used by Arcane Dimensions 1.80.
   - Raised `Q1_MAX_CL_STATS` from `32` to `256` (`inc/q1/q1_defs.h`), implemented server `#232 addstat` (`DP_SV_CLIENTSTAT`) transmitting stats `32..255` via `Q1_SVC_UPDATESTAT` on protocol != `15`, added `"DP_SV_CLIENTSTAT"` and `"EXT_CSQC"` to `q1_supported_extensions[]`, guarded `Q1_LiquidAlpha_Changed()` against no-op string formatting changes (`"1"` vs `"1.000"`), and invalidated CSQC cached pic handles on `Q1_CL_ReloadMapMedia()`.
   - Implemented `.dem` frame indexing and speedrun playback tooling (`demo_setspeed`, `demo_pause` / `demo_togglepause`, `demo_seek`, `demo_rewind` with silent audio during seek) plus `scr_showtimer`, `scr_showspeed`, and demo pause/speed HUD badges rendered even when CSQC replaces the stock status bar.
   - Added portable non-blocking UDP LAN broadcast + loopback + optional DP master (`cl_q1_master:27950`) server discovery [`inc/q1/q1_slist.h`](../../inc/q1/q1_slist.h) / [`src/q1/q1_slist.c`](../../src/q1/q1_slist.c) with loopback/LAN-NIC same-host deduplication, wired to `slist` and the in-game `Q1_M_JOIN` (`menu_join`) server browser.

## Environment & build identity

- **Base commit**: `03235a5e` (`main`), `q2proto` `17cdce41baa1032dee9e79cfe2f110a90f7b13e8`
- **Host OS**: Windows 11
- **Toolchains**: MSVC Visual Studio 2026 Insiders (`x64` and `x86`)
- **GPUs observed**: Intel(R) Iris(R) Xe Graphics (OpenGL 4.6) / NVIDIA GeForce RTX 4060 Laptop GPU (Vulkan)
- **Audio**: OpenAL Soft 1.24.3
- **Executables**:
  - `meson/build/win64-dev/fntech2.exe`, `meson/build/win64-dev/fntech2.ded.exe`
  - `meson/build/win32-dev/fntech2.exe`, `meson/build/win32-dev/fntech2.ded.exe`

## Automated test results

- **Windows x64 (`meson/build/win64-dev`)**: `15 / 15` Meson tests **PASS** (`q1_compat_tests`, `online_provider_tests`, `launcher_core_tests`, `game_profile_tests`, `renderer_tests`, etc., `0` warnings).
- **Windows x86 (`meson/build/win32-dev`)**: `15 / 15` Meson tests **PASS** (`0` warnings).
- **Unit coverage added (`test_q1_05_06_07_ecosystem` in `tests/q1_compat_tests.c`)**:
  - `effectinfo.txt` multi-stage parsing, RGBA color ranges, and `FTE_PART_NAMESPACE_EFFECTINFO` lookup.
  - `$qc_*` localization parsing, `{0}`/`{1}` positional and `{}` sequential placeholder expansion, and nested `$key` expansion.
  - `Q1_DecodeLmpSkin()` opaque RGBA + fullbright glowmap extraction and malformed-size rejection.
  - Isolated CSQC VM execution, malformed header/statement rejection, and infinite-loop runaway-watchdog recovery without crashing.
  - `Q1_SList` NetQuake `CCREQ_SERVER_INFO` / `CCREP_SERVER_INFO` codec round-trip and malformed-packet rejection.
  - `checkextension()` registry for `EXT_CSQC`, `DP_SV_CLIENTSTAT`, `FTE_PART_NAMESPACE_EFFECTINFO`, and `QUAKE_EX`.

## Live windowed verification (all isolated under `.tmp/q1_eco_verify/`, `EXIT=0`)

| Probe | Profile / Install (read-only) | Renderers | Observed facts |
| --- | --- | --- | --- |
| Arcane Dimensions 1.80 CSQC + `effectinfo.txt` | `q1`, `E:\Games\Quake`, `-game ad` | OpenGL & Vulkan | Loaded `effectinfo.txt` (`132` effects, `355` stages) and `csprogs.dat` (`335` funcs, `6456` stmts) with `0` faults; visually verified full custom AD CSQC HUD (`ad_sbar0.lmp` + digits + Ranger face) and speedrun timer/speedo on `start`, `ad_sepulcher` (with floating brazier embers), and `ad_azad`. |
| Live `game <mod>` switching, Mods & Maps Browsers | `q1`, `E:\Games\Quake` | OpenGL | Switched `id1` → `game ad` → `maps ad_` (`36` maps with BSP titles) → `map start` (full AD CSQC HUD) → `game id1` in one session (`0` errors); verified `menu_mods` and `menu_maps` (`67` maps, BSP worldspawn titles, skill selector, zero `._*`/`b_*` noise). |
| Modern widescreen HUD & speedrun demo tooling | `q1`, `E:\SteamLibrary\steamapps\common\Quake` | OpenGL & Vulkan | Verified `scr_sbarstyle 1` transparent widescreen HUD + `scr_showtimer 1` / `scr_showspeed 1`; verified `playdemo demo1` → `demo_setspeed 2` → `demo_seek 10` → `demo_rewind 4` → `demo_pause` freezing cleanly at `00:06.042`, `32 UPS`, `DEMO PAUSED` on `e1m3`. |
| Live NetQuake `slist` + `Q1_M_JOIN` Server Browser | `q1`, `E:\SteamLibrary\steamapps\common\Quake` | OpenGL + `fntech2.ded` | Live `fntech2.ded.exe` (`fnTech2_Q1_Arena`, `dm4`, `0/8`, UDP `26000`) discovered in `13ms` and rendered as a single deduplicated row inside `menu_join`. |
| 2021 Quake Remaster (`id1`, `dopa`, `mg1`, MD5 toggle) | `q1` & `auto` → `q1re`, `E:\SteamLibrary\steamapps\common\Quake\rerelease` | OpenGL & Vulkan | Auto-detected `q1re` and mounted `QuakeEX.kpf` (`612` files); loaded `1,646` localization entries; streamed Nine Inch Nails `track06.ogg`/`track03.ogg`/`track05.ogg`; loaded GPU-skinned MD5 viewmodels/monsters (`A* progs/v_shot.mdl`, `player.mdl`, `soldier.mdl`, `dog.mdl`, etc.); live-switched `id1` (`e1m1`) → `dopa` (`e5m1`) → `mg1` (`start`); pixel-verified `r_q1_md5 1` ↔ `0` (`23,922` changed pixels GL / `23,175` VK in weapon crop showing rounded MD5 vs polygonal 1996 MDL). |

## Remaining open items (outside `Q1-05`/`Q1-06`/`Q1-07`)

- `Q1-01`: Direct interactive desktop UDP & `.sav` interop against unmodified 1997 `Winquake.exe`, full 4-episode + `hipnotic` + `rogue` campaign playthroughs, and physical OpenAL audio listening / SDL3 gamepad hardware checks.
- `ONL-02`: Live cross-platform `q1re` / `q2re` optional online-services qualification.
