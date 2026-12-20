# Compatibility Gap Resolutions, Renderer Hardening, and Optimizations — Round 5

- **Date**: 2026-12-20
- **Baseline commit**: `d403342f`
- **Platform / architectures**: Windows (`x64` MSVC `19.50.35724`, `x86` MSVC `19.44.35222`), `RelWithDebInfo`
- **Evidence level**: `Build` + `Unit` + `Live` (no open profile gate was upgraded to `PASS`)
- **Companion record**: [`2026-12-20-compatibility-and-optimization-round5.json`](2026-12-20-compatibility-and-optimization-round5.json)

## Scope and changes

### 1. Client parsing, weapon bar, POI, console, GTV, and enhanced FX
- [`inc/shared/shared.h`](../../inc/shared/shared.h): removed duplicate `MAX_IMAGES_EX`..`MAX_MAX_CONFIGSTRINGS` macro block.
- [`src/client/precache.c`](../../src/client/precache.c): fixed uninitialized stack read/write in `CL_ParsePlayerSkin` (`strchr(model_str, '\\')` instead of `strchr(model, '\\')`), removed assertion abort on overlong skin strings, bounds-checked `CL_LoadWheelIcons` and `CL_LoadWheelEntry` against `cl.csr.wheel*`, `MAX_WHEEL_ITEMS`, and `cl.csr.items`, and invalidated cached liquid-splash sound handles on `CL_RegisterSounds()`.
- [`src/client/wheel.c`](../../src/client/wheel.c): added `ref_epoch` tracking to `classic_wb_state_t` (rebuilding on `cls.ref_registration_epoch` mismatch and resetting in `CL_Wheel_Precache`) and bounds-checked item configstring indices before dereferencing `cl.configstrings`.
- [`src/client/screen.c`](../../src/client/screen.c): added negative-probe caching (`pb2_char_colors_probed` + `pb2_char_colors_fs_gen`) in `SCR_PB2_ColorLookup`, guarded `scr_damage_indicator_time <= 0`, bounds-checked `SCR_AddPOI` image indices, guarded `SCR_DrawPOIs` against zero image dimensions and out-of-range palette indices (`& 255`), and selected `SIN_STAT_HEALTH` in `SCR_DrawVectorCrosshair` for SiN.
- [`src/client/enhanced_effects.c`](../../src/client/enhanced_effects.c): snapshotted `orig_count` and deferred `CL_Gore_OnBloodParticleHit` callbacks until after collision and compaction loops complete, eliminating mid-loop pool reallocation and slot-eviction corruption.
- [`src/client/console.c`](../../src/client/console.c): clamped `con.x <= con.linewidth` on resize, guarded `con.x >= con.linewidth || con.x >= CON_LINEWIDTH` in `Con_Print`, and clamped `con_height` to `[0.1, 1.0]` in `Con_DrawSolidConsole`.
- [`src/client/gtv.c`](../../src/client/gtv.c): sized `emit_gamestate` configstring buffers to `CS_MAX_STRING_LENGTH`, switched `MSG_PackPlayer` in `CL_GTV_EmitFrame` to `cls.gtv.psFlags`, and added `>= 2048` packet overflow guards in `CL_GTV_WriteMessage`.

### 2. VFS, audio zones, liquid splashes, arena parser, and mapdb
- [`src/common/files.c`](../../src/common/files.c): fixed deterministic infinite loop in `FS_ListFiles` (`FS_SEARCH_DIRSONLY`) by sizing the initial hash table capacity above `list.count * 2 + 2`, shrank `seek_zip_file` stack buffer from 256 KiB to 8 KiB, moved 64 KiB temporary buffers in `search_central_header` and `parse_extra_data` to `FS_AllocTempMem`, and eliminated UB pointer arithmetic for `FS_BUILTIN` entries in `FS_LoadFileMallocParallelEx`.
- [`src/client/sound/al.c`](../../src/client/sound/al.c): included `"games"` in `AL_VfsHasExtCached`, gated only the VFS candidate lookups on the `.azb` presence cache, and always executed the `FS_SidecarPkg_LoadFile` fallback so sidecar audio zones remain reachable on retail installs.
- [`src/client/sound/main.c`](../../src/client/sound/main.c): guarded FS-generation eviction in `S_FindName` with `!S_IsSfxInUse(sfx)` and guarded `CL_GetEntitySoundOrigin` in `S_IssuePlaysound` against invalid entity numbers and Quake 1 runtime entities.
- [`inc/client/liquid_splash.h`](../../inc/client/liquid_splash.h), [`src/client/liquid_splash.c`](../../src/client/liquid_splash.c), [`src/client/main.c`](../../src/client/main.c): added `CL_LiquidSplash_InvalidateSounds()` called on `CL_RegisterSounds` and `CL_RestartSound_f`, passed `cl.csr.extended` to all four `CM_BoxTrace` calls, and fixed railgun exit-splash polarity (`exiting = true`).
- [`src/common/arena.c`](../../src/common/arena.c): preserved empty quoted values (such as `bots ""`) in `arena_next_token` so subsequent keys in `.arena` blocks are not truncated.
- [`src/common/mapdb.c`](../../src/common/mapdb.c): freed the JSON parser in `MapDB_PopulateNow`'s `Json_ErrorHandler` path.

### 3. Server MVD, userinfo, native game proxies, and nav
- [`src/server/mvd.c`](../../src/server/mvd.c), [`src/server/game.c`](../../src/server/game.c), [`src/server/mvd/parse.c`](../../src/server/mvd/parse.c): fixed inverted reliable/unreliable buffer selection in `SV_MvdMulticast`, stripped `SND_POS` and preserved `SND_ENT` for `SV_MvdStartSound`, and enforced `(flags & ~SND_POS) | SND_ENT` in `MVD_ParseSound`.
- [`src/server/user.c`](../../src/server/user.c): removed stale `MSG_ReadString(NULL, 0)` in `SV_ParseFullUserinfo` that corrupted the packet stream on throttled updates.
- [`src/server/kmq2_proxy/kmq2_pmove.c`](../../src/server/kmq2_proxy/kmq2_pmove.c), [`src/server/kingpin_proxy/kingpin_pmove.c`](../../src/server/kingpin_proxy/kingpin_pmove.c), [`src/server/sin_proxy/sin_pmove.c`](../../src/server/sin_proxy/sin_pmove.c), [`src/server/heretic2_proxy/heretic2_pmove.c`](../../src/server/heretic2_proxy/heretic2_pmove.c): applied signed `int16_t` wrapping before `SHORT2ANGLE()` and symmetric `Q_clipf(..., -89.0f, 89.0f)` pitch clamping (replacing dead `[180, 271]` upward-clamp branches).
- [`src/server/heretic2_proxy/heretic2_proxy.c`](../../src/server/heretic2_proxy/heretic2_proxy.c): NaN-safely clamped sound volume/attenuation/timeofs and fell back to world edict `server_edicts[0]` when positioned sounds pass a null entity.
- [`src/server/q2test_proxy/q2test_proxy.c`](../../src/server/q2test_proxy/q2test_proxy.c): cleared stale model/effect/sound/event fields when edicts transition to `!inuse`.
- [`src/server/game3_proxy/game3_proxy.c`](../../src/server/game3_proxy/game3_proxy.c): replaced unchecked `NUM_FOR_GAME_EDICT(game_edict->owner)` indexing with `translate_edict_from_game(game_edict->owner)`.
- [`src/server/nav.c`](../../src/server/nav.c): removed premature `break;` in `Nav_UnRegisterEdict` so every nav entry referencing a freed edict is cleared.

### 4. Quake, Hexen II, and HexenWorld runtime fixes
- [`src/q1/hw_sv.c`](../../src/q1/hw_sv.c): enabled `allowoverflow = true` on `msg` and `rel` in `HW_SV_SendClientMessages` so full client datagrams degrade cleanly instead of raising `ERR_FATAL`.
- [`src/q1/h2_pr_cmds.c`](../../src/q1/h2_pr_cmds.c), [`src/q1/hw_sv.c`](../../src/q1/hw_sv.c), [`src/q1/q1_cl_parse.c`](../../src/q1/q1_cl_parse.c), [`src/q1/hw_cl.c`](../../src/q1/hw_cl.c), [`src/q1/h2_effects.c`](../../src/q1/h2_effects.c): aligned `SVC_PARTICLE3`/`SVC_PARTICLE4` to retail `Short(color), Byte(count), Byte(effect)` and aligned `H2_CE_WHITE_SMOKE`..`H2_CE_ONFIRE` to retail 5-float `Smoke` payloads (`vel[3], framelength, frame`).
- [`src/q1/q1_progs.c`](../../src/q1/q1_progs.c): fixed operand-width validation for `Q1_OP_MULSTORE_VF` (`wb = 3, wa = 1`) and `Q1_OP_MULSTOREP_VF` (`wa = 1, wb = 1`).
- [`src/q1/hw_pmove.c`](../../src/q1/hw_pmove.c): copied `pm->cmd.angles` into `pm->angles` before `AngleVectors`, fixing first-tick prediction drift and spectator/noclip steering.
- [`src/q1/q1_cl_main.c`](../../src/q1/q1_cl_main.c): guarded Quake 1 `Q1_IT_*` powerup blends and ring invisibility with `!Com_GameIsHexen2Family()` and applied `h2_view_flags` and palette-indexed `h2_view_tint` to Hexen II viewmodels.

### 5. Vulkan, OpenGL, MD5, KTX2/BC7, material, map lights, and glTF
- [`src/rend_vk/vk_shadow.c`](../../src/rend_vk/vk_shadow.c): re-bound primary dynamic viewport/scissor after `vkCmdExecuteCommands`, invalidated `md5_ds_bound` after 1-set `pipeline_layout` binds, and refreshed descriptor binding 14 on ripple-resource resize failure.
- [`src/rend_vk/vk_enhanced_fx.c`](../../src/rend_vk/vk_enhanced_fx.c): dirtied `fr->reflect_desc_dirty` whenever `distort_ssbo` resizes so reflection descriptor sets never reference destroyed buffer handles.
- [`src/rend_vk/vk_pbr.c`](../../src/rend_vk/vk_pbr.c): added failure latches for BRDF LUT and procedural liquid atlas uploads, wrap-safe generation bumps, and `active_resources_ready`/`ext_mats_gen` resets when `r_pbr` drops to `0` while liquid IBL stays active.
- [`src/rend_vk/vk_mesh3d.c`](../../src/rend_vk/vk_mesh3d.c): mirrored color-attachment blend state to attachment 1 when `color_att_count > 1` on devices lacking `independentBlend`.
- [`src/refresh/texture.c`](../../src/refresh/texture.c): rewrote `IMG_MipMap` and `IMG_MipMapSrgb` to be NPOT-safe and in-place safe across odd and `1xN`/`Nx1` mip dimensions.
- [`src/refresh/volumetrics.c`](../../src/refresh/volumetrics.c), [`src/refresh/pbr.c`](../../src/refresh/pbr.c), [`src/refresh/tess.c`](../../src/refresh/tess.c), [`src/refresh/mesh3d.c`](../../src/refresh/mesh3d.c): restored `gl_static.array_object` unconditionally, synced GL UBO bindings and buffer deletion tracking (`GL_DeleteBuffers`), and cleared TMU 0/1 sampler objects on Mesh3D draw entry.
- [`src/renderer/md5_loader.c`](../../src/renderer/md5_loader.c): zero-initialized `mesh->indices` via `calloc` and heap-allocated ~36 KiB of temporary parse arrays off job-worker stacks.
- [`inc/renderer/dds.h`](../../inc/renderer/dds.h), [`src/renderer/dds.c`](../../src/renderer/dds.c), [`src/renderer/ktx2.c`](../../src/renderer/ktx2.c), [`meson.build`](../../meson.build): validated mip offsets/sizes/overflows in `R_DecodeCompressedToRGBA` and wired Khronos-spec `R_DDS_DecodeBC7Block` for software BC7 decoding.
- [`src/renderer/material.c`](../../src/renderer/material.c): replaced all 12 `atof()` calls in `R_Material_ParseMatBuffer` with `r_mat_parse_float` to reject `NaN`/`Inf`/non-numeric values.
- [`src/renderer/map_lights.c`](../../src/renderer/map_lights.c): moved ~172 KiB of GI grid/light-scoring/bounce scratch arrays off the stack (heap for one-shot map load, `g_ml` runtime storage for per-frame paths).
- [`src/renderer/gltf_loader.c`](../../src/renderer/gltf_loader.c): removed the 16 KiB `local_mats` stack array and replaced the `O(N^2)` joint hierarchy loop with an `O(N)` cycle-safe topological walk.

## Verification

| Suite / Probe | Platform / Arch | Result | Notes |
| --- | --- | --- | --- |
| Win64 `RelWithDebInfo` build (`meson/build/win64-dev`) | Windows x64 (`MSVC 19.50.35724`) | **PASS** (`0` warnings) | `fntech2.exe`, `fntech2.ded.exe`, `fntech2-launcher.exe`, all tests |
| Win64 Meson C/C++ test suite | Windows x64 | **45 / 45 PASS** | Includes 9 new Round 5 regression test additions |
| Win32 `RelWithDebInfo` build (`meson/build/win32-dev`) | Windows x86 (`MSVC 19.44.35222`) | **PASS** (`0` warnings) | `fntech2.exe`, `fntech2.ded.exe`, `fntech2-launcher.exe`, all tests |
| Win32 Meson C/C++ test suite | Windows x86 | **45 / 45 PASS** | Includes 9 new Round 5 regression test additions |
| Python test suite (`pytest tests/ -q`) | Windows | **188 / 188 PASS** | Docs, metadata, shader provenance, packaging, and smoke tests |
| Win64 Vulkan live probes (`q2re`, `q1`, `qw`) | Windows x64 (`Intel Iris Xe`) | **3 / 3 PASS** (`rc=0`) | `1280x720` windowed; `q2re` PBR toggle + shadows + enhanced FX + liquid quality 2 + volumetrics 1/2 |
| Win32 Vulkan live probes (`q2`, `heretic2`, `tfol`, `paintball2`) | Windows x86 (`Intel Iris Xe`) | **4 / 4 PASS** (`rc=0`) | `1280x720` windowed; `q2` SP `base1` verified `cl_weapon_bar 1` + `vid_restart force` + `snd_restart` + `save`/`load` |
| Win32 dedicated server probes (`q2`, `q2-test`, `heretic2`, `tfol`, `paintball2`) | Windows x86 | **5 / 5 PASS** (`rc=0`) | Clean retail DLL load, map spawn, `status`, and clean shutdown |
| OpenGL live check (`q1_win64_gl_check`) | Windows x64 | **Host-limited (`GDI Generic 1.1`)** | Session lacks a hardware OpenGL ICD; GL changes verified by clean compilation on Win64 + Win32 |
