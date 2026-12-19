# Compatibility gap resolutions, renderer fixes, and performance optimizations (Round 2)

On 19 December 2026 fnTech2 completed a second cross-subsystem compatibility
and optimization round fixing an OpenGL volumetrics UBO binding regression from
Round 1, resolving protocol/server/MVD/proxy/save/demo/audio/input/HUD defects
across Quake, QuakeWorld, HexenWorld, classic Quake II, Quake II Test, Quake II
Rerelease, KMQuake2/Blendo, Paintball 2, SiN, Kingpin, and Soldier of Fortune,
and eliminating hot-path GPU state churn, large stack frames, O(N) entity scans,
and UI/audio/bot CPU overhead. The
[machine-readable record](2026-12-19-compatibility-and-optimization-round2.json)
records the commands, builds, unit tests, and live probe outcomes. No open
profile gate changes status in [COMPATIBILITY.md](COMPATIBILITY.md).

## Compatibility and correctness fixes

- **OpenGL volumetrics regression fix (`src/refresh/volumetrics.c`)**:
  - Removed two stale `GL_BindBufferBase(GL_UNIFORM_BUFFER, UBO_VOLUMETRICS, gl_vol.ubo)`
    calls in `GL_Volumetrics_DispatchCompute` and `GL_Volumetrics_RenderRaymarch`
    that overwrote the `GL_RingUploadUniform` binding placed immediately prior,
    restoring clean zero-error OpenGL froxel (`r_volumetrics 2`) and raymarch
    (`r_volumetrics 1`) rendering.
- **Server protocol, MVD/GTV, demos, saves, and native proxies**:
  - Branched `SV_PackSolid32` (and debug unpack verification) in
    `src/server/world.c` on `svs.game_api >= Q2PROTO_GAME_Q2PRO_EXTENDED`,
    packing classic (`Q2PROTO_GAME_VANILLA`) 32-bit bounding boxes with
    `q2proto_pack_solid_32_r1q2` instead of `q2proto_pack_solid_32_q2pro_v2`
    to match R1Q2/Q2PRO client unpack expectations.
  - Enabled `PRINT_CENTER` and `PRINT_TYPEWRITER` on `svs.csr.extended`
    localized broadcasts in `PF_Loc_Print` (`src/server/game.c`).
  - Fixed `SVC_DirectConnect` (`src/server/main.c`) to report `Cmd_Argv(1)` on
    unsupported protocol rejection and to defer `Q2PROTO_deflate_args_init`
    until after early reject returns, and checked `cs_zombie` before
    `NET_IsLocalAddress` in `SV_CheckTimeouts` so local zombie slots expire.
  - Upgraded MVD/GTV (`src/server/mvd/client.h`, `game.c`, `parse.c`): widened
    `MVD_UnicastString` to `CS_MAX_STRING_LENGTH`, tracked and forwarded
    per-player fog across `MVD_FollowStart`/`MVD_FollowStop`, branched
    `MVD_LinkEdict` solid unpacking on `MSG_ES_EXTENSIONS`/`MSG_ES_LONGSOLID`,
    and encoded reliable `MVD_ParseSound` per observer via
    `q2proto_server_write` with float coordinates (updating the corresponding
    assertion in `tests/q2_defacto_gates_tests.py`).
  - Fixed `CL_EmitDemoFrame` (`src/client/demo.c`) to restore demo buffer state
    on overflow/write error, deferred `Q2PROTO_deflate_args_init` until after
    demo file creation, added matching `Q2PROTO_deflate_args_destroy` in
    `CL_Stop_f`, and packed baselines through `CL_PackEntity_q2proto`.
  - Switched `SV_LoadGame` (`src/server/save.c`) to `FS_LoadFileEx(...,
    SAVE_LOOKUP_FLAGS, TAG_SERVER)` for `game.ssv` and `<map>.sav` so save
    loading stays isolated from game archive shadowing.
  - Hardened `game3_proxy`, `kmq2_proxy`, `q2test_proxy`, and `sin_proxy`:
    replaced `tmpnam_s` with `GetTempPathA` + PID + sequence counters, cleared
    `in_read_level` inside `wrap_error`, guarded `svs.client_pool` in
    `wrap_CanSave` and `wrap_GetExtension_export`, set `game3_loadgame_pending`
    in `wrap_ReadLevelJson`, moved `sync_fog()` out of the per-edict sync loop,
    wrapped `wrap_ClientUserinfoChanged` in `GameDll_PushBasedirCwd`/`Pop`,
    closed open temp files before `Com_Error`, and fixed `sin_proxy`
    `wrap_fulltrace` world-trace `best_t` clamping, `passedict->owner == ent`
    self-skip, and `SIN_SVF_DEADMONSTER`/contentmask filtering.
  - Fixed signed-integer overflow out-of-bounds read in
    `CL_TranslatePlayerNameTokens` (`src/client/parse.c`) using saturating
    unsigned player index parsing.
  - Applied the 900-byte HexenWorld demo sound/model chunk cap in
    `HW_CL_RecordDemo` (`src/q1/hw_cl.c`) only when
    `hw_cl.protocol >= HW_PROTOCOL_VERSION_EXT`.
- **Soldier of Fortune saves, input, haptics, OGG audio, cinematics, and HUD**:
  - Added `bool pers_loaded` on `sof_client_t` (`src/sof/sof_game.c`) so
    `SoF_ClientConnect` and `SoF_ClientBegin` preserve restored health, armor,
    weapons, items, frags, origin, and view angles after `SoF_ReadGameJson` /
    `SoF_ReadLevelJson`.
  - Stored active Q1-family FOV on `q1_cl.fov_x`/`fov_y`
    (`inc/q1/q1_client.h`, `src/q1/q1_cl_main.c`) and read it in `m_autosens`
    (`src/client/input.c`) under `Com_GameUsesQ1Runtime()` with a `> 1.0f`
    guard.
  - Made classic health/armor gamepad haptics (`src/client/gamepad.c`)
    profile-aware for SiN (`SIN_STAT_HEALTH`/`SIN_STAT_ARMOR`), Kingpin
    (`KP_STAT_HEALTH` + `KP_STAT_ARMOR1..3`), and Paintball 2 (early return).
  - Fixed OGG music track transitions and EOF tail playback
    (`src/client/sound/ogg.c`, `mem.c`): preserved queued OpenAL tail buffers
    on natural EOF (`drop_raw=false`), fixed `ogg_handle_track_eof_main_thread`
    and `ogg_reopen_ffmpeg_current` for async open jobs, and switched
    `OGG_Load_Into` error reporting to `OGG_SET_ERR`.
  - Improved FFmpeg cinematic timestamp extraction in `decode_frames`
    (`src/client/cin.c`) to prefer `best_effort_timestamp` with monotonic
    duration/fps/sample-rate fallback.
  - Fixed HUD overlap and missing-pic spam in `src/client/screen.c`:
    initialized `scr_active_hud_rect` in the `Com_GameUsesQ1Runtime()` branch
    of `SCR_DrawActive` (plus fallback rect in `SCR_DrawNowPlaying`), returned
    the telemetry panel bottom Y from `SCR_DrawTelemetry` so `NOW PLAYING:`
    stacks neatly beneath it, registered `damage_indicator` with `IF_OPTIONAL`
    (with null/dimension guard in `SCR_DrawDamageDisplays`), registered stock
    Q2 HUD pics with `IF_OPTIONAL` on Paintball 2/SiN/Kingpin, and cached all
    Blendo HUD and weapon-box pics per `cls.ref_registration_epoch`.

## Renderer and CPU optimizations

- **OpenGL (`src/refresh/`)**:
  - Cached `GL_IsLinearPipeline` on `glStatic_t` keyed by
    `r_colorPipeline->modified_count`, deduplicated `qglUseProgram` via
    `gls.current_program`, deduplicated `GL_LightCookies_Bind()` via
    `gls.texnum_light_cookies`, and deduplicated `GL_Shadow_BindPageSsbo()` via
    `gls.shadow_pages_ssbo_bound` (with proper invalidation across compute,
    shadow, mesh3d, and state-reset paths).
  - Hoisted `R_LightCookies_GetParams` out of the clustered light loop and
    shrunk `gl_clustered_dlights_cache` to the 144-byte header prefix.
  - Triple-buffered GPU lightmap `tile_ssbo` and `params_ssbo` (`GL_RING_FRAMES`)
    with monotonic `ring_cursor` and `qglBufferSubData` in `src/refresh/surf.c`.
  - Restricted Win32 `check_oom` synchronous `qglGetError` drains in
    `src/refresh/texture.c` to textures `>= 512×512` (retaining `auto_bias`,
    `gl_showerrors > 1`, and memory-pressure checks).
  - Culled decals by `face->drawframe == glr.drawframe` and stably
    insertion-sorted visible decals by `(is_enh, has_lm, lm_idx)` in
    `GL_DrawDecals` (`src/refresh/tess.c`), and cached `MAX_LIGHTSTYLES`
    weights per `glr.drawframe` in `GL_RelightGridPoint` (`src/refresh/world.c`).
- **Vulkan (`src/rend_vk/`)**:
  - Added reference-counted `batch_depth` nesting to `VK_PBR_BeginUploadBatch` /
    `VK_PBR_FlushUploadBatch` (`src/rend_vk/vk_pbr.c`), paired with batching in
    `vk_ui.c` and single-pass `drawframe`-culled decal bucketing in `vk_world.c`
    (landed in `e05c5ee7`).
- **Stack footprint, physics, relight, audio, RmlUi, and bots**:
  - Removed large stack allocations in `MOD_LoadMD2` (-144 KB via heap scratch
    in `src/refresh/models.c`), `draw_alias_skeleton` (-16 KB `static` joints),
    `SV_BuildClientFrame` (-24/32 KB `static` PVS/PHS rows), and `CM_FatPVS`
    (`static` `temp` row).
  - Collapsed `RLIT_SampleReflectionProbes` (`src/common/relight.c`) from two
    passes to one with `d2 > r2` early rejection before `sqrtf` (unit-tested in
    `tests/relight_tests.c`).
  - Added `Q1_SV_AreaSolidEdicts` (`inc/q1/q1_world.h`, `src/q1/q1_world.c`) and
    switched `QW_SV_AddEntsToPmove` and `HW_SV_BuildPhysentsForPlayer` from
    O(N) edict scans to areanode spatial queries (unit-tested in
    `tests/qw_compat_tests.c`), and cached 4 cvars in
    `Q1_BSP_ShouldBypassPVSForUnvisedWater`.
  - Cached `RF_USE_DISGUISE` skins per `cls.ref_registration_epoch`
    (`src/client/entities.c`, `client.h`, `precache.c`).
  - Epsilon-cached OpenAL `AL_POSITION` (`1e-4f`) and `AL_VELOCITY` (`1e-2f`)
    updates per channel (`src/client/sound/al.c`, `sound.h`), short-circuited
    `S_PickChannelForBus` once an empty slot is found (`sound/main.c`), and
    cached `cv_dialogue_ducking` in `sub_is_needed` (`sound/subtitles.c`).
  - Coalesced RmlUi server-browser `AddOrUpdateServer` bursts (`<= 75 ms`
    cadence in `Tick`) and cached the `scr_hud_aspect` string in `RenderHud`
    (`src/client/ui_rmlui/rml_runtime.cpp`, `rml_runtime_internal.hpp`).
  - Trimmed per-entity zeroing and `worr_teams` lookups in
    `src/bot/bot_state.hpp` and `src/server/bot_bridge.c`.

## Verification

- **Windows x64 (`meson/build/win64-dev`, RelWithDebInfo, MSVC 19.50)**:
  Clean build (`fntech2.exe`, `fntech2.ded.exe`, `fntech2-launcher.exe`, all
  tests), `44 / 44` Meson tests `PASS` (including new
  `test_reflection_probe_single_pass_priority_and_weights` and
  `test_q1_area_solid_edicts_query`).
- **Windows x86 (`meson/build/win32-dev`, RelWithDebInfo, MSVC 19.44)**:
  Clean build of `fntech2.ded.exe` and all 44 test targets (`44 / 44` Meson
  tests `PASS`); all Round 2 modified client/renderer translation units
  compiled cleanly under `/W2 /WX`. Full Win32 `fntech2.exe` linking was
  blocked only by an unrelated working-tree edit in `src/client/main.c`
  (`CL_CompPolicy_f` defined after `c_client[]`).
- **Python test suite (`pytest tests/ -q`)**: `188 / 188` `PASS`.
- **Live windowed OpenGL & Vulkan probes (Win64, `1280×720`, `+set vid_fullscreen 0`, isolated `.tmp/compat_opt_round2/` homes)**:
  - `q2re` (`q2dm1`): OpenGL `gl_showerrors 2` with `r_volumetrics 2` (froxels)
    and `r_volumetrics 1` (raymarch) (`0` GL errors, `240 FPS` + `NOW PLAYING:`
    neatly stacked in top-right); Vulkan `r_pbr 0 -> 1` toggle (`0` VK errors,
    `261 FPS`).
  - `qw` (`start`): OpenGL (`0` GL errors) and Vulkan (`0` VK errors), visually
    confirming `NOW PLAYING:` / `PAUSED:` anchored in top-right with zero
    overlap over top-left RmlUi notifications.
  - `q1` (`start`): OpenGL `gl_showerrors 2` + `m_autosens 1` (`0` GL errors).
  - `q2` (`base1`, Win64 `gamex86_64.dll` via `game3_proxy`): OpenGL & Vulkan
    (`0` GL/VK errors, `0` missing `damage_indicator` / HUD pic warnings), plus
    single-player `save r2slot` + `load r2slot` round-trip verified.
- **Live headless Win32 retail-DLL server probes (`meson/build/win32-dev/fntech2.ded.exe`)**:
  - `q2` (`base1`, 32-bit `gamex86.dll`), `paintball2` (`castle1`, 32-bit
    `pball/gamex86.dll` + `dp_botlib.dll`, `+set public 0`), `tfol` (`bar1`,
    32-bit `baseq2/kmq2gamex86.dll`), and `q2-test` (`demo1`, October 1997
    32-bit `gamex86.dll`) all initialized, loaded maps, reported `status`, and
    shut down cleanly (`rc=0`).
