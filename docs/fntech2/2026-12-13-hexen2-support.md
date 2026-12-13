# 2026-12-13 — Hexen II (`hexen2`) profile, HexenC VM, 8-hull BSP29, RAPO v50, Protocol 18/19, HUD/menus, and OpenGL/Vulkan verification

## Summary

Implemented immutable startup profile isolation and clean-room engine support
for Raven Software's *Hexen II* (`hexen2`, retail v1.03/v1.11, *Portal of
Praevus* `portals` v1.12, Hexen II Demo, and HexenWorld/mod layouts) across
Windows x64, Windows x86, OpenGL, and Vulkan without regressing any existing
fnTech2 profile (`q1`, `q1re`, `q2`, `q2-demo`, `q2-test`, `q2re`,
`gravitybone`, `tfol`, `aqtion`, `dday`, `paintball2`).

## Scope implemented

1. **Profile isolation, discovery & launcher (`inc/common/game_profile.h`,
   `src/common/game_profile.cpp`, `src/common/game_icon.cpp`,
   `src/common/mapdb.c`, `src/launcher/launcher_catalog.cpp`)**:
   - Registered the 12th profile `FNTECH2_PROFILE_HEXEN2` (`hexen2`, aliases
     `h2`, `hexen-2`, `hexenii`), 10th title `FNTECH2_TITLE_HEXEN2`, ABI
     `FNTECH2_MODULE_ABI_HEXENC`, marker `FNTECH2_MARKER_HEXEN2`, base
     directory `data1`, config `fntech2_hexen2.cfg` /
     `fntech2_hexen2_server.cfg`, Steam App `9060`, and strict protocol family
     `FNTECH2_PROTO_FAMILY_HEXEN2` (Protocols `18` and `19`).
   - Added `Com_GameIsHexen2()` and `Com_GameUsesQ1Runtime()` so the shared
     id Tech 1/Hexen II runtime is strictly scoped and never leaks into Quake 1
     or Quake II profiles.
   - Added launcher `data1` discovery, `"HexenC"` architecture-neutral module
     resolution, friendly mod naming (`portals` → *Portal of Praevus*, `hw`,
     `siege`), hub fallback `mapdb`, and procedural gothic `"H2"` crest emblem
     plus retail executable icon probing.

2. **Hexen II asset formats (`inc/q1/h2_defs.h`, `src/q1/q1_bsp.c`,
   `src/q1/q1_model.c`, `src/q1/h2_strings.c`, `src/q1/q1_wad.c`,
   `src/refresh/models.c`, `src/rend_vk/vk_entity.c`)**:
   - **8-hull BSP29**: `H2_DMODEL_DISK_SIZE` (`80 B`, 8 headnodes per submodel),
     base vs. *Portal of Praevus* hull 4 bounds (`-16..-16..0`..`16..16..56` vs.
     `-8..-8..-8`..`8..8..8`), and worldspawn `"MIDI"` / `"CD"` music keys.
   - **RAPO v50 alias models**: 88-byte `RAPO` header with separate `num_st`
     and 16-byte `dnewtriangle_t` (`facesfront`, `vertindex[3]`, `stindex[3]`),
     skin transparency modes (`H2_MF_HOLEY`, `H2_MF_TRANSPARENT` T7G1,
     `H2_MF_SPECIAL_TRANS` T4A4), and `IDSP` v2 sprites on both OpenGL and
     Vulkan.
   - **Text & font assets**: `strings.txt`, `puzzles.txt`, `infolist.txt`,
     `maplist.txt` (`progs2.dat` selector), `gfx/menu/conchars.lmp` font
     loading, and quiet absence of Quake 1's `gfx.wad` on Hexen II.

3. **HexenC VM, 6-hull physics & hub saves (`inc/q1/q1_progs.h`,
   `src/q1/q1_progs.c`, `src/q1/h2_pr_cmds.c`, `src/q1/q1_world.c`,
   `src/q1/q1_sv_phys.c`, `src/q1/q1_save.c`)**:
   - HexenC v6 `progs.dat` loader accepting retail CRCs `38488` (v1.11),
     `26905` (*Portal of Praevus* v1.12), and `14046` (v1.03/demo), with
     dynamic field remapping (`H2_PR_RemapFields`), symbol binding
     (`H2_PR_BindSymbols`), extended opcodes (`H2_OP_CALL1H..8H`,
     `H2_OP_FETCH_GBL_*`, `H2_OP_CSTATE`/`CWSTATE` 20 Hz, `OP_RAND*` `c==0`),
     and the full 118-slot `h2_pr_builtins[]` table.
   - 6-hull collision selection (`ent.hull`), `H2_SOLID_PHASE`,
     `H2_MOVETYPE_BOUNCEMISSILE`/`FOLLOW`/`PUSHPULL`/`SWIM`, `movechain` +
     `H2_FL_MOVECHAIN_ANGLE`, and hub level transition snapshot persistence
     (`H2_Hub_*` on `changelevel <map> [startspot]`).

4. **Protocol 18/19 networking, client effects, HUD & menus (`src/q1/q1_net.c`,
   `src/q1/q1_sv_main.c`, `src/q1/q1_cl_parse.c`, `src/q1/q1_cl_main.c`,
   `src/q1/h2_effects.c`, `src/q1/h2_sbar.c`, `src/q1/h2_menu.c`)**:
   - UDP default port `26900` and `"HEXENII"` control-packet handshake.
   - Protocol 18/19 `svc_spawnbaseline` (16-bit `modelindex`, `scale`,
     `drawflags`, `abslight`), `svc_clientdata` (`H2_SU_IDEALROLL`),
     `svc_update_inv` (`49`, 46 RPG/artifact/armor/objective stats + 8 puzzle
     strings), `svc_reference` (`47`) + `H2_U_*` + `svc_clear_edicts` (`48`),
     `H2_SVC_PARTICLE2..H2_SVC_SOUND_UPDATE_POS`, `H2_TE_STREAM_*`, `clc_move`
     8-bit angles + `light_level`, `H2_CLC_INV_SELECT`/`GET_EFFECT`/`FRAME`,
     and `playerclass`.
   - Client-side `H2_CE_*` effects (`0..62`), entity `drawflags`/`abslight`/
     `H2_MF_FACE_VIEW`/dlights, HUD (`invleft`/`invright`/`invuse`,
     `+showinfo`, `+infoplaque`, `wf`, retail `.lmp` layout + procedural gothic
     fallback), and Hexen II native menu flow (Main → Single Player → Class
     Selection (4 base + 5th Demoness) → Class-specific Difficulty Selection).
   - Fixed viewer-entity replication/relinking (`ent == clent` in
     `H2_SV_WriteEntitiesToClient` and `i == q1_cl.viewentity` in
     `Q1_CL_RelinkEntities`) so empty-model / `EF_NODRAW` viewer entities
     (cutscenes, `cameramode`) retain accurate camera origins.

## Verification evidence

### Builds & automated test suites

- **Base commit**: `f5b60bbb` (branch `feat/hexen2-support`, worktree
  `.agents/temp/wt-hexen2`)
- **q2proto submodule**: `17cdce41baa1032dee9e79cfe2f110a90f7b13e8`
- **Host**: Windows 11, MSVC 19.44 (Visual Studio 2022 17.14), OpenGL on
  `Intel(R) Iris(R) Xe Graphics`, Vulkan on `NVIDIA GeForce RTX 4060 Laptop GPU`
- **Windows x64 (`meson/build/win64-dev`)**: Clean compile of `fntech2.exe`,
  `fntech2.ded.exe`, `fntech2-launcher.exe`, and all test binaries; `meson test`
  **21/21 PASS** (including new `hexen2_compat_tests`, updated
  `game_profile_tests`, `launcher_core_tests`, and zero regressions across
  `q1_compat_tests`, `q2_classic_compat_tests`, `renderer_tests`,
  `core_features_tests`, `rmlui_core_tests`).
- **Windows x86 (`meson/build/win32-dev`)**: Clean compile of all targets;
  `meson test` **21/21 PASS**.
- **Python test suite (`python -m pytest`)**: **100/100 PASS** (including
  `tests/generate_docs_tests.py`, `tests/docs_links_tests.py`, and
  `tests/game_profile_source_tests.py`).

### Runtime verification (clean-room synthetic Hexen II fixture)

No legitimate retail Hexen II installation (`data1/pak0.pak`, `pak1.pak`,
`portals/pak3.pak`) is present on this development machine. Runtime behavior
was verified against a clean-room synthetic `data1/` fixture containing a valid
8-hull BSP29 map (`maps/demo1.bsp`), a `RAPO` v50 3D crystal model
(`models/relic.mdl`), HexenC CRC `38488` `progs.dat` using `H2_OP_CALL1H`/
`H2_OP_CALL2H` fast-calls, `gfx/palette.lmp`, `gfx/menu/conchars.lmp`,
`strings.txt`, `puzzles.txt`, `infolist.txt`, and `maplist.txt`:

1. **Headless dedicated server (`fntech2.ded.exe`)**:
   - Command: `fntech2.ded.exe +set com_gameProfile hexen2 +set basedir <fixture> +set homedir <tmp> +map demo1 +wait 10 +quit`
   - Outcome: Exit `0`; mounted `data1`, bound UDP `26900`, loaded HexenC v6
     `progs.dat`, spawned `demo1` on Protocol `19` (`2 models`, `0` errors).
2. **Windowed OpenGL client (`fntech2.exe`, `+set r_renderer opengl +set vid_fullscreen 0`, `1280x720`)**:
   - Outcome: Exit `0`, zero console warnings/errors; rendered the lit 8-hull
     BSP29 hall, central altar pedestal, rotating `RAPO` v50 sapphire crystal
     relic (`models/relic.mdl`), Hexen II HUD (`Paladin HP:88 AC:38 BM:145
     GM:92 LV:4`), ruby HP bar, artifact slots, expanded RPG character sheet
     (`+showinfo`: `STR:15 INT:12 WIS:11 DEX:14 XP:4250`,
     `PUZZLE: Crystal Scepter`), and Objectives plaque (`+infoplaque`:
     `Seek the Crystal Scepter in Blackmarsh`) via engine `screenshotpng`.
3. **Windowed Vulkan client (`fntech2.exe`, `+set r_renderer vulkan +set vid_fullscreen 0`, `1280x720`)**:
   - Outcome: Exit `0`, zero console warnings/errors; pixel-for-pixel visual
     parity with OpenGL on the 3D scene, rotating `RAPO` v50 relic, HUD, and
     gothic native `SINGLE PLAYER` menu (`menu_singleplayer`).

## Open gates and remaining retail qualification

- **Retail installation verification (`OPEN`)**: Live client/server runs against
  user-supplied retail Hexen II `data1/pak0.pak` + `pak1.pak` (v1.03/v1.11),
  *Portal of Praevus* `portals/pak3.pak` + `progs2.dat` (v1.12), and official
  Hexen II Demo are required before any retail runtime gate moves to `PASS`.
- **Retail multiplayer, demo & hub-save interop (`OPEN`)**: Bidirectional
  Protocol `18`/`19` networking, `.dem` demo playback/recording, and multi-map
  hub savegame exchange against retail `h2.exe` / `glh2.exe` or *Hammer of
  Thyrion* (`uhexen2`) remain open pending retail data.
- **MIDI music & audio/input sign-off (`OPEN`)**: External OGG/WAV soundtrack
  overrides (`music/<midi>.ogg`) are wired through `H2_CL_PlayMidiTrack`;
  native MIDI synthesis (for original `.mid` lumps inside `pak0.pak`),
  retail `.wav` spatial mix, and physical controller checks remain open.
