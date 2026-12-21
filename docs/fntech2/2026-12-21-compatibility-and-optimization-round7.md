# Compatibility Gap Resolutions, Renderer Hardening, and Optimizations (Round 7)

- **Date:** 2026-12-21
- **Base commit:** `db6b774f`
- **Platform / Architectures:** Windows (`x64` MSVC `19.50.35724`, `x86` MSVC `19.44.35222`)
- **Evidence levels:** Build, Unit, Live
- **Gate status changes:** None (existing compatibility gates preserved)

## Summary of Fixes

### 1. Networking, Server, MVD, CModel, Pmove & Common Core
- **Netchan fragment length cap (`src/common/net/chan.c`):** Capped `fragment_length` in `Netchan_TransmitNextFragment` to `send.maxsize - send.cursize - 2` so worst-case 11-byte fragment headers never overflow `send_buf[MAX_PACKETLEN]` at `maxpacketlen == 4086` while keeping `PACKET_HEADER == 10` intact for incoming non-fragmented packet validation.
- **64-bit `entity_state_t.effects` delta preservation (`src/common/msg.c`):** Preserved upper 32 bits of `to->effects` when `U_EFFECTS*` arrives and replaced (rather than OR-ing) the upper 32 bits when `U_MOREFX32` is set in `MSG_ParseDeltaEntity`.
- **Cvar initialization and `CVAR_INFOMASK` hardening (`src/common/cvar.c`):** Initialized `var->modified_count = 1` in `Cvar_Get`; validated `var->name` and `value` via `validate_info_cvar` in `Cvar_FullSet` when `CVAR_INFOMASK` flags are active and blocked non-`FROM_CODE` callers from mutating flags on `CVAR_ROM`/`CVAR_NOSET` cvars or stripping non-custom info flags.
- **Pmove boundary zero-initialization (`src/common/pmove.c`):** Zero-initialized `game3_pmove` and copied `pmove->mins`/`maxs` before `game3_PmoveNew`/`game3_PmoveOld` so `PM_SPECTATOR` and `PM_FREEZE` never copy uninitialized stack bytes back.
- **Secondary brush plane capture (`src/common/cmodel.c`):** Shifted `enterfrac[0]`/`clipplane[0]`/`leadside[0]` into slot `[1]` before updating slot `[0]` in both point and box brush loops of `CM_ClipBoxToBrush`, restoring `trace->plane2`/`surface2`.
- **Server reconnect, anti-cheat, playerstate delta, and MVD isolation (`src/server/server.h`, `main.c`, `bot_bridge.c`, `ac.c`, `entities.c`, `mvd.c`, `mvd/client.h`, `mvd/game.c`, `mvd/client.c`, `mvd/parse.c`):**
  - Ran duplicate-peer reconnect eviction and forced redirect checks unconditionally before `ge->ClientChooseSlot()` in `SVC_DirectConnect`.
  - Marked `cl->ac_query_sent = AC_QUERY_DONE` before `SV_Begin_f()` in `AC_CheckTimeouts`.
  - Cleared `Q2P_PSD_GUNRATE` and preserved `from->gunframe`/`gunrate`/`gunangles`/`gunoffset` under `MSG_PS_IGNORE_GUNFRAMES` in `make_playerstate_delta`.
  - Reset `newcl->state = cs_free` when `ge->ClientConnect()` rejects a dummy client in `mvd.c`.
  - Added per-channel `sventities` isolation (`client->sventities` / `mvd->sventities`) so MVD channels no longer clobber live server `sv.entities`, populated `sent->solid32` in `MVD_LinkEdict`, guarded PVS/area culling on `cm->cache != NULL`, bounded `MVD_GameClientChooseSlot` by `svs.maxclients`/`svs.maxclients_soft`, fixed `mvd_unicast` framing and multi-slot `CS_STATUSBAR` continuation preservation in `demo_emit_snapshot`/`emit_gamestate`, switched `mvd->snapshots` to geometric capacity growth, advertised `SV_GetAdvertisedProtocol()` in `MVD_Spawn`, and re-synced `mvd_waitingRoom.csr` configstrings in `MVD_SyncServerGameApi`.
- **Prompt and VFS index scaling (`src/common/prompt.c`, `src/common/fs_index.c`):** Switched `Prompt_AddMatch` to power-of-2 geometric reallocation without changing `genctx_t` ABI; replaced ~37.4 KiB/frame recursive stack scanning in `fs_index.c` with an iterative heap worklist and consistent `.git` skipping on Windows and POSIX.

### 2. Licensee Runtimes/Loaders, Audio, Cinematics & Client Gameplay
- **Blendo effects & entity state reset (`src/client/effects.c`, `src/client/entities.c`):** Cast `Q_rand()` to `(int)` before subtraction in `CL_BlendoExplosion`, `CL_BlendoBloodHit`, and `CL_BlendoSparkParticles`; reset `ent.alpha`, `ent.rgba`, and `ent.hidden_mesh_mask` at the top of `CL_AddPacketEntities` and corrected TFOL left-arm lateral offset (`-9.2f` -> `-4.6f`) in `CL_AddBlendoGunArms`.
- **Soldier of Fortune & Daikatana built-in runtimes (`src/sof/sof_game.c`, `src/daikatana/dk_local.h`, `dk_entities.c`, `dk_weapons.c`, `dk_tables.c`, `dk_game.c`):**
  - Tracked `last_cmd_angles` in both SoF and Daikatana clients so `delta_angles` uses `anglemod(target - last_cmd_angles)` across spawn, load, and respawn (syncing SoF respawn origin/velocity/teleport flags).
  - Added `DK_RadiusDamageAt` so Daikatana melee and hitscan/beam splash damage centers at `tr.endpos`, enabled `DK_FIRE_BEAM` for Zeus and Novabeam, validated `DKM_IDENT`/version/frame bounds in `DK_GetModelSeqs`, and validated JSON weapon/vector fields on load.
- **Music streaming, MIDI synth, and cinematics (`src/client/sound/ogg.c`, `src/client/sound/midi_synth.c`, `src/client/cin.c`):**
  - Reset music fade state in `ogg_stop_internal`, started fade-in for MIDI and SoF DMS backends, snapshotted `ogg_async_allow_loop_end` on the main thread before async decode jobs, and trimmed Vorbis/Opus `LOOPEND` frames cleanly to the exact sample boundary while unreffing `ogg_frame_in` on EOF.
  - Eliminated signed `int` overflow UB for large MIDI event gaps in `S_MidiSynth_RenderS16` and hoisted per-channel constant-power pan and pitch-bend multipliers outside the 64-sample inner loop.
  - Hardened `cin.c` packet queues against zero/negative durations (`MAX_PACKETS - 4` backpressure + 64-packet priming fallback) and matched `formats[]` dynamically in `SCR_PlayCinematic` so `.ogv`/`.mkv`/`.mp4` extensions are accepted alongside `.cin`/`.roq`/`.smk`.
- **DKM, SiN, Heretic II, Gamepad & Presets (`src/common/dkm.c`, `src/common/sin_model.c`, `src/common/sin_assets.c`, `src/client/gamepad.c`, `src/client/heretic2_client.c`, `src/client/presets.c`):**
  - Replaced O(N²) vertex deduplication in `DKM_BakeFromBuffer` with an O(1) open-addressed hash table (handling `-0.0f == +0.0f`) and enforced a 128 MiB cumulative baked vertex-buffer ceiling.
  - Pre-validated all SiN `.sam` frame slices before mutating `model->frames` and freed any existing `model->frames` before rest-frame fallback; looped over all attributes on `!mood` lines in `Sin_ParseMusicScript`.
  - Shared a profile-aware health/armor reader (`SIN_STAT_HEALTH`, `KP_STAT_HEALTH`, Paintball 2 skip) between gamepad health haptics and DualSense lightbar feedback.
  - Tracked nested `if`/`endif` depth in `H2_CL_DrawHUD` and freed non-NULL `raw` when `len <= 0` in `h2_load_bk_cached`.
  - Added explicit `gl_bilerp_pics`, `gl_bilerp_chars`, `gl_partstyle`, and `s_dialogueDucking` entries across all 14 experience presets so switching presets leaves no stale cvar overrides behind.

### 3. Renderer (Non-RT Vulkan & OpenGL), Q1/QW/Hexen II, UI & Platform
- **Vulkan shadow dynamic state (`src/rend_vk/vk_shadow.c`):** Restored viewport and scissor when `primary_dyn_dirty` is set before inline `dual_cube_split` shadow render passes after secondary command buffer execution.
- **Portal tangent-frame handedness (`src/renderer/portals.c`):** Aligned `r_portal_make_tangent_frame` cross-product order with `AngleVectors` handedness so linked portals with non-zero `dst_angles` produce proper `det = +1` rigid rotations without horizontal mirroring.
- **RmlUi `R_UI_BLEND_REPLACE` compositing (`inc/refresh/refresh.h`, `src/client/ui_rmlui/rml_host.c`, `src/refresh/draw.c`, `src/rend_vk/vk_ui.c`):** Added `R_UI_BLEND_REPLACE` (blending disabled) across the shared UI header, RmlUi `Host_CompositeLayer`, OpenGL `GL_UI_BlendBits`/`GL_UI_CompositeLayer`, and Vulkan swapchain/scene/1x-variant/offscreen-layer pipelines.
- **OpenGL world/mesh/shadow/model fixes (`src/refresh/surf.c`, `mesh.c`, `shadow.c`, `models.c`):**
  - Guarded `world_face_end` on `bsp->models[0].firstface && bsp->models[0].numfaces > 0`.
  - Mirrored `IF_TRANSPARENT` (`GLS_ALPHATEST_ENABLE`, Anachronox `GLS_CULL_DISABLE`) and honored `r_lerpmodels 0` in `GL_TryDrawInstancedAliasRun`; moved MD5 outline/shadow scratch joint arrays off the stack to `static` storage and zeroed `axis[0..2][3]` padding before UBO upload.
  - Reset/freed `temp_hunk[0..1]` on prefetch upload failure and `MOD_LoadGLTF` failure, and aborted directly on failed direct `.glb`/`.gltf` loads.
- **Decals & mip-residency hash table (`src/renderer/decals.c`, `src/renderer/asset_residency.c`):** Computed `start_head` after `R_Decals_AddInternal` so runtime `r_decal_max` ring resizes align metadata writes accurately; replaced `UINT16_MAX` tombstone deletion in `r_mip_hash_remove` with Knuth backward-shift deletion so long-running sessions never saturate the hash table.
- **Quake, QuakeWorld & Hexen II (`src/q1/q1_bsp.c`, `q1_slist.c`, `qw_cl.c`, `qw_pmove.c`):** Included `vis_row_size` in `synth_vis_bytes` hunk sizing, populated `models[0].firstface`/`numfaces`/`radius` under `USE_REF`, emitted `H2_NET_GAME_NAME` (`"HEXENII"`) in `Q1_SList_BuildServerInfoRequest` for Hexen II, verified sender addresses on `QW_S2C_CHALLENGE`, `QW_S2C_CONNECTION`, and `QW_A2C_CLIENT_COMMAND`, and copied `base` after 1/8-unit quantization in `QW_PM_NudgePosition`.
- **Launcher & X11 (`src/launcher/launcher_app.cpp`, `src/unix/video/x11.c`):** Loaded saved per-mod presets (or reset mod-scoped fields matching `SwitchModPreset`) when changing mods in `DrawEditDialog`; updated `XDefineCursor` on `EnterNotify`/`LeaveNotify` when ungrabbed (X11 path verified by source inspection on Windows host).

## Verification

### Automated Builds & Unit Suites
- **Windows x64 (`meson/build/win64-dev`, `RelWithDebInfo`, MSVC `19.50.35724`):** Clean build (`0` non-subproject warnings), **`46 / 46`** Meson tests passed.
- **Windows x86 (`meson/build/win32-dev`, `RelWithDebInfo`, MSVC `19.44.35222`):** Clean build (`0` non-subproject warnings), **`46 / 46`** Meson tests passed.
- **Python suite (`python -m pytest tests/ -q`):** **`190 / 190`** passed.
- **New Round 7 regression tests added across 7 suites:**
  - `tests/renderer_tests.c::test_round7_portal_handedness_and_mip_churn`
  - `tests/sin_compat_tests.c` (multi-attribute `!mood` script line + corrupt `.sam` rest-frame fallback)
  - `tests/daikatana_compat_tests.c::test_dkm_round7_hash_dedup_and_vbuf_budget`
  - `tests/music_compat_tests.c::test_midi_huge_delta_no_int_overflow`
  - `tests/qw_compat_tests.c::test_round7_qw_pmove_nudge_quantization`
  - `tests/q1_compat_tests.c::test_compat_opt_round7_regressions`
  - `tests/presets_tests.c` (all 14 presets own `gl_bilerp_pics`, `gl_bilerp_chars`, `gl_partstyle`, and `s_dialogueDucking`, verified across preset transitions)

### Live Windowed Client (`1280×720`) & Dedicated-Server Probes
All 15 live probes ran against read-only local retail installations with isolated `.tmp/compat_opt_round7/` `homedir`s and `+set vid_fullscreen 0`, exiting cleanly (`rc = 0`, `0` Vulkan/OpenGL/runtime errors):
- **Hardware OpenGL (`NVIDIA GeForce RTX 4060 Laptop GPU/PCIe/SSE2`):**
  - `q2re` Win64 (`q2dm1`, `r_gl_instancing 1`, `r_pbr 1`, `r_shadows 1`, `r_bloom 1`, `vid_restart force`)
  - `q1` Win64 (`start`)
  - `q2` Win32 (`base1` SP, `r_gl_instancing 1`, `r_shadows 1`, retail `gamex86.dll`)
- **Vulkan (`NVIDIA GeForce RTX 4060 Laptop GPU`):**
  - `q2re` Win64 (`q2dm1`, bloom MRT, PBR, shadows, enhanced FX, `r_liquid_quality 2`, `r_volumetrics 1 -> 2`, Strafe HUD, Showkeys)
  - `q1` Win64 (`start`), `qw` Win64 (`start`)
  - `q2` Win32 (`base1` SP, `cl_weapon_bar 1`, `r_bloom 1`, OpenAL `s_enable 2`, `vid_restart force`, `snd_restart`, `save`/`load`)
  - `heretic2` Win32 (`ssdocks`, retail `gamex86.dll`)
  - `tfol` Win32 (`bar1`, retail `kmq2gamex86.dll`, `.savz` `save`/`load`)
  - `paintball2` Win32 (`castle1`, retail `gamex86.dll`)
- **Win32 Dedicated Servers (`fntech2.ded.exe`):** `q2` (`base1`), `q2-test` (`demo1`), `heretic2` (`ssdocks`), `tfol` (`bar1`), `paintball2` (`castle1`).
