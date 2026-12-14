# Q2CL-01, Q2CL-02, and Q2CL-03: Classic Quake II Vulkan Save Interop, Classic Mod Ecosystem, and General KMQuake2 / Lazarus (`kmq2`) Support

- **Date:** 2026-12-14
- **Base commit:** `067abfd5` (`q2proto`: `17cdce41baa1032dee9e79cfe2f110a90f7b13e8`)
- **Roadmap tasks:** `Q2CL-01` (advanced, remains `PARTIAL` / open), `Q2CL-02` (advanced, remains `PARTIAL` / open), **`Q2CL-03` (CLOSED)**
- **Host & toolchains:**
  - Windows 11, NVIDIA GeForce RTX 4060 Laptop GPU
  - Windows x64 (`meson/build/win64-dev`): MSVC 19.50 (VS 18 Insiders, x64) — `33 / 33` Meson test suites `PASS`
  - Windows x86 (`meson/build/win32-dev`): MSVC 19.44 (VS 2022 Community, x86) — `33 / 33` Meson test suites `PASS`
  - Vulkan SPIR-V check: `python scripts/gen_vk_shaders.py --check` (`93` embedded modules across `10` headers, fresh)

## Executive summary

This round delivered three coordinated slices across the Quake II classic and KMQuake2/Lazarus ecosystem while strictly enforcing profile isolation, engine-only GPL compliance, and honest gate accounting:

1. **Q2CL-01 (Classic `q2` & mission packs — major progress, remains `[ ]`):** Resolved the Win32 Vulkan classic savegame DLL base-relocation blocker (`ReadLevel: function pointers have moved`) by reserving the preferred Win32 DLL base (`0x20000000` / `0x10000000`) prior to Vulkan ICD initialization and lazy-allocating `vk_md2_t::script_assets` (`-448.76 MiB` static `.bss` reduction in `win32-dev/fntech2.exe`). Verified bidirectional 1998 DRM-free retail `quake2.exe` ↔ fnTech2 classic savegame exchange on **both OpenGL and Vulkan**, an exhaustive **109 / 109** retail map sweep across `baseq2` (47), `xatrix` (25), `rogue` (32), and `ctf` (5), `base1 -> base2 -> base1` hub transitions, `idlog.cin+base1`, and mission packs on OpenGL & Vulkan. Remains open because standalone `3.05`–`3.19` retail `gamex86.dll` installers are not locally present and manual full-campaign / physical audio (`AUD-01`) / controller (`INP-01`) sign-off cannot be automated.
2. **Q2CL-02 (Classic community mods & HD asset packs — major progress, remains `[ ]`):** Fixed two real classic-mod compatibility bugs in `src/server/game3_proxy/game3_proxy.c` (extending `game3_needs_basedir_cwd()` to all classic `q2`/`q2-demo` mods so legacy 1998 `fopen()` calls succeed, and bounds-checking `translate_edict_from_game`/`translate_edict_to_game` against `max_edicts` to fix a real Eraser Bot v1.010 join crash). Qualified **15 / 15** additional local classic mod configurations (including *Rocket Arena 2* live UDP `27988` client/server on OpenGL & Vulkan, 1998 *JailBreak v2.3a*, *Eraser Bot v1.010*, *WOD Xtreme*, *Awakening 2*, *Generations*, *Q2-25*, *Lazarus Classic*, *Unseen*, *Plasma*, *StroggQ2*, *Detain v3*, *YSPQ*, and *Gladiator Recon* x86 + x64) plus neural-upscale 2.0.1 HD texture/model/skybox packs with opt-in `fs_allow_pk3` on OpenGL & Vulkan. Remains open because *Chaos DM*, *LMCTF*, *Weapons Factory*, and classic *Freeze Tag* are not present in local fixtures.
3. **Q2CL-03 (General KMQuake2 / Lazarus campaign & mod compatibility — CLOSED `[x]`):** Delivered all four acceptance pillars end-to-end: (1) isolated `kmq2` startup profile (`com_gameProfile kmq2`, aliases `kmquake2`, `lazarus`, `kmq2-lazarus`) + `fntech2-launcher` companion card discovery (bringing the catalog to **20 registered profiles across 17 id Tech 2 titles**); (2) generalized 32-bit & 64-bit `kmq2_proxy` supporting standard KMQuake2 0.20–0.21 / Lazarus modules, extended limits (`8192` edicts/models, `2048` images, `+/-32768` coords), custom TEs, `svc_fog`/`svc_sky`, loop attenuation, high stats, HUD conditionals, `basegame`..`basegame3` multi-mod search paths, and `SAVEGAME_USE_FUNCTION_TABLE` safety — live-verified on **11 / 11** real Win64 & Win32 KMQuake2/Lazarus DLLs; (3) `.pk3` mounting, bounds-checked zlib Deflate `.savz` cross-process save/load (verified on Win64 & Win32), and `scripts/*.arena` + `levelshots/` previews in both Classic UI (`maps`, `startserver`) and Modern RmlUi (`campaigns`, `startserver`) on OpenGL & Vulkan; (4) generalized World & Model `.script` material shaders (`animmap`, `scroll`, `turb`/`warp`, `rotate`/`scale`/`stretch`, spherical `envmap`, animated `glow`, `detail` mod2x, `alphatest`, `twosided`, `noshadow`, lightmapped translucent glass, and planar `mirror`/`func_reflect`) with pixel-verified OpenGL & Vulkan parity and verified `q2re`/`q2-test`/`gravitybone` non-regression.

---

## 1. Q2CL-01: Classic Quake II (`q2`) Vulkan save interop & retail map sweep

### Root cause & fix for Win32 Vulkan classic savegame relocation

Classic retail 1998 `gamex86.dll` serializes raw function pointers inside savegames and rejects loads if Windows relocates the DLL away from its preferred image base (`0x20000000`, or `0x10000000` for older builds). Previously, `win32-dev/fntech2.exe` carried a `556.89 MiB` static `.bss` segment (primarily a fixed `vk_md2_script_assets_t` array embedded inside `vk_md2_t` in `src/rend_vk/vk_entity.c`), and Vulkan ICD loading could claim the `0x20000000` VA range before `gamex86.dll` loaded.

- **`src/rend_vk/vk_entity.c`**: Switched `vk_md2_t::script_assets` to lazy heap allocation only when an MD2 model actually binds `.script` material assets, reducing `win32-dev/fntech2.exe` static `.bss` by **448.76 MiB** (`556.89 MiB` → `109.90 MiB`) and freeing `0x10000000`–`0x2FFFFFFF`.
- **`inc/common/gamedll.h`, `src/common/gamedll.c`, `src/common/common.c`**: Added `Sys_ReserveClassicGameDllBase()` / `Sys_ReleaseClassicGameDllBase()` invoked early in `Qcommon_Init` (Win32 x86 `q2`/`q2-demo`/`q2-test` profiles) to hold the preferred DLL VA window across Vulkan ICD initialization and release it right before `LoadLibraryA`.

### Observed runtime results (`win32-dev`, read-only `E:\Games\q2Clean`)

| Verification check | Executable / renderer | Observed outcome |
| --- | --- | --- |
| Retail 1998 `quake2.exe` save → fnTech2 Vulkan load | `win32-dev/fntech2.exe`, Vulkan | `PASS` — `Game library base address: 20000000`, loaded retail 1998 save (`vk_from_retail98.png`), `0` errors |
| fnTech2 Vulkan save → fnTech2 OpenGL & retail `quake2.exe` load | `win32-dev/fntech2.exe` (GL) & retail `quake2.exe` | `PASS` — clean bidirectional round-trip (`gl_from_vk_save.png`), `0` errors |
| Exhaustive `baseq2` map sweep | `win32-dev/fntech2.ded.exe` | `PASS` — **47 / 47** retail maps (`0` errors) |
| Exhaustive `xatrix` (*The Reckoning*) map sweep | `win32-dev/fntech2.ded.exe` | `PASS` — **25 / 25** retail maps (`0` errors) |
| Exhaustive `rogue` (*Ground Zero*) map sweep | `win32-dev/fntech2.ded.exe` | `PASS` — **32 / 32** retail maps (`0` errors) |
| Exhaustive `ctf` (*Threewave CTF*) map sweep | `win32-dev/fntech2.ded.exe` | `PASS` — **5 / 5** retail maps (`0` errors) |
| Hub transition round-trip (`base1 -> base2 -> base1`) | `win32-dev/fntech2.exe`, OpenGL & Vulkan | `PASS` — clean entity/level state transition on both renderers (`0` errors) |
| VFS cinematic chain (`idlog.cin+base1`) | `win32-dev/fntech2.exe`, OpenGL | `PASS` — `idlog.cin` streamed from `.pak` and transitioned cleanly to `base1` (`rc=0`); missing `ntro.cin`/`xin.cin`/`rintro.cin` in this fixture skipped gracefully to map (`rc=0`) |
| Mission pack windowed checks (`xatrix/xswamp`, `rogue/rmine1`, `ctf/q2ctf1`) | `win32-dev/fntech2.exe`, OpenGL & Vulkan | `PASS` — all `6 / 6` renderer runs exited `rc=0` with `0` errors |

### Remaining gaps (keeping `Q2CL-01` open)

- Standalone retail `3.05`–`3.19` `gamex86.dll` installers are not locally present.
- Full manual end-to-end retail campaign playthroughs and subjective physical OpenAL listening (`AUD-01`) / physical controller (`INP-01`) sign-off remain open.

---

## 2. Q2CL-02: Classic community mods & HD asset packs

### Compatibility fixes landed

- **`src/server/game3_proxy/game3_proxy.c` (`game3_needs_basedir_cwd`)**: Extended `longjmp`-safe scoped `basedir` CWD handling to all classic `Com_GameIsQ2()` / `Com_GameIsQ2Demo()` mods, allowing 1998–2001 DLLs calling relative `fopen()` (`eraser\bots.cfg`, `jail\maps.txt`, `arena\arena.cfg`) to locate their data files when `fntech2.exe` runs from outside the game directory.
- **`src/server/game3_proxy/game3_proxy.c` (`translate_edict_from_game`, `translate_edict_to_game`, wrappers)**: Replaced raw `num_edicts` assertion with `max_edicts` bounds validation returning `NULL` cleanly and added `NULL` guards in `wrap_cprintf`, `wrap_setmodel`, `wrap_linkentity`, and `wrap_unlinkentity`, fixing an Eraser Bot v1.010 crash on live client join.
- **`src/common/files.c` (`fs_allow_pk3`)**: Added opt-in `fs_allow_pk3` (default `0` on `q2` to preserve strict retail `.pak`/`.pkz` precedence; always mounted natively on `kmq2`) so players can enable `.pk3` community HD texture packs cleanly on classic `q2`.

### Observed runtime results (`win32-dev` & `win64-dev`)

| Mod / pack | Module & arch | Verification scope | Outcome |
| --- | --- | --- | --- |
| *Rocket Arena 2* (`arena`, v2.25) | `arena\gamex86.dll` (x86) | Dedicated (`devra1`) + live UDP `27988` client on OpenGL & Vulkan (`q2cl02_ra2_live_{opengl,vulkan}.png`) | `PASS` |
| *JailBreak v2.3a* (`jail`, from `E:\_SOURCE\_ASSETS\Q2-FREEZETAG`) | `jail\gamex86.dll` (x86) | Dedicated (`q2dm1`) + live windowed client on OpenGL & Vulkan (`q2cl02_jailbreak_{opengl,vulkan}.png`) | `PASS` |
| *Eraser Bot v1.010* (`eraser`) | `eraser\gamex86.dll` (x86) | Dedicated (`q2dm1`) + live windowed client on OpenGL & Vulkan (`q2cl02_eraser_{opengl,vulkan}.png`) | `PASS` |
| *WOD Xtreme* (`weapons`) | `weapons\gamex86.dll` (x86) | Dedicated (`q2dm1`) + live windowed client on OpenGL & Vulkan (`q2cl02_weapons_wodx_{opengl,vulkan}.png`) | `PASS` |
| *Awakening 2* (`awaken2`) | `awaken2\gamex86.dll` (x86) | Dedicated (`q2dm1`) | `PASS` |
| *Generations* (`gen`) | `gen\gamex86.dll` (x86) | Dedicated (`q2dm1`) | `PASS` |
| *Q2-25* (`q2-25`) | `q2-25\gamex86.dll` (x86) | Dedicated (`techbase`, `InitGame Q25`) | `PASS` |
| *Lazarus Classic* (`lazarus`) | `lazarus\gamex86.dll` (x86) | Dedicated (`animation`, `InitGame (Lazarus)`) | `PASS` |
| *Unseen* (`unseen`) | `unseen\gamex86.dll` (x86) | Dedicated (`usdm1`) | `PASS` |
| *Plasma* (`plasma`) | `plasma\gamex86.dll` (x86) | Dedicated (`q2dm1`) | `PASS` |
| *StroggQ2* (`stroggq2`) | `stroggq2\gamex86.dll` (x86) | Dedicated (`q2dm1`) | `PASS` |
| *Detain v3* (`detain_v3`) | `detain_v3\gamex86.dll` (x86) | Dedicated (`detain_v3_part1`) | `PASS` |
| *YSPQ* (`yspq`) | `baseq2\gamex86.dll` (x86) | Dedicated (`yinyangspq2`) | `PASS` |
| *Gladiator Recon* (`gladiator_recon`) | `gamex86.dll` (x86) & `gamex86_64.dll` (x64) | Dedicated (`q2dm1`) on both Win32 & Win64 | `PASS` |
| Neural-Upscale 2.0.1 HD packs (`neural_textures.pk3` 2,201 PNGs + `neural_models.pkz` + `unit_skyboxHD.pak`) | `baseq2\gamex86.dll` (x86) | `fs_allow_pk3 0` (`.pk3` blocked, `.pkz`/`.pak` mounted) vs `fs_allow_pk3 1` (`.pk3` mounted) + OpenGL & Vulkan `base1` captures (`q2cl02_hd_base1_{opengl,vulkan}.png`) | `PASS` |

### Remaining gaps (keeping `Q2CL-02` open)

- External classic mods named in the task (*Chaos DM*, *LMCTF*, *Weapons Factory*, and classic *Freeze Tag* — noting `E:\_SOURCE\_ASSETS\Q2-FREEZETAG` actually holds 1998 *JailBreak v2.3a*) are not present in local fixtures.

---

## 3. Q2CL-03: General KMQuake2 / Lazarus (`kmq2`) support — CLOSED

### Architectural & implementation summary

1. **Isolated `kmq2` startup profile & launcher discovery** (`inc/common/game_profile.h`, `src/common/game_profile.cpp`, `src/common/game_icon.cpp`, `src/common/files.c`, `src/common/gamedll.c`, `src/launcher/launcher_catalog.cpp`):
   - Registered `GAME_PROFILE_KMQ2` (`com_gameProfile kmq2`, aliases `kmquake2`, `lazarus`, `kmq2-lazarus`), expanding the catalog to **20 immutable startup profiles across 17 id Tech 2 titles**.
   - Owns `baseq2` + `.pak`/`.pkz`/`.pk3` archives, `basegame`/`basegame2`/`basegame3` multi-mod search paths, `fntech2_kmq2.cfg` / `fntech2_kmq2_server.cfg`, `FNTECH2_MODULE_ABI_KMQ2`, and dual x64/x86 native module support (`kmq2gamex64.dll`, `kmq2gamex86.dll`, `kmq2game*.so`/`.dylib`).
   - `fntech2-launcher` surfaces a dedicated **KMQuake2 / Lazarus** companion card alongside `q2` when KMQuake2 modules exist under an install without perturbing `com_gameProfile auto`.
2. **Generalized KMQuake2 0.20–0.21 / Lazarus proxy** (`inc/shared/kmq2_game.h`, `src/server/kmq2_proxy/{kmq2_proxy.h,kmq2_proxy.c}`, `src/server/game.c`, `src/client/{tent,effects,entities,cin,cgame_classic}.c`, `src/refresh/{images,surf}.c`):
   - Added standard 100-byte `kmq2_std_entity_state_t` (`modelindex5`, `modelindex6`, `renderfx`, `alpha`, `attenuation`), 32-bit & 64-bit module import/export marshalling, extended limits (`8192` edicts/models, `2048` images, `+/-32768` world coords), custom TEs (`TE_BLASTER2`, `TE_PLASMA_EXPLOSION`, `TE_LIGHTNING`, `TE_FLAME`, `TE_STAIN`, `TE_FLARE`, etc.), dynamic `svc_fog` / `svc_sky`, server-controlled looped sound attenuation, high stats (`251..255 -> 56..60`), HUD conditionals, and `SAVEGAME_USE_FUNCTION_TABLE` safety.
3. **Bounds-checked zlib `.savz` savegames & `.arena` / `levelshots/` UI previews**:
   - `inc/server/save_kmq2.h`, `src/server/save_kmq2.c`, `src/server/save.c`: Zlib Deflate ZIP `.savz` read/write and `OpenCompressedFile` import with strict path-containment and decompression-size guards against zip bombs and traversal.
   - `inc/common/arena.h`, `src/common/arena.c`: Quake 3 / KMQuake2 `scripts/*.arena` metadata parser (`map`, `longname`, `type`, `bots`, `fraglimit`, `timelimit`) and `levelshots/<map>.{png,jpg,tga,pcx}` resolver, wired into Classic UI **Map Browser** & **Start Server** (`src/client/ui/{mods,menu}.c`, with dynamic overlap-free margin placement) and Modern RmlUi **Campaigns** & **Start Server** (`src/client/ui_rmlui/`, fixing leading-`/` VFS texture loading in `rml_host.c:Host_LoadTexture`).
4. **Generalized World & Model `.script` material shaders (OpenGL & Vulkan parity)**:
   - `inc/common/kmq2_script.h`, `src/common/kmq2_script.c`, `src/refresh/{gl.h,state.c,surf.c,tess.c,shadow.c,models.c,mesh.c}`, `src/rend_vk/{vk_world.c,vk_entity.c,vk_shadow.c}`: Full KMQuake2 world and model material directives (`animmap`, `scroll`, `turb`/`warp`, `rotate`/`scale`/`stretch`, spherical `envmap`, animated `glow` + wave + `noise`, `detail` mod2x overlay, `alphatest`, `twosided`, `noshadow`, lightmapped translucent glass, and planar `mirror`/`func_reflect` → `DSURF_REFLECT`/`VK_WORLD_VERTEX_REFLECT`, including scripted opaque & envmap faces inside Vulkan's planar reflection pass and `GL_LoadUniforms()` under `r_gl_mdi`).

### Observed verification results (`Q2CL-03`)

- **Automated C/C++ tests**: `33 / 33` Meson test suites `PASS` on both `win64-dev` and `win32-dev` (including expanded `kmq2_abi_tests`, `core_features_tests` `.arena` parser tests, `game_profile_tests` 20-profile catalog checks, and `launcher_core_tests`).
- **Real KMQuake2 / Lazarus module matrix (`11 / 11` PASS, `0` errors)**:
  - `baseq2/kmq2gamex64.dll` (`base1` + `.pk3` map `q2_q3dm13` from `LostWorld_kmq2 version.pk3`)
  - `baseq2/kmq2gamex86.dll` (`base1`)
  - `missionpack/kmq2gamex64.dll` & `kmq2gamex86.dll` (`base1`)
  - `zaero/kmq2gamex64.dll` & `kmq2gamex86.dll` (`base1`)
  - `rogue/kmq2gamex64.dll` (`rmine1`)
  - `awaken2/kmq2gamex64.dll` (`q2dm1`)
  - `3zb2/kmq2gamex64.dll` (`q2dm1`)
  - `xatrix/kmq2gamex86.dll` (`xswamp`)
- **Cross-process `.savz` zlib save/load round-trips (`VK save -> fresh process GL load`, `0` errors)**:
  - Win64 (`win64-dev`): valid ZIP (`47,300 B`, entries `base1.sav`, `base1.sv2`), loaded cleanly on OpenGL (`kmq2_win64_base1_vk.png`, `kmq2_win64_load_savz_gl.png`).
  - Win32 (`win32-dev`): valid ZIP (`44,474 B`, entries `base1.sav`, `base1.sv2`), loaded cleanly on OpenGL (`kmq2_win32_base1_vk.png`, `kmq2_win32_load_savz_gl.png`).
- **UI `.arena` + `levelshots/` visual parity (OpenGL & Vulkan, `8 / 8` PASS, visually inspected)**:
  - Classic Map Browser (`ui_classic_maps_{opengl,vulkan}.png`): hi-res `base1` levelshot + `Outer Base (KMQuake2)` + `SP COOP`.
  - Classic Start Server (`ui_classic_startserver_{opengl,vulkan}.png`): hi-res `q2dm1` (*The Edge*) levelshot positioned cleanly left of menu items + `DM DUEL TDM`.
  - Modern RmlUi Start Server (`ui_rmlui_startserver_{opengl,vulkan}.png`): dark preview card with real `q2dm1` levelshot + `The Edge` + `q2dm1 DM DUEL TDM`.
  - Modern RmlUi Campaigns (`ui_rmlui_campaigns_{opengl,vulkan}.png`): left preview card with real `base1` levelshot + `Outer Base (KMQuake2)` + `SP COOP` + `KMQuake2 / Lazarus` badge + `48 maps`.
- **World & Model `.script` shader visual parity (OpenGL & Vulkan, visually inspected)**:
  - Real `.pk3` map `LostWorld_kmq2 version.pk3` (`q2_q3dm13`): pixel-verified OpenGL & Vulkan parity (`kmq2_q2_q3dm13_{opengl,vulkan}.png`).
  - World + Model `.script` showcase (`kmq2_worldscript_{opengl,vulkan}.png`): pixel-verified GL & VK symmetry across scrolling `animmap` + animated `glow` (`e1u1/ggrat5_2`), `turb` + spherical `envmap` (`e1u1/grate2_5`), planar `mirror` + `4x4` `detail` mod2x reflecting both world lights and envmap ceiling beams (`e1u1/metal3_5`), lightmapped translucent `trans 0.55` `twosided` glass (`e1u1/wndow0_3`), and real `kmq2_pak01.pk3` glowing blaster barrel.
- **Sibling profile non-regression**:
  - `q2re` (Win64): `PASS` (`rc=0`)
  - `q2-test` (Win32): `PASS` (`rc=0`)
  - `gravitybone` (Win32 retail `E:\SteamLibrary\steamapps\common\gravitybone`, `parlo1` + `hof1`): `PASS` (`rc=0`, `0` errors)
